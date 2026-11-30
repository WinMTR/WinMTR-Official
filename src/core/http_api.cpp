#include "http_api.hpp"
#include "exporter.hpp"

#include <cstring>
#include <sstream>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace winmtr {

namespace {

void close_sock(intptr_t fd) {
    if (fd < 0) return;
#ifdef _WIN32
    closesocket(static_cast<SOCKET>(fd));
#else
    ::close(static_cast<int>(fd));
#endif
}

std::string build_http_response(int status, const char* status_text, const char* content_type, const std::string& body) {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << status << " " << status_text << "\r\n"
        << "Content-Type: " << content_type << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Access-Control-Allow-Origin: *\r\n"
        << "Connection: close\r\n\r\n"
        << body;
    return oss.str();
}

} // namespace

LocalHttpApiServer::~LocalHttpApiServer() {
    stop();
}

bool LocalHttpApiServer::start(int port, SnapshotProvider provider) {
    stop();
    if (port <= 0 || port > 65535 || !provider) return false;

    intptr_t s = static_cast<intptr_t>(::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    if (s < 0) return false;

    int opt = 1;
    setsockopt(static_cast<int>(s), SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    if (::bind(static_cast<int>(s), reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        close_sock(s);
        return false;
    }
    if (::listen(static_cast<int>(s), 8) != 0) {
        close_sock(s);
        return false;
    }

    listen_fd_ = s;
    port_ = port;
    provider_ = std::move(provider);
    running_.store(true);
    server_thread_ = std::thread(&LocalHttpApiServer::serve_loop, this);
    return true;
}

void LocalHttpApiServer::stop() {
    running_.store(false);
    if (server_thread_.joinable()) {
        server_thread_.join();
    }
    if (listen_fd_ >= 0) {
        close_sock(listen_fd_);
        listen_fd_ = -1;
    }
    port_ = 0;
}

void LocalHttpApiServer::serve_loop() {
    while (running_.load()) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(static_cast<int>(listen_fd_), &rfds);

        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 100000; // 100 ms

        int ready = ::select(static_cast<int>(listen_fd_) + 1, &rfds, nullptr, nullptr, &tv);
        if (ready <= 0) {
            continue;
        }
        if (!running_.load()) break;

        sockaddr_in client_addr{};
#ifdef _WIN32
        int client_len = sizeof(client_addr);
#else
        socklen_t client_len = sizeof(client_addr);
#endif
        intptr_t cfd = static_cast<intptr_t>(::accept(
            static_cast<int>(listen_fd_),
            reinterpret_cast<sockaddr*>(&client_addr),
            &client_len));
        if (cfd < 0) {
            if (!running_.load()) break;
            continue;
        }
        handle_client(cfd);
        close_sock(cfd);
    }
}

void LocalHttpApiServer::handle_client(intptr_t client_fd) {
    char buf[2048] = {};
    int n = static_cast<int>(::recv(static_cast<int>(client_fd), buf, sizeof(buf) - 1, 0));
    if (n <= 0) return;

    std::string req(buf, static_cast<size_t>(n));
    std::string response;

    if (req.rfind("GET /metrics", 0) == 0) {
        auto snap = provider_();
        response = build_http_response(200, "OK", "text/plain; version=0.0.4; charset=utf-8", export_prometheus(snap));
    } else if (req.rfind("GET /api/v1/snapshot", 0) == 0 || req.rfind("GET / ", 0) == 0) {
        auto snap = provider_();
        response = build_http_response(200, "OK", "application/json; charset=utf-8", export_json(snap, true));
    } else if (req.rfind("GET /health", 0) == 0) {
        response = build_http_response(200, "OK", "application/json; charset=utf-8", "{\"status\":\"ok\"}\n");
    } else {
        response = build_http_response(404, "Not Found", "application/json", "{\"error\":\"not found\"}\n");
    }

    ::send(static_cast<int>(client_fd), response.data(), static_cast<int>(response.size()), 0);
}

} // namespace winmtr
