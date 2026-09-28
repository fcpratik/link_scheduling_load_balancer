// net.hpp — thin POSIX socket helpers and wire-protocol framing shared by the
// server, client, and (Part B) load balancer.
//
// Wire protocol (from the assignment):
//   Requests:  "GET <name>\n", "PUT <name> <bytes>\n", "HEALTH\n"
//   Responses: "OK <n>\n", "ERR <reason>\n"
// The header line is delimited by '\n'. A single recv() may return the header
// line plus the first bytes of the body, so read_line() returns any leftover
// bytes for the caller to feed to the body reader.
#ifndef ACN_NET_HPP
#define ACN_NET_HPP

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <string>

namespace net {

// Send exactly len bytes; loops over partial sends (A6: a blocking send() may
// accept fewer bytes than offered). Returns true on success.
inline bool send_all(int fd, const char* buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = ::send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

inline bool send_all(int fd, const std::string& s) {
    return send_all(fd, s.data(), s.size());
}

// Read exactly len bytes into out (appended). leftover holds bytes already
// buffered from an earlier recv; they are consumed first. Returns true on
// success, false on EOF/error/timeout before len bytes arrive.
inline bool recv_exact(int fd, std::string& leftover, size_t len, std::string& out) {
    while (out.size() < len) {
        if (!leftover.empty()) {
            size_t take = std::min(leftover.size(), len - out.size());
            out.append(leftover.data(), take);
            leftover.erase(0, take);
            continue;
        }
        char tmp[65536];
        size_t want = std::min(sizeof(tmp), len - out.size());
        ssize_t n = ::recv(fd, tmp, want, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false; // peer closed early
        out.append(tmp, static_cast<size_t>(n));
    }
    return true;
}

// Read a single '\n'-terminated line. On success, line holds the line WITHOUT
// the trailing '\n', and leftover holds any bytes that followed it in the same
// recv (the start of the body). Returns false on EOF/error/timeout.
inline bool read_line(int fd, std::string& line, std::string& leftover) {
    line.clear();
    std::string buf = leftover;
    leftover.clear();
    size_t nl = buf.find('\n');
    while (nl == std::string::npos) {
        char tmp[65536];
        ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        buf.append(tmp, static_cast<size_t>(n));
        nl = buf.find('\n');
    }
    line = buf.substr(0, nl);
    leftover = buf.substr(nl + 1);
    return true;
}

// Apply a receive timeout so a silent client cannot pin a thread (A5).
inline void set_recv_timeout(int fd, int seconds) {
    struct timeval tv;
    tv.tv_sec = seconds;
    tv.tv_usec = 0;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}

// Millisecond-granularity receive timeout (so sub-second health intervals work).
inline void set_recv_timeout_ms(int fd, int ms) {
    struct timeval tv;
    tv.tv_sec = ms / 1000;
    tv.tv_usec = (ms % 1000) * 1000;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
}

// Connect to ip:port, returning the fd or -1 on failure.
inline int connect_to(const std::string& ip, int port) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (::inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
        ::close(fd);
        return -1;
    }
    if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

// Create, bind, and listen on ip:port with SO_REUSEADDR (A26). Returns fd or -1.
inline int listen_on(const std::string& ip, int port, int backlog = 128) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int yes = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (::inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) != 1) {
        ::close(fd);
        return -1;
    }
    if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }
    if (::listen(fd, backlog) < 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

} // namespace net

#endif // ACN_NET_HPP
