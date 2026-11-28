#pragma once

#include "dns_asn.hpp"
#include "prober.hpp"
#include "stats.hpp"
#include "types.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace winmtr {

class TraceEngine {
public:
    using UpdateCallback = std::function<void(const TraceSnapshot&)>;

    explicit TraceEngine(std::unique_ptr<IProber> prober = nullptr);
    ~TraceEngine();

    TraceEngine(const TraceEngine&) = delete;
    TraceEngine& operator=(const TraceEngine&) = delete;

    // Starts tracing the target specified in cfg. Returns false on DNS/validation error.
    bool start(const TraceConfig& cfg, std::string* error_out = nullptr);

    // Starts tracing a pre-resolved IP (useful for tests or explicit IP starts).
    bool start_resolved(const TraceConfig& cfg, const IpAddress& resolved_target);

    void stop();
    void pause();
    void resume();
    void reset_stats();

    bool is_running() const noexcept { return running_.load(); }
    bool is_paused() const noexcept { return paused_.load(); }

    TraceSnapshot snapshot() const;
    void set_update_callback(UpdateCallback cb);

    // Blocks until trace finishes (useful in --report mode with max_cycles > 0).
    void wait();

private:
    std::unique_ptr<IProber> prober_;
    TraceStatistics stats_;
    DnsAsnCache dns_cache_;

    TraceConfig config_;
    IpAddress resolved_target_;

    std::atomic<bool> running_{false};
    std::atomic<bool> paused_{false};
    std::atomic<bool> stop_requested_{false};

    mutable std::mutex cb_mutex_;
    UpdateCallback update_cb_;

    std::mutex state_mutex_;
    std::condition_variable state_cv_;

    std::thread coordinator_thread_;

    // Async DNS/ASN worker queue
    std::mutex dns_mutex_;
    std::condition_variable dns_cv_;
    std::vector<std::pair<int, IpAddress>> dns_queue_;
    std::unordered_set<std::string> dns_enqueued_;
    std::thread dns_thread_;

    void coordinator_loop();
    void dns_worker_loop();
    void enqueue_enrichment(int ttl, const IpAddress& ip);
    void notify_update();
};

} // namespace winmtr
