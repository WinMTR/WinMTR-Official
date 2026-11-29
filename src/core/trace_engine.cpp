#include "trace_engine.hpp"

#include <algorithm>
#include <chrono>

namespace winmtr {

TraceEngine::TraceEngine(std::unique_ptr<IProber> prober)
    : core_(std::make_shared<SharedCore>()) {
    core_->prober = prober ? std::shared_ptr<IProber>(std::move(prober))
                           : std::shared_ptr<IProber>(create_platform_prober());
}

TraceEngine::~TraceEngine() {
    stop();
}

void TraceEngine::set_update_callback(UpdateCallback cb) {
    std::lock_guard<std::mutex> lock(core_->cb_mutex);
    core_->update_cb = std::move(cb);
}

bool TraceEngine::is_running() const noexcept {
    std::lock_guard<std::mutex> lock(run_mutex_);
    return current_run_ && current_run_->running.load() && !current_run_->stop_requested.load();
}

bool TraceEngine::is_paused() const noexcept {
    std::lock_guard<std::mutex> lock(run_mutex_);
    return current_run_ && current_run_->paused.load() && !current_run_->stop_requested.load();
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

    auto run = std::make_shared<RunState>();
    run->config = cfg;
    run->config.clamp();
    run->resolved_target = resolved_target;
    run->running.store(true);
    run->paused.store(false);
    run->stop_requested.store(false);

    core_->stats.configure(run->config, run->resolved_target);
    core_->stats.set_running(true);
    core_->stats.set_paused(false);

    {
        std::lock_guard<std::mutex> lock(run_mutex_);
        current_run_ = run;
    }

    dns_thread_ = std::thread(&TraceEngine::dns_worker_loop, core_, run);
    coordinator_thread_ = std::thread(&TraceEngine::coordinator_loop, core_, run);
    return true;
}

void TraceEngine::stop() {
    std::shared_ptr<RunState> run;
    {
        std::lock_guard<std::mutex> lock(run_mutex_);
        run = std::move(current_run_);
    }

    if (run) {
        run->stop_requested.store(true);
        run->running.store(false);
        run->paused.store(false);
        run->state_cv.notify_all();
        run->dns_cv.notify_all();
    }

    // Detach worker threads so stop() returns immediately without blocking on
    // in-flight network probes or reverse-DNS/ASN lookups. Workers hold
    // shared_ptr<SharedCore> and shared_ptr<RunState> and exit cleanly once
    // their current blocking call returns.
    if (coordinator_thread_.joinable()) {
        coordinator_thread_.detach();
    }
    if (dns_thread_.joinable()) {
        dns_thread_.detach();
    }

    core_->stats.set_running(false);
    core_->stats.set_paused(false);
}

void TraceEngine::pause() {
    std::shared_ptr<RunState> run;
    {
        std::lock_guard<std::mutex> lock(run_mutex_);
        run = current_run_;
    }
    if (!run || !run->running.load() || run->stop_requested.load()) return;
    run->paused.store(true);
    core_->stats.set_paused(true);
    notify_update(core_, run);
}

void TraceEngine::resume() {
    std::shared_ptr<RunState> run;
    {
        std::lock_guard<std::mutex> lock(run_mutex_);
        run = current_run_;
    }
    if (!run || !run->running.load() || run->stop_requested.load()) return;
    run->paused.store(false);
    core_->stats.set_paused(false);
    run->state_cv.notify_all();
    notify_update(core_, run);
}

void TraceEngine::reset_stats() {
    core_->stats.reset_stats();
    std::shared_ptr<RunState> run;
    {
        std::lock_guard<std::mutex> lock(run_mutex_);
        run = current_run_;
    }
    if (run) {
        std::lock_guard<std::mutex> lock(run->dns_mutex);
        run->dns_enqueued.clear();
    }
    notify_update(core_, run);
}

TraceSnapshot TraceEngine::snapshot() const {
    return core_->stats.snapshot();
}

void TraceEngine::wait() {
    if (coordinator_thread_.joinable()) {
        coordinator_thread_.join();
    }
    std::shared_ptr<RunState> run;
    {
        std::lock_guard<std::mutex> lock(run_mutex_);
        run = std::move(current_run_);
    }
    if (run) {
        run->stop_requested.store(true);
        run->running.store(false);
        run->dns_cv.notify_all();
    }
    if (dns_thread_.joinable()) {
        dns_thread_.join();
    }
    core_->stats.set_running(false);
}

void TraceEngine::notify_update(const std::shared_ptr<SharedCore>& core,
                                const std::shared_ptr<RunState>& run) {
    if (run && run->stop_requested.load()) return;
    UpdateCallback cb;
    {
        std::lock_guard<std::mutex> lock(core->cb_mutex);
        cb = core->update_cb;
    }
    if (cb) {
        cb(core->stats.snapshot());
    }
}

void TraceEngine::enqueue_enrichment(const std::shared_ptr<RunState>& run, int ttl, const IpAddress& ip) {
    if (!ip.is_valid() || (!run->config.resolve_dns && !run->config.lookup_asn)) return;
    std::string key = std::to_string(ttl) + "|" + ip.to_string();
    {
        std::lock_guard<std::mutex> lock(run->dns_mutex);
        if (run->dns_enqueued.find(key) != run->dns_enqueued.end()) return;
        run->dns_enqueued.insert(key);
        run->dns_queue.emplace_back(ttl, ip);
    }
    run->dns_cv.notify_one();
}

void TraceEngine::dns_worker_loop(std::shared_ptr<SharedCore> core, std::shared_ptr<RunState> run) {
    while (true) {
        std::pair<int, IpAddress> item;
        {
            std::unique_lock<std::mutex> lock(run->dns_mutex);
            run->dns_cv.wait(lock, [&run]() {
                return run->stop_requested.load() || !run->dns_queue.empty();
            });
            if (run->stop_requested.load()) {
                break;
            }
            item = run->dns_queue.back();
            run->dns_queue.pop_back();
        }

        if (run->config.resolve_dns) {
            std::string host = core->dns_cache.resolve_ptr(item.second);
            if (run->stop_requested.load()) break;
            if (!host.empty()) {
                core->stats.set_hostname(item.first, item.second, host);
            }
        }
        if (run->config.lookup_asn) {
            auto asn = core->dns_cache.resolve_asn(item.second);
            if (run->stop_requested.load()) break;
            if (asn) {
                core->stats.set_asn(item.first, item.second, asn->asn, asn->org);
            }
        }
        notify_update(core, run);
    }
}

void TraceEngine::coordinator_loop(std::shared_ptr<SharedCore> core, std::shared_ptr<RunState> run) {
    int cycle = 0;

    while (!run->stop_requested.load()) {
        // Wait while paused
        {
            std::unique_lock<std::mutex> lock(run->state_mutex);
            run->state_cv.wait(lock, [&run]() {
                return run->stop_requested.load() || !run->paused.load();
            });
        }
        if (run->stop_requested.load()) break;

        if (run->config.max_cycles > 0 && cycle >= run->config.max_cycles) {
            break;
        }

        auto round_start = std::chrono::steady_clock::now();
        int max_ttl = core->stats.active_hop_count();
        if (cycle == 0) {
            max_ttl = run->config.max_hops;
        }
        max_ttl = std::clamp(max_ttl, 1, run->config.max_hops);

        // Launch probes for TTL 1..max_ttl concurrently without blocking on stop()
        struct CycleState {
            std::vector<ProbeResult> results;
            int remaining = 0;
        };
        auto cycle_state = std::make_shared<CycleState>();
        cycle_state->results.resize(static_cast<size_t>(max_ttl));
        cycle_state->remaining = max_ttl;

        for (int ttl = 1; ttl <= max_ttl; ++ttl) {
            std::thread([core, run, cycle_state, ttl]() {
                ProbeResult r = core->prober->probe(run->resolved_target, ttl, run->config);
                {
                    std::lock_guard<std::mutex> lock(run->state_mutex);
                    cycle_state->results[static_cast<size_t>(ttl - 1)] = std::move(r);
                    --cycle_state->remaining;
                }
                run->state_cv.notify_all();
            }).detach();
        }

        {
            std::unique_lock<std::mutex> lock(run->state_mutex);
            run->state_cv.wait(lock, [&run, &cycle_state]() {
                return run->stop_requested.load() || cycle_state->remaining == 0;
            });
        }
        if (run->stop_requested.load()) break;

        for (const auto& r : cycle_state->results) {
            if (run->stop_requested.load()) break;
            core->stats.record_probe(r);
            if (r.received && r.responder.is_valid()) {
                enqueue_enrichment(run, r.ttl, r.responder);
            }
        }
        if (run->stop_requested.load()) break;

        ++cycle;
        notify_update(core, run);

        if (run->config.max_cycles > 0 && cycle >= run->config.max_cycles) {
            break;
        }

        // Sleep for the remainder of the configured interval, waking immediately on stop
        auto elapsed = std::chrono::steady_clock::now() - round_start;
        auto target_dur = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::duration<double>(run->config.interval_sec));
        if (elapsed < target_dur) {
            auto remaining = target_dur - std::chrono::duration_cast<std::chrono::milliseconds>(elapsed);
            std::unique_lock<std::mutex> lock(run->state_mutex);
            run->state_cv.wait_for(lock, remaining, [&run]() {
                return run->stop_requested.load();
            });
        }
    }

    run->running.store(false);
    if (!run->stop_requested.load()) {
        core->stats.set_running(false);
        notify_update(core, run);
    }
}

} // namespace winmtr
