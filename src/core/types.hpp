#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace winmtr {

enum class AddressFamily : uint8_t {
    Auto = 0,
    IPv4 = 4,
    IPv6 = 6,
};

enum class ProbeProtocol : uint8_t {
    ICMP = 0,
    TCP  = 1,
    UDP  = 2,
};

enum class ExportFormat : uint8_t {
    Text = 0,
    Json,
    Csv,
    Markdown,
    Html,
    Ndjson,
    Prometheus,
};

enum class ThemeMode : uint8_t {
    System = 0,
    Light  = 1,
    Dark   = 2,
};

struct IpAddress {
    AddressFamily family = AddressFamily::Auto;
    uint8_t bytes[16] = {};

    bool is_valid() const noexcept {
        return family == AddressFamily::IPv4 || family == AddressFamily::IPv6;
    }

    bool is_v4() const noexcept { return family == AddressFamily::IPv4; }
    bool is_v6() const noexcept { return family == AddressFamily::IPv6; }

    bool operator==(const IpAddress& other) const noexcept;
    bool operator!=(const IpAddress& other) const noexcept { return !(*this == other); }
    bool operator<(const IpAddress& other) const noexcept;

    std::string to_string() const;
    static std::optional<IpAddress> parse(const std::string& text);
    static IpAddress from_v4_bytes(uint8_t a, uint8_t b, uint8_t c, uint8_t d) noexcept;
};

struct ProbeResult {
    int ttl = 0;
    bool received = false;
    bool reached_destination = false;
    IpAddress responder;
    double rtt_ms = 0.0;
    std::string status_message;
};

struct ResponderStats {
    IpAddress address;
    std::string hostname;
    std::string asn;          // e.g. "AS15169"
    std::string asn_org;      // e.g. "GOOGLE"

    uint64_t sent = 0;
    uint64_t received = 0;

    double last_rtt_ms = 0.0;
    double best_rtt_ms = 0.0;
    double worst_rtt_ms = 0.0;
    double avg_rtt_ms = 0.0;
    double stddev_rtt_ms = 0.0;
    double jitter_ms = 0.0;         // RFC 3550 smoothed jitter
    double last_jitter_ms = 0.0;    // |rtt_n - rtt_{n-1}|

    double loss_percent() const noexcept {
        if (sent == 0) return 0.0;
        return 100.0 * static_cast<double>(sent - received) / static_cast<double>(sent);
    }
};

struct HopSnapshot {
    int ttl = 0;
    uint64_t total_sent = 0;
    uint64_t total_received = 0;
    bool has_route_change = false;
    std::string last_error;

    // Primary responder is responders[0]; additional entries represent ECMP/multi-path responders.
    std::vector<ResponderStats> responders;

    // Rolling recent RTT samples (negative value = packet lost/timeout) for sparklines.
    std::vector<double> rtt_history;

    double loss_percent() const noexcept {
        if (total_sent == 0) return 0.0;
        return 100.0 * static_cast<double>(total_sent - total_received) / static_cast<double>(total_sent);
    }

    bool has_responder() const noexcept { return !responders.empty(); }
};

struct TraceConfig {
    std::string target;
    AddressFamily family = AddressFamily::Auto;
    ProbeProtocol protocol = ProbeProtocol::ICMP;
    double interval_sec = 1.0;
    int ping_size = 64;
    int max_hops = 30;
    int timeout_ms = 3000;
    uint16_t dest_port = 80;       // Used for TCP/UDP probing
    bool resolve_dns = true;
    bool lookup_asn = true;
    int max_cycles = 0;            // 0 = continuous
    int history_samples = 60;      // Rolling sparkline window

    void clamp() noexcept;
};

struct TraceSnapshot {
    std::string target;
    IpAddress resolved_target;
    AddressFamily active_family = AddressFamily::Auto;
    ProbeProtocol protocol = ProbeProtocol::ICMP;
    int ping_size = 64;
    bool running = false;
    bool paused = false;
    int64_t started_epoch_ms = 0;
    int64_t updated_epoch_ms = 0;
    std::vector<HopSnapshot> hops;
};

} // namespace winmtr
