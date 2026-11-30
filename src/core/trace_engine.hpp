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

    bool is_running() const noexcept;
    bool is_paused() const noexcept;

    TraceSnapshot snapshot() const;
    void set_update_callback(UpdateCallback cb);

    // Blocks until trace finishes (useful in --report mode with max_cycles > 0).
    void wait();

private:
    struct SharedCore {
        std::shared_ptr<IProber> prober;
        TraceStatistics stats;
        DnsAsnCache dns_cache;
        mutable std::mutex cb_mutex;
        UpdateCallback update_cb;
    };

    struct RunState {
        TraceConfig config;
        IpAddress resolved_target;

        std::atomic<bool> running{true};
        std::atomic<bool> paused{false};
        std::atomic<bool> stop_requested{false};

        std::mutex state_mutex;
        std::condition_variable state_cv;

        std::mutex dns_mutex;
        std::condition_variable dns_cv;
        std::vector<std::pair<int, IpAddress>> dns_queue;
        std::unordered_set<std::string> dns_enqueued;
    };

    std::shared_ptr<SharedCore> core_;
    mutable std::mutex run_mutex_;
    std::shared_ptr<RunState> current_run_;

    std::thread coordinator_thread_;
    std::thread dns_thread_;

    static void coordinator_loop(std::shared_ptr<SharedCore> core, std::shared_ptr<RunState> run);
    static void dns_worker_loop(std::shared_ptr<SharedCore> core, std::shared_ptr<RunState> run);
    static void enqueue_enrichment(const std::shared_ptr<RunState>& run, int ttl, const IpAddress& ip);
    static void notify_update(const std::shared_ptr<SharedCore>& core, const std::shared_ptr<RunState>& run);
};

} // namespace winmtr
