#pragma once

#include "types.hpp"

#include <deque>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace winmtr {

class HopAggregator {
public:
    explicit HopAggregator(int ttl = 0, int history_limit = 60);

    void record_probe(const ProbeResult& result);
    void set_hostname(const IpAddress& ip, const std::string& hostname);
    void set_asn(const IpAddress& ip, const std::string& asn, const std::string& org);
    void reset();

    HopSnapshot snapshot() const;
    bool has_reached_destination() const noexcept { return reached_destination_; }
    bool has_any_responder() const noexcept { return !responders_.empty(); }
    uint64_t total_sent() const noexcept { return total_sent_; }

private:
    struct ResponderInternal {
        ResponderStats pub;
        double mean = 0.0;
        double m2 = 0.0; // Welford sum of squared diffs
        bool has_prev_rtt = false;
        double prev_rtt = 0.0;
    };

    int ttl_ = 0;
    int history_limit_ = 60;
    uint64_t total_sent_ = 0;
    uint64_t total_received_ = 0;
    bool reached_destination_ = false;
    bool has_route_change_ = false;
    IpAddress last_responder_{};
    std::string last_error_;

    std::vector<ResponderInternal> responders_;
    std::deque<double> rtt_history_;

    ResponderInternal& get_or_create_responder(const IpAddress& ip);
};

class TraceStatistics {
public:
    explicit TraceStatistics(int max_hops = 30, int history_limit = 60);

    void configure(const TraceConfig& cfg, const IpAddress& resolved_target);
    void record_probe(const ProbeResult& result);
    void set_hostname(int ttl, const IpAddress& ip, const std::string& hostname);
    void set_asn(int ttl, const IpAddress& ip, const std::string& asn, const std::string& org);
    void reset_stats();

    void set_running(bool running);
    void set_paused(bool paused);

    // Returns the active hop count (converged to destination TTL if reached,
    // or trimmed past trailing unanswered hops when destination is known).
    int active_hop_count() const;

    TraceSnapshot snapshot() const;

private:
    mutable std::mutex mutex_;
    TraceConfig config_;
    IpAddress resolved_target_;
    bool running_ = false;
    bool paused_ = false;
    int64_t started_epoch_ms_ = 0;
    int64_t updated_epoch_ms_ = 0;
    int destination_ttl_ = 0; // 0 = not yet reached

    std::vector<HopAggregator> hops_;

    static int64_t now_epoch_ms();
};

} // namespace winmtr
