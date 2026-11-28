#include "trace_engine.hpp"

#include <algorithm>
#include <chrono>
#include <future>

namespace winmtr {

TraceEngine::TraceEngine(std::unique_ptr<IProber> prober)
    : prober_(prober ? std::move(prober) : create_platform_prober()) {}

TraceEngine::~TraceEngine() {
    stop();
}

void TraceEngine::set_update_callback(UpdateCallback cb) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    update_cb_ = std::move(cb);
}

bool TraceEngine::start(const TraceConfig& cfg, std::string* error_out) {
    TraceConfig clean = cfg;
    clean.clamp();

    auto resolved = resolve_target_host(clean.target, clean.family, error_out);
    if (!resolved) {
        return false;
    }
    return start_resolved(clean, *resolved);
}

bool TraceEngine::start_resolved(const TraceConfig& cfg, const IpAddress& resolved_target) {
    stop();

    config_ = cfg;
    config_.clamp();
    resolved_target_ = resolved_target;

    stats_.configure(config_, resolved_target_);
    stats_.set_running(true);
    stats_.set_paused(false);

    {
        std::lock_guard<std::mutex> lock(dns_mutex_);
        dns_queue_.clear();
        dns_enqueued_.clear();
    }

    stop_requested_.store(false);
    paused_.store(false);
    running_.store(true);

    dns_thread_ = std::thread(&TraceEngine::dns_worker_loop, this);
    coordinator_thread_ = std::thread(&TraceEngine::coordinator_loop, this);
    return true;
}

void TraceEngine::stop() {
    stop_requested_.store(true);
    paused_.store(false);
    state_cv_.notify_all();
    dns_cv_.notify_all();

    if (coordinator_thread_.joinable()) {
        coordinator_thread_.join();
    }
    if (dns_thread_.joinable()) {
        dns_thread_.join();
    }
    running_.store(false);
    stats_.set_running(false);
    stats_.set_paused(false);
}

void TraceEngine::pause() {
    if (!running_.load()) return;
    paused_.store(true);
    stats_.set_paused(true);
    notify_update();
}

void TraceEngine::resume() {
    if (!running_.load()) return;
    paused_.store(false);
    stats_.set_paused(false);
    state_cv_.notify_all();
    notify_update();
}

void TraceEngine::reset_stats() {
    stats_.reset_stats();
    {
        std::lock_guard<std::mutex> lock(dns_mutex_);
        dns_enqueued_.clear();
    }
    notify_update();
}

TraceSnapshot TraceEngine::snapshot() const {
    return stats_.snapshot();
}

void TraceEngine::wait() {
    if (coordinator_thread_.joinable()) {
        coordinator_thread_.join();
    }
    stop_requested_.store(true);
    dns_cv_.notify_all();
    if (dns_thread_.joinable()) {
        dns_thread_.join();
    }
    running_.store(false);
    stats_.set_running(false);
}

void TraceEngine::notify_update() {
    UpdateCallback cb;
    {
        std::lock_guard<std::mutex> lock(cb_mutex_);
        cb = update_cb_;
    }
    if (cb) {
        cb(stats_.snapshot());
    }
}

void TraceEngine::enqueue_enrichment(int ttl, const IpAddress& ip) {
    if (!ip.is_valid() || (!config_.resolve_dns && !config_.lookup_asn)) return;
    std::string key = std::to_string(ttl) + "|" + ip.to_string();
    {
        std::lock_guard<std::mutex> lock(dns_mutex_);
        if (dns_enqueued_.find(key) != dns_enqueued_.end()) return;
        dns_enqueued_.insert(key);
        dns_queue_.emplace_back(ttl, ip);
    }
    dns_cv_.notify_one();
}

void TraceEngine::dns_worker_loop() {
    while (true) {
        std::pair<int, IpAddress> item;
        {
            std::unique_lock<std::mutex> lock(dns_mutex_);
            dns_cv_.wait(lock, [this]() {
                return stop_requested_.load() || !dns_queue_.empty();
            });
            if (stop_requested_.load() && dns_queue_.empty()) {
                break;
            }
            item = dns_queue_.back();
            dns_queue_.pop_back();
        }

        if (config_.resolve_dns) {
            std::string host = dns_cache_.resolve_ptr(item.second);
            if (!host.empty()) {
                stats_.set_hostname(item.first, item.second, host);
            }
        }
        if (config_.lookup_asn) {
            auto asn = dns_cache_.resolve_asn(item.second);
            if (asn) {
                stats_.set_asn(item.first, item.second, asn->asn, asn->org);
            }
        }
        notify_update();
    }
}

void TraceEngine::coordinator_loop() {
    int cycle = 0;

    while (!stop_requested_.load()) {
        // Wait while paused
        {
            std::unique_lock<std::mutex> lock(state_mutex_);
            state_cv_.wait(lock, [this]() {
                return stop_requested_.load() || !paused_.load();
            });
        }
        if (stop_requested_.load()) break;

        if (config_.max_cycles > 0 && cycle >= config_.max_cycles) {
            break;
        }

        auto round_start = std::chrono::steady_clock::now();
        int max_ttl = stats_.active_hop_count();
        if (cycle == 0) {
            max_ttl = config_.max_hops;
        }
        max_ttl = std::clamp(max_ttl, 1, config_.max_hops);

        // Launch probes for TTL 1..max_ttl concurrently for this cycle
        std::vector<std::future<ProbeResult>> futures;
        futures.reserve(static_cast<size_t>(max_ttl));
        for (int ttl = 1; ttl <= max_ttl; ++ttl) {
            futures.push_back(std::async(std::launch::async, [this, ttl]() {
                return prober_->probe(resolved_target_, ttl, config_);
            }));
        }

        for (auto& fut : futures) {
            ProbeResult r = fut.get();
            if (stop_requested_.load()) break;
            stats_.record_probe(r);
            if (r.received && r.responder.is_valid()) {
                enqueue_enrichment(r.ttl, r.responder);
            }
        }

        ++cycle;
        notify_update();

        if (config_.max_cycles > 0 && cycle >= config_.max_cycles) {
            break;
        }

        // Sleep for the remainder of the configured interval, waking immediately on stop
        auto elapsed = std::chrono::steady_clock::now() - round_start;
        auto target_dur = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::duration<double>(config_.interval_sec));
        if (elapsed < target_dur) {
            auto remaining = target_dur - std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
            std::unique_lock<std::mutex> lock(state_mutex_);
            state_cv_.wait_for(lock, remaining, [this]() {
                return stop_requested_.load();
            });
        }
    }

    running_.store(false);
    stats_.set_running(false);
    notify_update();
}

} // namespace winmtr
