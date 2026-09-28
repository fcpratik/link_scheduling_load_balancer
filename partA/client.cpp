// client.cpp — file-transfer client and closed-loop load generator (A2–A4).
//
//   ./client put <local-path>            upload a text file (stored under its base name)
//   ./client get <name>                  download into the current directory
//   ./client load <workload-dir> --requests <N>
//                                        seed, then run N closed-loop requests
//
// The server address comes from the config file (default config.json), so a
// second config — not a second binary — points the client at the Part B load
// balancer (A3).

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "config.hpp"
#include "net.hpp"

static std::string basename_of(const std::string& path) {
    size_t s = path.find_last_of('/');
    return (s == std::string::npos) ? path : path.substr(s + 1);
}

static bool read_file(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

// PUT `body` under wire name `name`. Returns true on OK.
static bool do_put(const std::string& ip, int port, const std::string& name,
                   const std::string& body, std::string* err = nullptr) {
    int fd = net::connect_to(ip, port);
    if (fd < 0) { if (err) *err = "connect failed"; return false; }
    std::string header = "PUT " + name + " " + std::to_string(body.size()) + "\n";
    if (!net::send_all(fd, header)) { ::close(fd); if (err) *err = "send header"; return false; }

    std::string line, leftover;
    if (!net::read_line(fd, line, leftover)) { ::close(fd); if (err) *err = "no go-ahead"; return false; }
    if (line.rfind("OK", 0) != 0) { ::close(fd); if (err) *err = line; return false; }

    if (!net::send_all(fd, body)) { ::close(fd); if (err) *err = "send body"; return false; }
    if (!net::read_line(fd, line, leftover)) { ::close(fd); if (err) *err = "no ack"; return false; }
    ::close(fd);
    if (line.rfind("OK", 0) != 0) { if (err) *err = line; return false; }
    return true;
}

// GET `name`. If save_path is non-empty, write the body there; otherwise the
// body is consumed and discarded (used by the load driver). Returns true on OK.
static bool do_get(const std::string& ip, int port, const std::string& name,
                   const std::string& save_path, std::string* err = nullptr) {
    int fd = net::connect_to(ip, port);
    if (fd < 0) { if (err) *err = "connect failed"; return false; }
    if (!net::send_all(fd, "GET " + name + "\n")) { ::close(fd); if (err) *err = "send"; return false; }

    std::string line, leftover;
    if (!net::read_line(fd, line, leftover)) { ::close(fd); if (err) *err = "no header"; return false; }
    if (line.rfind("OK", 0) != 0) { ::close(fd); if (err) *err = line; return false; }
    size_t size = 0;
    try { size = std::stoul(line.substr(3)); }
    catch (...) { ::close(fd); if (err) *err = "bad size"; return false; }

    std::string body;
    if (!net::recv_exact(fd, leftover, size, body)) { ::close(fd); if (err) *err = "short body"; return false; }
    ::close(fd);
    if (!save_path.empty()) {
        std::ofstream o(save_path, std::ios::binary | std::ios::trunc);
        o.write(body.data(), static_cast<std::streamsize>(body.size()));
        o.flush();
        if (!o.good()) { if (err) *err = "cannot write local file"; return false; }
    }
    return true;
}

static std::vector<std::string> list_files(const std::string& dir) {
    std::vector<std::string> names;
    DIR* d = opendir(dir.c_str());
    if (!d) return names;
    struct dirent* e;
    while ((e = readdir(d)) != nullptr) {
        std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        struct stat st;
        std::string full = dir + "/" + n;
        if (stat(full.c_str(), &st) == 0 && S_ISREG(st.st_mode))
            names.push_back(n);
    }
    closedir(d);
    std::sort(names.begin(), names.end());   // deterministic seed/iteration order.
    return names;
}

// ---------------------------------------------------------------------------
// load driver (A4): seed sequentially, then N closed-loop requests across
// client_threads threads pulling from a shared counter. Mix is 50/50.
// ---------------------------------------------------------------------------
static int run_load(const std::string& ip, int port, int client_threads,
                    const std::string& dir, long N) {
    std::vector<std::string> files = list_files(dir);
    if (files.empty()) {
        std::cerr << "error: workload directory '" << dir << "' has no files\n";
        return 1;
    }
    // Preload contents (needed for PUT bodies).
    std::vector<std::string> bodies(files.size());
    for (size_t i = 0; i < files.size(); i++) {
        if (!read_file(dir + "/" + files[i], bodies[i])) {
            std::cerr << "error: cannot read '" << files[i] << "'\n";
            return 1;
        }
    }

    // Seed: PUT every file once, sequentially. NOT part of the measured phase;
    // these are the first files.size() rows by arrival in the server CSV.
    std::cerr << "[client] seeding " << files.size() << " file(s)...\n";
    for (size_t i = 0; i < files.size(); i++) {
        std::string err;
        if (!do_put(ip, port, files[i], bodies[i], &err)) {
            std::cerr << "error: seed PUT " << files[i] << " failed: " << err << "\n";
            return 1;
        }
    }

    std::cerr << "[client] running " << N << " requests over "
              << client_threads << " threads...\n";
    std::atomic<long> counter{0};
    std::atomic<long> failures{0};

    auto worker = [&](int tid) {
        std::mt19937 rng(static_cast<uint32_t>(0x9e3779b9u * (tid + 1)));
        std::uniform_int_distribution<size_t> pick(0, files.size() - 1);
        std::uniform_int_distribution<int> coin(0, 1);
        while (true) {
            long idx = counter.fetch_add(1);
            if (idx >= N) break;
            size_t f = pick(rng);
            bool ok;
            if (coin(rng) == 0) {
                ok = do_get(ip, port, files[f], /*save=*/"");   // discard body.
            } else {
                ok = do_put(ip, port, files[f], bodies[f]);
            }
            if (!ok) failures.fetch_add(1);
        }
    };

    std::vector<std::thread> ts;
    for (int i = 0; i < std::max(1, client_threads); i++) ts.emplace_back(worker, i);
    for (auto& t : ts) t.join();

    std::cerr << "[client] done. failures=" << failures.load()
              << " (metrics are on the server side)\n";
    return failures.load() == 0 ? 0 : 1;
}

static int usage() {
    std::cerr << "usage:\n"
              << "  client put <local-path> [--config <path>]\n"
              << "  client get <name> [--config <path>]\n"
              << "  client load <workload-dir> --requests <N> [--config <path>]\n";
    return 2;
}

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    std::string op = argv[1];

    std::string config_path = "config.json";
    std::string target;
    long requests = -1;
    bool requests_set = false;

    std::vector<std::string> pos;
    for (int i = 2; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--config") {
            if (i + 1 >= argc) { std::cerr << "error: --config needs an argument\n"; return 2; }
            config_path = argv[++i];
        } else if (a == "--requests") {
            if (i + 1 >= argc) { std::cerr << "error: --requests needs an argument\n"; return 2; }
            try { requests = std::stol(argv[++i]); }
            catch (...) { std::cerr << "error: --requests must be a number\n"; return 2; }
            requests_set = true;
        } else {
            pos.push_back(a);
        }
    }

    Config cfg;
    try {
        cfg = Config::load(config_path, /*require_lb=*/false);
    } catch (const ConfigError& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    std::string ip = cfg.server.ip;
    int port = cfg.server.port;

    // A3: --requests is required by load and rejected otherwise.
    if (op != "load" && requests_set) {
        std::cerr << "error: --requests is only valid with 'load'\n";
        return 2;
    }

    if (op == "put") {
        if (pos.size() != 1) return usage();
        std::string body;
        if (!read_file(pos[0], body)) {
            std::cerr << "error: cannot read '" << pos[0] << "'\n";
            return 1;
        }
        std::string err;
        if (!do_put(ip, port, basename_of(pos[0]), body, &err)) {
            std::cerr << "error: PUT failed: " << err << "\n";
            return 1;
        }
        std::cout << "OK: uploaded " << basename_of(pos[0]) << " (" << body.size() << " bytes)\n";
        return 0;
    }

    if (op == "get") {
        if (pos.size() != 1) return usage();
        std::string err;
        if (!do_get(ip, port, pos[0], pos[0], &err)) {
            std::cerr << "error: GET failed: " << err << "\n";
            return 1;
        }
        std::cout << "OK: downloaded " << pos[0] << "\n";
        return 0;
    }

    if (op == "load") {
        if (pos.size() != 1) return usage();
        if (!requests_set) {
            std::cerr << "error: load requires --requests <N>\n";
            return 2;
        }
        if (requests < 0) { std::cerr << "error: --requests must be >= 0\n"; return 2; }
        return run_load(ip, port, cfg.server.client_threads, pos[0], requests);
    }

    return usage();
}
