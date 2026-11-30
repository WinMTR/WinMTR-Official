#include "stats.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace winmtr {

HopAggregator::HopAggregator(int ttl, int history_limit)
    : ttl_(ttl), history_limit_(std::max(1, history_limit)) {}

HopAggregator::ResponderInternal& HopAggregator::get_or_create_responder(const IpAddress& ip) {
    for (auto& r : responders_) {
        if (r.pub.address == ip) {
            return r;
        }
    }
    ResponderInternal entry;
    entry.pub.address = ip;
    responders_.push_back(std::move(entry));
    return responders_.back();
}

void HopAggregator::record_probe(const ProbeResult& result) {
    ++total_sent_;

    if (!result.received || !result.responder.is_valid()) {
        if (!result.status_message.empty()) {
            last_error_ = result.status_message;
        }
        // Attribute loss to the primary responder if one exists, so per-responder
        // loss reflects timeouts on that hop.
        if (!responders_.empty()) {
            ++responders_[0].pub.sent;
        }
        rtt_history_.push_back(-1.0);
        if (static_cast<int>(rtt_history_.size()) > history_limit_) {
            rtt_history_.pop_front();
        }
        return;
    }

    ++total_received_;
    if (result.reached_destination) {
        reached_destination_ = true;
    }

    // Detect route change / ECMP alternation
    if (last_responder_.is_valid() && last_responder_ != result.responder) {
        has_route_change_ = true;
    }
    last_responder_ = result.responder;

    auto& resp = get_or_create_responder(result.responder);
    ++resp.pub.sent;
    ++resp.pub.received;

    const double rtt = std::max(0.0, result.rtt_ms);
    resp.pub.last_rtt_ms = rtt;

    // Fix classic WinMTR v0.92 bug: initialize best/worst on first *received* packet,
    // not on xmit == 1 (which left best stuck at 0 if packet #1 timed out).
    if (resp.pub.received == 1) {
        resp.pub.best_rtt_ms = rtt;
        resp.pub.worst_rtt_ms = rtt;
    } else {
        if (rtt < resp.pub.best_rtt_ms) resp.pub.best_rtt_ms = rtt;
        if (rtt > resp.pub.worst_rtt_ms) resp.pub.worst_rtt_ms = rtt;
    }

    // Welford's online algorithm for numerically stable mean and standard deviation
    const double n = static_cast<double>(resp.pub.received);
    const double delta = rtt - resp.mean;
    resp.mean += delta / n;
    const double delta2 = rtt - resp.mean;
    resp.m2 += delta * delta2;
    resp.pub.avg_rtt_ms = resp.mean;
    resp.pub.stddev_rtt_ms = (resp.pub.received > 1) ? std::sqrt(resp.m2 / (n - 1.0)) : 0.0;

    // Jitter: instantaneous delta and RFC 3550 smoothed jitter (gain 1/16)
    if (resp.has_prev_rtt) {
        const double diff = std::fabs(rtt - resp.prev_rtt);
        resp.pub.last_jitter_ms = diff;
        if (resp.pub.received == 2) {
            resp.pub.jitter_ms = diff;
        } else {
            resp.pub.jitter_ms += (diff - resp.pub.jitter_ms) / 16.0;
        }
    }
    resp.prev_rtt = rtt;
    resp.has_prev_rtt = true;

    rtt_history_.push_back(rtt);
    if (static_cast<int>(rtt_history_.size()) > history_limit_) {
        rtt_history_.pop_front();
    }
}

void HopAggregator::set_hostname(const IpAddress& ip, const std::string& hostname) {
    for (auto& r : responders_) {
        if (r.pub.address == ip) {
            r.pub.hostname = hostname;
            return;
        }
    }
}

void HopAggregator::set_asn(const IpAddress& ip, const std::string& asn, const std::string& org) {
    for (auto& r : responders_) {
        if (r.pub.address == ip) {
            r.pub.asn = asn;
            r.pub.asn_org = org;
            return;
        }
    }
}

void HopAggregator::reset() {
    total_sent_ = 0;
    total_received_ = 0;
    reached_destination_ = false;
    has_route_change_ = false;
    last_responder_ = IpAddress{};
    last_error_.clear();
    responders_.clear();
    rtt_history_.clear();
}

HopSnapshot HopAggregator::snapshot() const {
    HopSnapshot snap;
    snap.ttl = ttl_;
    snap.total_sent = total_sent_;
    snap.total_received = total_received_;
    snap.has_route_change = has_route_change_;
    snap.last_error = last_error_;
    snap.responders.reserve(responders_.size());
    for (const auto& r : responders_) {
        snap.responders.push_back(r.pub);
    }
    snap.rtt_history.assign(rtt_history_.begin(), rtt_history_.end());
    return snap;
}

// ============================================================================
// TraceStatistics
// ============================================================================

TraceStatistics::TraceStatistics(int max_hops, int history_limit) {
    hops_.reserve(static_cast<size_t>(max_hops));
    for (int i = 0; i < max_hops; ++i) {
        hops_.emplace_back(i + 1, history_limit);
    }
}

int64_t TraceStatistics::now_epoch_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void TraceStatistics::configure(const TraceConfig& cfg, const IpAddress& resolved_target) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = cfg;
    config_.clamp();
    resolved_target_ = resolved_target;
    destination_ttl_ = 0;
    started_epoch_ms_ = now_epoch_ms();
    updated_epoch_ms_ = started_epoch_ms_;

    hops_.clear();
    hops_.reserve(static_cast<size_t>(config_.max_hops));
    for (int i = 0; i < config_.max_hops; ++i) {
        hops_.emplace_back(i + 1, config_.history_samples);
    }
}

void TraceStatistics::record_probe(const ProbeResult& result) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (result.ttl < 1 || result.ttl > static_cast<int>(hops_.size())) {
        return;
    }
    auto& hop = hops_[static_cast<size_t>(result.ttl - 1)];
    hop.record_probe(result);

    if (result.received &&
        (result.reached_destination ||
         (resolved_target_.is_valid() && result.responder == resolved_target_))) {
        if (destination_ttl_ == 0 || result.ttl < destination_ttl_) {
            destination_ttl_ = result.ttl;
        }
    }
    updated_epoch_ms_ = now_epoch_ms();
}

void TraceStatistics::set_hostname(int ttl, const IpAddress& ip, const std::string& hostname) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ttl < 1 || ttl > static_cast<int>(hops_.size())) return;
    hops_[static_cast<size_t>(ttl - 1)].set_hostname(ip, hostname);
}

void TraceStatistics::set_asn(int ttl, const IpAddress& ip, const std::string& asn, const std::string& org) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (ttl < 1 || ttl > static_cast<int>(hops_.size())) return;
    hops_[static_cast<size_t>(ttl - 1)].set_asn(ip, asn, org);
}

void TraceStatistics::reset_stats() {
    std::lock_guard<std::mutex> lock(mutex_);
    destination_ttl_ = 0;
    started_epoch_ms_ = now_epoch_ms();
    updated_epoch_ms_ = started_epoch_ms_;
    for (auto& hop : hops_) {
        hop.reset();
    }
}

void TraceStatistics::set_running(bool running) {
    std::lock_guard<std::mutex> lock(mutex_);
    running_ = running;
    updated_epoch_ms_ = now_epoch_ms();
}

void TraceStatistics::set_paused(bool paused) {
    std::lock_guard<std::mutex> lock(mutex_);
    paused_ = paused;
    updated_epoch_ms_ = now_epoch_ms();
}

int TraceStatistics::active_hop_count() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (destination_ttl_ > 0) {
        return destination_ttl_;
    }
    int last_responsive = 0;
    for (int i = static_cast<int>(hops_.size()) - 1; i >= 0; --i) {
        if (hops_[static_cast<size_t>(i)].has_any_responder()) {
            last_responsive = i + 1;
            break;
        }
    }
    if (last_responsive > 0) {
        // Show one trailing probe beyond last responder so user sees trace progress
        return std::min(static_cast<int>(hops_.size()), last_responsive + 1);
    }
    return static_cast<int>(hops_.size());
}

TraceSnapshot TraceStatistics::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    TraceSnapshot snap;
    snap.target = config_.target;
    snap.resolved_target = resolved_target_;
    snap.active_family = resolved_target_.is_valid() ? resolved_target_.family : config_.family;
    snap.protocol = config_.protocol;
    snap.ping_size = config_.ping_size;
    snap.running = running_;
    snap.paused = paused_;
    snap.started_epoch_ms = started_epoch_ms_;
    snap.updated_epoch_ms = updated_epoch_ms_;

    int count = 0;
    if (destination_ttl_ > 0) {
        count = destination_ttl_;
    } else {
        int last_responsive = 0;
        int last_probed = 0;
        for (int i = static_cast<int>(hops_.size()) - 1; i >= 0; --i) {
            if (last_responsive == 0 && hops_[static_cast<size_t>(i)].has_any_responder()) {
                last_responsive = i + 1;
            }
            if (last_probed == 0 && hops_[static_cast<size_t>(i)].total_sent() > 0) {
                last_probed = i + 1;
            }
            if (last_responsive > 0 && last_probed > 0) {
                break;
            }
        }
        if (last_responsive > 0) {
            count = std::min(static_cast<int>(hops_.size()), last_responsive + 1);
        } else {
            count = last_probed;
        }
    }

    snap.hops.reserve(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) {
        snap.hops.push_back(hops_[static_cast<size_t>(i)].snapshot());
    }
    return snap;
}

} // namespace winmtr
