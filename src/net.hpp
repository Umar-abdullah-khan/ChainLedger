// net.hpp - thin portable socket layer (POSIX sockets on Linux, Winsock on Windows)
#pragma once
#include "util.hpp"
#include <string>
#include <cstring>
#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  typedef SOCKET sock_t;
  #define CL_BAD_SOCKET INVALID_SOCKET
  #define CL_SEND_FLAGS 0
  inline void sockClose(sock_t s) { closesocket(s); }
  inline void sockShutdown(sock_t s) { shutdown(s, SD_BOTH); }
  inline void netInit() { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); }
#else
  #include <sys/types.h>
  #include <sys/socket.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <arpa/inet.h>
  #include <netdb.h>
  #include <unistd.h>
  #include <signal.h>
  typedef int sock_t;
  #define CL_BAD_SOCKET (-1)
  #ifdef MSG_NOSIGNAL
    #define CL_SEND_FLAGS MSG_NOSIGNAL
  #else
    #define CL_SEND_FLAGS 0
  #endif
  inline void sockClose(sock_t s) { close(s); }
  inline void sockShutdown(sock_t s) { shutdown(s, SHUT_RDWR); }
  inline void netInit() { signal(SIGPIPE, SIG_IGN); }
#endif

namespace cl {
inline sock_t listenOn(int port) {
    sock_t s = socket(AF_INET, SOCK_STREAM, 0);
    if (s == CL_BAD_SOCKET) return s;
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&yes, sizeof(yes));
    sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((unsigned short)port);
    if (bind(s, (sockaddr*)&a, sizeof(a)) != 0 || listen(s, 64) != 0) { sockClose(s); return CL_BAD_SOCKET; }
    return s;
}

inline sock_t connectTo(const std::string& host, int port) {
    addrinfo hints, *res = nullptr;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) return CL_BAD_SOCKET;
    sock_t s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == CL_BAD_SOCKET) { freeaddrinfo(res); return s; }
    if (connect(s, res->ai_addr, (int)res->ai_addrlen) != 0) { sockClose(s); freeaddrinfo(res); return CL_BAD_SOCKET; }
    freeaddrinfo(res);
    return s;
}

inline std::string peerIp(sock_t s) {
    sockaddr_in a;
    socklen_t l = sizeof(a);
    if (getpeername(s, (sockaddr*)&a, &l) != 0) return "?";
    char buf[64];
    inet_ntop(AF_INET, &a.sin_addr, buf, sizeof(buf));
    return buf;
}

inline bool sendAll(sock_t s, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        int n = (int)send(s, data.data() + sent, (int)(data.size() - sent), CL_SEND_FLAGS);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

// Reads text lines (terminated by '\n') from a stream socket.
class LineReader {
public:
    explicit LineReader(sock_t s) : s_(s) {}
    bool readLine(std::string& out) {
        for (;;) {
            size_t p = buf_.find('\n');
            if (p != std::string::npos) {
                out = buf_.substr(0, p);
                if (!out.empty() && out.back() == '\r') out.pop_back();
                buf_.erase(0, p + 1);
                return true;
            }
            char tmp[8192];
            int n = (int)recv(s_, tmp, sizeof(tmp), 0);
            if (n <= 0) return false;
            buf_.append(tmp, (size_t)n);
            if (buf_.size() > 64u * 1024u * 1024u) return false;   // refuse absurdly long lines
        }
    }
private:
    sock_t s_;
    std::string buf_;
};
} // namespace cl
