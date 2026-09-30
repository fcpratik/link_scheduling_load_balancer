#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "config.hpp"
#include "net.hpp"

enum class Policy { FCFS, SJF, RR, DRR };

struct Options {
    Policy policy = Policy::FCFS;
    bool policy_set = false;
    size_t quantum = 0;
    bool quantum_set = false;
    std::string file_dir;
    bool file_set = false;
    int p = 1;
    std::string config_path = "config.json";
    std::string metrics_out = "metrics.csv";
};

static Options g_opts;
static int g_listen_fd = -1;
static std::atomic<bool> g_stop{false};

static uint64_t now_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + ts.tv_nsec;
}

enum class Op { GET, PUT };

struct Request {
    uint64_t id = 0;
    Op op = Op::GET;
    std::string filename;
    size_t declared_bytes = 0;

    int fd = -1;
    std::string leftover;

    std::shared_ptr<std::string> content;
    bool header_sent = false;

    std::shared_ptr<std::ofstream> out;
    std::string tmp_path;
    std::string final_path;

    size_t offset = 0;
    size_t deficit = 0;
    uint64_t rounds = 0;
    uint64_t forfeited_bytes = 0;

    bool started = false;
    uint64_t arrival_ns = 0;
    uint64_t start_ns = 0;
    uint64_t finish_ns = 0;
};
using ReqPtr = std::shared_ptr<Request>;

class Scheduler {
public:
    explicit Scheduler(Policy p) : policy_(p) {}

    void push(const ReqPtr& r) {
        {
            std::lock_guard<std::mutex> lk(m_);
            q_.push_back(r);
        }
        cv_.notify_one();
    }

    ReqPtr pop() {
        std::unique_lock<std::mutex> lk(m_);
        cv_.wait(lk, [&] { return !q_.empty() || drain_; });
        if (q_.empty()) return nullptr;
        size_t idx = select_index();
        ReqPtr r = q_[idx];
        q_.erase(q_.begin() + static_cast<long>(idx));
        return r;
    }

    size_t depth() {
        std::lock_guard<std::mutex> lk(m_);
        return q_.size();
    }

    void begin_drain() {
        {
            std::lock_guard<std::mutex> lk(m_);
            drain_ = true;
        }
        cv_.notify_all();
    }

private:
    size_t select_index() {
        if (policy_ != Policy::SJF) return 0;
        size_t best = 0;
        for (size_t i = 1; i < q_.size(); i++) {
            if (q_[i]->declared_bytes < q_[best]->declared_bytes ||
                (q_[i]->declared_bytes == q_[best]->declared_bytes &&
                 q_[i]->id < q_[best]->id)) {
                best = i;
            }
        }
        return best;
    }

    Policy policy_;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<ReqPtr> q_;
    bool drain_ = false;
};

static Scheduler* g_sched = nullptr;

struct MetricRow {
    uint64_t id;
    std::string op;
    std::string filename;
    size_t bytes;
    uint64_t rounds;
    uint64_t forfeited_bytes;
    uint64_t arrival_ns;
    uint64_t start_ns;
    uint64_t finish_ns;
};
static std::mutex g_metrics_m;
static std::vector<MetricRow> g_metrics;
static std::atomic<uint64_t> g_a14_fired{0};

static void record(const ReqPtr& r) {
    std::lock_guard<std::mutex> lk(g_metrics_m);
    g_metrics.push_back({r->id, r->op == Op::GET ? "GET" : "PUT", r->filename,
                         r->declared_bytes, r->rounds, r->forfeited_bytes,
                         r->arrival_ns, r->start_ns, r->finish_ns});
}

static bool valid_name(const std::string& name) {
    if (name.empty()) return false;
    if (name == "." || name == "..") return false;
    if (name.find('/') != std::string::npos) return false;
    return true;
}

static void send_err(int fd, const std::string& reason) {
    net::send_all(fd, "ERR " + reason + "\n");
}

static size_t next_line_len(const std::string& c, size_t off) {
    size_t nl = c.find('\n', off);
    if (nl == std::string::npos) return c.size() - off;
    return nl - off + 1;
}

enum class RoundResult { DONE, PREEMPTED, FAILED };

static RoundResult serve_get_round(const ReqPtr& r) {
    const std::string& c = *r->content;
    const size_t size = r->declared_bytes;

    if (!r->header_sent) {
        if (!net::send_all(r->fd, "OK " + std::to_string(size) + "\n"))
            return RoundResult::FAILED;
        r->header_sent = true;
    }

    size_t allowance = SIZE_MAX;
    if (g_opts.policy == Policy::RR) allowance = g_opts.quantum;
    else if (g_opts.policy == Policy::DRR) allowance = r->deficit + g_opts.quantum;

    size_t sent = 0;
    std::vector<size_t> chosen;
    while (r->offset + sent < size) {
        size_t ll = next_line_len(c, r->offset + sent);
        if (g_opts.policy == Policy::RR && sent == 0 && ll > g_opts.quantum) {
            chosen.push_back(ll);
            sent += ll;
            g_a14_fired.fetch_add(1);
            break;
        }
        if (sent + ll <= allowance) {
            chosen.push_back(ll);
            sent += ll;
        } else {
            break;
        }
    }

    size_t pos = r->offset;
    for (size_t i = 0; i < chosen.size();) {
        size_t group = 0;
        size_t j = i;
        for (int k = 0; k < g_opts.p && j < chosen.size(); k++, j++)
            group += chosen[j];
        if (!net::send_all(r->fd, c.data() + pos, group))
            return RoundResult::FAILED;
        pos += group;
        i = j;
    }
    r->offset += sent;

    if (r->offset >= size) {
        r->deficit = 0;
        return RoundResult::DONE;
    }
    if (g_opts.policy == Policy::RR) {
        if (allowance > sent) r->forfeited_bytes += (allowance - sent);
    } else if (g_opts.policy == Policy::DRR) {
        r->deficit = allowance - sent;
    }
    return RoundResult::PREEMPTED;
}

static RoundResult serve_put_round(const ReqPtr& r) {
    size_t remaining = r->declared_bytes - r->offset;
    size_t allowance = remaining;
    if (g_opts.policy == Policy::RR || g_opts.policy == Policy::DRR)
        allowance = std::min(g_opts.quantum, remaining);
    size_t to_read = std::min(allowance, remaining);

    if (to_read > 0) {
        std::string chunk;
        if (!net::recv_exact(r->fd, r->leftover, to_read, chunk))
            return RoundResult::FAILED;
        r->out->write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        if (!r->out->good()) return RoundResult::FAILED;
        r->offset += to_read;
    }

    if (r->offset >= r->declared_bytes) {
        r->out->flush();
        r->out->close();
        if (std::rename(r->tmp_path.c_str(), r->final_path.c_str()) != 0) {
            ::unlink(r->tmp_path.c_str());
            net::send_all(r->fd, "ERR could not store file\n");
            return RoundResult::FAILED;
        }
        if (!net::send_all(r->fd, "OK 0\n")) return RoundResult::FAILED;
        return RoundResult::DONE;
    }
    return RoundResult::PREEMPTED;
}

static void worker_loop() {
    while (true) {
        ReqPtr r = g_sched->pop();
        if (!r) break;
        if (!r->started) {
            r->started = true;
            r->start_ns = now_ns();
        }
        r->rounds++;

        RoundResult res = (r->op == Op::GET) ? serve_get_round(r)
                                             : serve_put_round(r);
        if (res == RoundResult::DONE) {
            r->finish_ns = now_ns();
            record(r);
            ::close(r->fd);
        } else if (res == RoundResult::PREEMPTED) {
            g_sched->push(r);
        } else {
            ::close(r->fd);
            if (r->op == Op::PUT && !r->tmp_path.empty())
                ::unlink(r->tmp_path.c_str());
        }
    }
}

static std::atomic<uint64_t> g_next_id{1};

static void handle_admission(int cfd) {
    net::set_recv_timeout(cfd, 5);
    std::string line, leftover;
    if (!net::read_line(cfd, line, leftover)) {
        ::close(cfd);
        return;
    }

    std::istringstream iss(line);
    std::string verb;
    iss >> verb;

    std::string extra;

    if (verb == "HEALTH") {
        if (iss >> extra) { send_err(cfd, "malformed HEALTH request"); ::close(cfd); return; }
        net::send_all(cfd, "OK " + std::to_string(g_sched->depth()) + "\n");
        ::close(cfd);
        return;
    }

    if (verb == "GET") {
        std::string name;
        iss >> name;
        if (name.empty()) { send_err(cfd, "malformed GET request"); ::close(cfd); return; }
        if (iss >> extra) { send_err(cfd, "malformed GET request"); ::close(cfd); return; }
        if (!valid_name(name)) { send_err(cfd, "invalid filename"); ::close(cfd); return; }
        std::ifstream f(g_opts.file_dir + "/" + name, std::ios::binary);
        if (!f) { send_err(cfd, "no such file"); ::close(cfd); return; }
        std::stringstream ss;
        ss << f.rdbuf();
        auto content = std::make_shared<std::string>(ss.str());

        auto r = std::make_shared<Request>();
        r->id = g_next_id.fetch_add(1);
        r->op = Op::GET;
        r->filename = name;
        r->declared_bytes = content->size();
        r->content = content;
        r->fd = cfd;
        r->leftover = leftover;
        r->arrival_ns = now_ns();
        g_sched->push(r);
        return;
    }

    if (verb == "PUT") {
        std::string name, bytes_s;
        iss >> name >> bytes_s;
        if (name.empty() || bytes_s.empty()) {
            send_err(cfd, "malformed PUT request"); ::close(cfd); return;
        }
        if (iss >> extra) { send_err(cfd, "malformed PUT request"); ::close(cfd); return; }
        if (!valid_name(name)) { send_err(cfd, "invalid filename"); ::close(cfd); return; }
        size_t nbytes = 0;
        try {
            size_t idx = 0;
            long long v = std::stoll(bytes_s, &idx);
            if (idx != bytes_s.size() || v < 0) throw std::runtime_error("bad");
            nbytes = static_cast<size_t>(v);
        } catch (...) {
            send_err(cfd, "non-numeric byte count"); ::close(cfd); return;
        }

        uint64_t rid = g_next_id.fetch_add(1);
        std::string final_path = g_opts.file_dir + "/" + name;
        std::string tmp_path = g_opts.file_dir + "/." + name + ".tmp." + std::to_string(rid);
        auto out = std::make_shared<std::ofstream>(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out->good()) { send_err(cfd, "cannot open destination"); ::close(cfd); return; }

        if (!net::send_all(cfd, "OK 0\n")) { ::close(cfd); ::unlink(tmp_path.c_str()); return; }

        auto r = std::make_shared<Request>();
        r->id = rid;
        r->op = Op::PUT;
        r->filename = name;
        r->declared_bytes = nbytes;
        r->out = out;
        r->tmp_path = tmp_path;
        r->final_path = final_path;
        r->fd = cfd;
        r->leftover = leftover;
        r->arrival_ns = now_ns();
        g_sched->push(r);
        return;
    }

    send_err(cfd, "unknown verb");
    ::close(cfd);
}

static void admission_loop() {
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
        handle_admission(cfd);
    }
}

static void write_metrics() {
    std::ofstream out(g_opts.metrics_out, std::ios::trunc);
    out << "request_id,op,filename,bytes,rounds,forfeited_bytes,arrival_ns,start_ns,finish_ns\n";
    std::lock_guard<std::mutex> lk(g_metrics_m);
    for (const auto& m : g_metrics) {
        out << m.id << ',' << m.op << ',' << m.filename << ',' << m.bytes << ','
            << m.rounds << ',' << m.forfeited_bytes << ',' << m.arrival_ns << ','
            << m.start_ns << ',' << m.finish_ns << '\n';
    }
}

static void print_summary() {
    std::lock_guard<std::mutex> lk(g_metrics_m);
    size_t gets = 0, puts = 0;
    double sum_wait = 0, sum_resp = 0;
    uint64_t total_forf = 0;
    for (const auto& m : g_metrics) {
        if (m.op == "GET") gets++; else puts++;
        sum_wait += (m.start_ns - m.arrival_ns) / 1e6;
        sum_resp += (m.finish_ns - m.arrival_ns) / 1e6;
        total_forf += m.forfeited_bytes;
    }
    size_t n = g_metrics.size();
    std::cerr << "\n[server] shutdown summary\n"
              << "  completed requests : " << n << " (GET " << gets
              << ", PUT " << puts << ")\n";
    if (n) {
        std::cerr << "  mean waiting  (ms) : " << (sum_wait / n) << "\n"
                  << "  mean response (ms) : " << (sum_resp / n) << "\n";
    }
    std::cerr << "  A14 fired          : " << g_a14_fired.load() << " time(s)\n"
              << "  total forfeited B  : " << total_forf << "\n"
              << "  metrics written to : " << g_opts.metrics_out << "\n";
}

static void on_signal(int) {
    g_stop.store(true);
    if (g_listen_fd >= 0) ::shutdown(g_listen_fd, SHUT_RDWR);
}

static bool parse_policy(const std::string& s, Policy& p) {
    if (s == "fcfs") p = Policy::FCFS;
    else if (s == "sjf") p = Policy::SJF;
    else if (s == "rr") p = Policy::RR;
    else if (s == "drr") p = Policy::DRR;
    else return false;
    return true;
}

static int usage() {
    std::cerr << "usage: server --sched <fcfs|sjf|rr|drr> --file <dir> "
                 "[--quantum <bytes>] [--p <N>] [--config <path>] "
                 "[--metrics-out <path>]\n";
    return 2;
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto need = [&](const char* name) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << "error: " << name << " requires an argument\n";
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--sched") {
            if (!parse_policy(need("--sched"), g_opts.policy)) {
                std::cerr << "error: --sched must be one of fcfs, sjf, rr, drr\n";
                return 2;
            }
            g_opts.policy_set = true;
        } else if (a == "--quantum") {
            std::string v = need("--quantum");
            try { g_opts.quantum = std::stoul(v); }
            catch (...) { std::cerr << "error: --quantum must be a number\n"; return 2; }
            g_opts.quantum_set = true;
        } else if (a == "--file") {
            g_opts.file_dir = need("--file");
            g_opts.file_set = true;
        } else if (a == "--p") {
            std::string v = need("--p");
            try { g_opts.p = std::stoi(v); }
            catch (...) { std::cerr << "error: --p must be a number\n"; return 2; }
            if (g_opts.p < 1) { std::cerr << "error: --p must be >= 1\n"; return 2; }
        } else if (a == "--config") {
            g_opts.config_path = need("--config");
        } else if (a == "--metrics-out") {
            g_opts.metrics_out = need("--metrics-out");
        } else if (a == "-h" || a == "--help") {
            return usage();
        } else {
            std::cerr << "error: unknown argument '" << a << "'\n";
            return usage();
        }
    }

    if (!g_opts.policy_set) { std::cerr << "error: missing required flag --sched\n"; return 2; }
    if (!g_opts.file_set)   { std::cerr << "error: missing required flag --file\n"; return 2; }
    bool needs_q = (g_opts.policy == Policy::RR || g_opts.policy == Policy::DRR);
    if (needs_q && !g_opts.quantum_set) {
        std::cerr << "error: --quantum is required when --sched is rr or drr\n";
        return 2;
    }
    if (!needs_q && g_opts.quantum_set) {
        std::cerr << "error: --quantum is rejected when --sched is fcfs or sjf\n";
        return 2;
    }
    if (needs_q && g_opts.quantum == 0) {
        std::cerr << "error: --quantum must be positive\n";
        return 2;
    }

    Config cfg;
    try {
        cfg = Config::load(g_opts.config_path, false);
    } catch (const ConfigError& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }

    g_listen_fd = net::listen_on(cfg.server.ip, cfg.server.port);
    if (g_listen_fd < 0) {
        std::cerr << "error: cannot bind " << cfg.server.ip << ":"
                  << cfg.server.port << " (" << std::strerror(errno) << ")\n";
        return 1;
    }

    Scheduler sched(g_opts.policy);
    g_sched = &sched;

    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);
    std::signal(SIGPIPE, SIG_IGN);

    int nworkers = std::max(1, cfg.server.server_threads);
    int nadmit = std::max(8, 2 * std::max(1, cfg.server.client_threads));

    const char* pol =
        g_opts.policy == Policy::FCFS ? "fcfs" :
        g_opts.policy == Policy::SJF  ? "sjf"  :
        g_opts.policy == Policy::RR   ? "rr"   : "drr";
    std::cerr << "[server] listening on " << cfg.server.ip << ":" << cfg.server.port
              << " sched=" << pol;
    if (needs_q) std::cerr << " quantum=" << g_opts.quantum;
    std::cerr << " workers=" << nworkers << " admit=" << nadmit
              << " p=" << g_opts.p << " dir=" << g_opts.file_dir << "\n";

    std::vector<std::thread> workers, admitters;
    for (int i = 0; i < nworkers; i++) workers.emplace_back(worker_loop);
    for (int i = 0; i < nadmit; i++) admitters.emplace_back(admission_loop);

    for (auto& t : admitters) t.join();
    sched.begin_drain();
    for (auto& t : workers) t.join();

    if (g_listen_fd >= 0) ::close(g_listen_fd);
    print_summary();
    write_metrics();
    return 0;
}
