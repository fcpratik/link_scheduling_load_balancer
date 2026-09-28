// lb.cpp — a concurrent TCP load balancer in front of four Part A backends.
//
// The LB is a transparent one-request-per-connection proxy: a client connects
// and speaks the exact wire protocol of Part A, the LB picks a backend, opens a
// connection to it, and relays the two byte streams in both directions until
// the exchange ends. The client binary is unchanged (B2) — only its config
// points server.ip/server.port at the LB.
//
// Two selection algorithms differ in the *kind* of state they read (B12):
//   * least-depth    — probe-cadence state: the queue depth from each backend's
//                      last HEALTH probe, refreshed once per health interval.
//   * least-inflight — real-time state observed at the LB itself: the number of
//                      requests currently in flight to each backend, updated on
//                      every dispatch and completion.
//   * round-robin    — a stateless baseline (B12 allows it as a third).
//
// Health checking (B7-B10): one independent thread per backend probes HEALTH
// once per interval, logging timestamp,backend,status,rtt_ms,queue_depth. A
// backend that fails a probe is excluded from selection until it answers again.
//
// Failure semantics (B6): if the chosen backend fails before the LB has
// forwarded any response byte, the client gets ERR <reason>; if it fails after
// that, the LB just closes the client connection (a short read is the signal).

#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "config.hpp"
#include "net.hpp"

enum class Algo { LEAST_DEPTH, LEAST_INFLIGHT, ROUND_ROBIN };

struct Backend {
    std::string ip;
    int port = 0;
    std::atomic<bool> healthy{false};
    std::atomic<int> last_depth{0};       // from last successful probe (B12).
    std::atomic<long> inflight{0};         // real-time count (B12).
    std::atomic<long> forwarded{0};        // total dispatched (B5).
};

// ---------------------------------------------------------------------------
// Global state.
// ---------------------------------------------------------------------------
static std::vector<Backend*> g_backends;
static Algo g_algo = Algo::LEAST_INFLIGHT;
static int g_health_interval_ms = 1000;
static int g_listen_fd = -1;
static std::atomic<bool> g_stop{false};
static std::atomic<uint64_t> g_rotor{0};   // tie-break / round-robin cursor.

static std::mutex g_log_m;
static std::ofstream g_health_log;

static uint64_t epoch_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------------------
// Backend selection (B11/B12). Only healthy backends are eligible (B10).
// ---------------------------------------------------------------------------
static int select_backend() {
    // Snapshot each healthy backend's metric ONCE. Reading the atomic a second
    // time to rebuild the tie set would race with concurrent dispatches, and
    // could leave the tie set empty (division by zero); one snapshot avoids it.
    std::vector<std::pair<int, long>> cand;   // (index, metric)
    for (size_t i = 0; i < g_backends.size(); i++) {
        if (!g_backends[i]->healthy.load()) continue;
        long v = 0;
        if (g_algo == Algo::LEAST_DEPTH) v = g_backends[i]->last_depth.load();
        else if (g_algo == Algo::LEAST_INFLIGHT) v = g_backends[i]->inflight.load();
        cand.emplace_back(static_cast<int>(i), v);
    }
    if (cand.empty()) return -1;

    if (g_algo == Algo::ROUND_ROBIN) {
        uint64_t r = g_rotor.fetch_add(1);
        return cand[r % cand.size()].first;
    }

    // Minimum of the metric, then round-robin among ties so a burst does not
    // all pile onto the same backend. min and ties come from the one snapshot.
    long best = cand[0].second;
    for (auto& c : cand) best = std::min(best, c.second);
    std::vector<int> tied;
    for (auto& c : cand) if (c.second == best) tied.push_back(c.first);
    uint64_t r = g_rotor.fetch_add(1);
    return tied[r % tied.size()];
}

// ---------------------------------------------------------------------------
// Per-connection relay (B4, B6). Runs on a worker thread.
// ---------------------------------------------------------------------------
static void relay(int cfd) {
    int idx = select_backend();
    if (idx < 0) {
        net::send_all(cfd, "ERR no healthy backend\n");
        ::close(cfd);
        return;
    }
    Backend* b = g_backends[idx];
    // Reserve the in-flight slot BEFORE connecting so a burst of concurrent
    // dispatches sees this one and does not all pile onto the same backend.
    b->inflight.fetch_add(1);
    int bfd = net::connect_to(b->ip, b->port);
    if (bfd < 0) {
        b->inflight.fetch_sub(1);
        // No response byte has been forwarded yet (B6).
        net::send_all(cfd, "ERR backend unavailable\n");
        ::close(cfd);
        return;
    }
    b->forwarded.fetch_add(1);

    bool any_response = false;   // has the LB forwarded any backend byte? (B6)
    bool backend_failed = false;
    bool client_eof = false;
    char buf[65536];

    while (true) {
        struct pollfd pfds[2];
        int n = 0;
        int ci = -1, bi = -1;
        if (!client_eof) { pfds[n].fd = cfd; pfds[n].events = POLLIN; ci = n++; }
        pfds[n].fd = bfd; pfds[n].events = POLLIN; bi = n++;

        int pr = ::poll(pfds, n, 30000);   // 30s idle guard: don't pin a worker.
        if (pr < 0) { if (errno == EINTR) continue; backend_failed = !any_response; break; }
        if (pr == 0) { break; }            // idle timeout: abandon the exchange.

        // Client -> backend.
        if (ci >= 0 && (pfds[ci].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t r = ::recv(cfd, buf, sizeof(buf), 0);
            if (r > 0) {
                if (!net::send_all(bfd, buf, static_cast<size_t>(r))) {
                    backend_failed = !any_response; break;
                }
            } else if (r == 0) {
                client_eof = true;
                ::shutdown(bfd, SHUT_WR);   // signal end-of-request to backend.
            } else if (errno != EINTR) {
                break;                      // client gone; nothing to send back.
            }
        }
        // Backend -> client.
        if (pfds[bi].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t r = ::recv(bfd, buf, sizeof(buf), 0);
            if (r > 0) {
                any_response = true;
                if (!net::send_all(cfd, buf, static_cast<size_t>(r))) break;
            } else if (r == 0) {
                // Clean EOF: a normal end if we already forwarded a response;
                // otherwise the backend closed without answering — a failure, so
                // the client must get ERR, not a silent close (B6).
                backend_failed = !any_response;
                break;
            } else if (errno != EINTR) {
                backend_failed = !any_response;
                break;
            }
        }
    }

    // B6: a backend that died before any response byte -> tell the client.
    if (!any_response && backend_failed) {
        net::send_all(cfd, "ERR backend failed\n");
    }

    b->inflight.fetch_sub(1);
    ::close(bfd);
    ::close(cfd);
}

// ---------------------------------------------------------------------------
// Health probing (B7-B10). One thread per backend so a slow probe on one does
// not delay the others.
// ---------------------------------------------------------------------------
static void log_probe(int idx, bool ok, double rtt_ms, int depth) {
    std::lock_guard<std::mutex> lk(g_log_m);
    g_health_log << epoch_ms() << ',' << idx << ','
                 << (ok ? "healthy" : "down") << ','
                 << rtt_ms << ',';
    if (ok) g_health_log << depth;
    g_health_log << '\n';
    g_health_log.flush();
}

static void probe_once(int idx) {
    Backend* b = g_backends[idx];
    // RTT is a duration, so measure it with the monotonic clock (a wall-clock
    // step from NTP would corrupt it); the log timestamp stays wall-clock.
    auto t0 = std::chrono::steady_clock::now();
    bool ok = false;
    int depth = -1;

    int fd = net::connect_to(b->ip, b->port);
    if (fd >= 0) {
        // A complete reply must arrive within one health interval (B7); use a
        // millisecond timeout so sub-second intervals work.
        net::set_recv_timeout_ms(fd, std::max(1, g_health_interval_ms));
        if (net::send_all(fd, "HEALTH\n")) {
            std::string line, leftover;
            if (net::read_line(fd, line, leftover) && line.rfind("OK", 0) == 0) {
                try { depth = std::stoi(line.substr(3)); ok = true; }
                catch (...) { ok = false; }
            }
        }
        ::close(fd);
    }
    double rtt_ms = std::chrono::duration<double, std::milli>(
                        std::chrono::steady_clock::now() - t0).count();

    b->healthy.store(ok);
    if (ok) b->last_depth.store(depth);
    log_probe(idx, ok, rtt_ms, ok ? depth : b->last_depth.load());
}

static void health_loop(int idx) {
    // main() runs one probe round synchronously before accepting, so here we
    // sleep first and probe after — giving a steady once-per-interval cadence.
    while (!g_stop.load()) {
        for (int slept = 0; slept < g_health_interval_ms && !g_stop.load(); slept += 50)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (g_stop.load()) break;
        probe_once(idx);
    }
}

// ---------------------------------------------------------------------------
// Accept workers (B4).
// ---------------------------------------------------------------------------
static void accept_loop() {
    while (!g_stop.load()) {
        struct sockaddr_in cli;
        socklen_t len = sizeof(cli);
        int cfd = ::accept(g_listen_fd, reinterpret_cast<sockaddr*>(&cli), &len);
        if (cfd < 0) {
            if (g_stop.load()) break;
            if (errno == EINTR) continue;
            if (errno == EBADF || errno == EINVAL) break;
            continue;
        }
        relay(cfd);   // finishes the in-flight exchange before checking stop (B5).
    }
}

static void on_signal(int) {
    g_stop.store(true);
    if (g_listen_fd >= 0) ::shutdown(g_listen_fd, SHUT_RDWR);
}

static const char* algo_name(Algo a) {
    switch (a) {
        case Algo::LEAST_DEPTH: return "least-depth";
        case Algo::LEAST_INFLIGHT: return "least-inflight";
        default: return "round-robin";
    }
}

static int usage() {
    std::cerr << "usage: lb --algo <least-depth|least-inflight|round-robin> "
                 "[--config <path>] [--health-log <path>]\n";
    return 2;
}

int main(int argc, char** argv) {
    std::string config_path = "config.json";
    std::string health_log_path = "health.csv";
    bool algo_set = false;

    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto need = [&](const char* name) -> std::string {
            if (i + 1 >= argc) { std::cerr << "error: " << name << " requires an argument\n"; std::exit(2); }
            return argv[++i];
        };
        if (a == "--algo") {
            std::string v = need("--algo");
            if (v == "least-depth") g_algo = Algo::LEAST_DEPTH;
            else if (v == "least-inflight") g_algo = Algo::LEAST_INFLIGHT;
            else if (v == "round-robin") g_algo = Algo::ROUND_ROBIN;
            else { std::cerr << "error: --algo must be least-depth, least-inflight, or round-robin\n"; return 2; }
            algo_set = true;
        } else if (a == "--config") {
            config_path = need("--config");
        } else if (a == "--health-log") {
            health_log_path = need("--health-log");
        } else if (a == "-h" || a == "--help") {
            return usage();
        } else {
            std::cerr << "error: unknown argument '" << a << "'\n";
            return usage();
        }
    }
    if (!algo_set) { std::cerr << "error: missing required flag --algo\n"; return 2; }

    Config cfg;
    try {
        cfg = Config::load(config_path, /*require_lb=*/true);
    } catch (const ConfigError& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
    g_health_interval_ms = cfg.load_balancer.health_interval_ms;
    for (const auto& bc : cfg.load_balancer.backends) {
        Backend* b = new Backend();
        b->ip = bc.ip;
        b->port = bc.port;
        g_backends.push_back(b);
    }

    g_health_log.open(health_log_path, std::ios::trunc);
    g_health_log << "timestamp,backend,status,rtt_ms,queue_depth\n";
    g_health_log.flush();

    g_listen_fd = net::listen_on(cfg.load_balancer.ip, cfg.load_balancer.port);
    if (g_listen_fd < 0) {
        std::cerr << "error: cannot bind " << cfg.load_balancer.ip << ":"
                  << cfg.load_balancer.port << " (" << std::strerror(errno) << ")\n";
        return 1;
    }

    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    std::signal(SIGPIPE, SIG_IGN);

    int nworkers = std::max(16, 2 * std::max(1, cfg.server.client_threads));
    std::cerr << "[lb] listening on " << cfg.load_balancer.ip << ":"
              << cfg.load_balancer.port << " algo=" << algo_name(g_algo)
              << " backends=" << g_backends.size()
              << " health_interval=" << g_health_interval_ms << "ms"
              << " workers=" << nworkers << "\n";

    // One synchronous probe round before accepting, so a client connecting
    // immediately does not race an all-unhealthy roster and get a spurious ERR.
    for (size_t i = 0; i < g_backends.size(); i++)
        probe_once(static_cast<int>(i));

    std::vector<std::thread> health, workers;
    for (size_t i = 0; i < g_backends.size(); i++)
        health.emplace_back(health_loop, static_cast<int>(i));
    for (int i = 0; i < nworkers; i++) workers.emplace_back(accept_loop);

    for (auto& t : workers) t.join();   // exit after signal, in-flight drained.
    for (auto& t : health) t.join();

    if (g_listen_fd >= 0) ::close(g_listen_fd);

    // B5: per-backend forwarded counts.
    std::cerr << "\n[lb] shutdown summary (algo=" << algo_name(g_algo) << ")\n";
    long total = 0;
    for (auto* b : g_backends) total += b->forwarded.load();
    for (size_t i = 0; i < g_backends.size(); i++) {
        long f = g_backends[i]->forwarded.load();
        double frac = total ? 100.0 * f / total : 0.0;
        std::cerr << "  backend " << i << " (" << g_backends[i]->ip << ":"
                  << g_backends[i]->port << ") : " << f << " requests ("
                  << frac << "%)\n";
    }
    std::cerr << "  total forwarded : " << total << "\n";
    g_health_log.close();
    return 0;
}
