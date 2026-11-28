#pragma once

#include "types.hpp"

#include <atomic>
#include <functional>
#include <thread>

namespace winmtr {

class LocalHttpApiServer {
public:
    using SnapshotProvider = std::function<TraceSnapshot()>;

    LocalHttpApiServer() = default;
    ~LocalHttpApiServer();

    LocalHttpApiServer(const LocalHttpApiServer&) = delete;
    LocalHttpApiServer& operator=(const LocalHttpApiServer&) = delete;

    bool start(int port, SnapshotProvider provider);
    void stop();
    bool is_running() const noexcept { return running_.load(); }
    int port() const noexcept { return port_; }

private:
    std::atomic<bool> running_{false};
    int port_ = 0;
    intptr_t listen_fd_ = -1;
    SnapshotProvider provider_;
    std::thread server_thread_;

    void serve_loop();
    void handle_client(intptr_t client_fd);
};

} // namespace winmtr
