#include "ip_address.hpp"

#include <algorithm>
#include <cstring>

namespace winmtr {

bool IpAddress::operator==(const IpAddress& other) const noexcept {
    if (family != other.family) return false;
    if (family == AddressFamily::IPv4) {
        return std::memcmp(bytes, other.bytes, 4) == 0;
    }
    if (family == AddressFamily::IPv6) {
        return std::memcmp(bytes, other.bytes, 16) == 0;
    }
    return true;
}

bool IpAddress::operator<(const IpAddress& other) const noexcept {
    if (family != other.family) return family < other.family;
    size_t len = (family == AddressFamily::IPv4) ? 4 : (family == AddressFamily::IPv6 ? 16 : 0);
    return std::memcmp(bytes, other.bytes, len) < 0;
}

IpAddress IpAddress::from_v4_bytes(uint8_t a, uint8_t b, uint8_t c, uint8_t d) noexcept {
    IpAddress ip;
    ip.family = AddressFamily::IPv4;
    ip.bytes[0] = a;
    ip.bytes[1] = b;
    ip.bytes[2] = c;
    ip.bytes[3] = d;
    return ip;
}

std::string IpAddress::to_string() const {
    char buf[INET6_ADDRSTRLEN] = {};
    if (family == AddressFamily::IPv4) {
        in_addr addr{};
        std::memcpy(&addr, bytes, 4);
        if (inet_ntop(AF_INET, &addr, buf, sizeof(buf)) != nullptr) {
            return std::string(buf);
        }
    } else if (family == AddressFamily::IPv6) {
        in6_addr addr6{};
        std::memcpy(&addr6, bytes, 16);
        if (inet_ntop(AF_INET6, &addr6, buf, sizeof(buf)) != nullptr) {
            return std::string(buf);
        }
    }
    return {};
}

std::optional<IpAddress> IpAddress::parse(const std::string& text) {
    if (text.empty()) return std::nullopt;

    // Strip optional brackets around IPv6 literal, e.g. [2001:db8::1]
    std::string cleaned = text;
    if (cleaned.size() >= 2 && cleaned.front() == '[' && cleaned.back() == ']') {
        cleaned = cleaned.substr(1, cleaned.size() - 2);
    }

    // Strip optional IPv6 zone ID (e.g. fe80::1%eth0) for pure address parsing
    std::string no_zone = cleaned;
    auto pct = no_zone.find('%');
    if (pct != std::string::npos) {
        no_zone = no_zone.substr(0, pct);
    }

    in_addr v4{};
    if (inet_pton(AF_INET, no_zone.c_str(), &v4) == 1) {
        IpAddress ip;
        ip.family = AddressFamily::IPv4;
        std::memcpy(ip.bytes, &v4, 4);
        return ip;
    }

    in6_addr v6{};
    if (inet_pton(AF_INET6, no_zone.c_str(), &v6) == 1) {
        IpAddress ip;
        ip.family = AddressFamily::IPv6;
        std::memcpy(ip.bytes, &v6, 16);
        return ip;
    }

    return std::nullopt;
}

void TraceConfig::clamp() noexcept {
    if (interval_sec < 0.1) interval_sec = 0.1;
    if (interval_sec > 60.0) interval_sec = 60.0;
    if (ping_size < 16) ping_size = 16;
    if (ping_size > 65500) ping_size = 65500;
    if (max_hops < 1) max_hops = 1;
    if (max_hops > 64) max_hops = 64;
    if (timeout_ms < 200) timeout_ms = 200;
    if (timeout_ms > 15000) timeout_ms = 15000;
    if (history_samples < 10) history_samples = 10;
    if (history_samples > 300) history_samples = 300;
    if (max_cycles < 0) max_cycles = 0;
}

IpAddress ip_from_sockaddr(const sockaddr* sa) {
    IpAddress ip;
    if (!sa) return ip;
    if (sa->sa_family == AF_INET) {
        const auto* sin = reinterpret_cast<const sockaddr_in*>(sa);
        ip.family = AddressFamily::IPv4;
        std::memcpy(ip.bytes, &sin->sin_addr, 4);
    } else if (sa->sa_family == AF_INET6) {
        const auto* sin6 = reinterpret_cast<const sockaddr_in6*>(sa);
        ip.family = AddressFamily::IPv6;
        std::memcpy(ip.bytes, &sin6->sin6_addr, 16);
    }
    return ip;
}

bool ip_to_sockaddr(const IpAddress& ip, uint16_t port, sockaddr_storage& out, int& out_len) {
    std::memset(&out, 0, sizeof(out));
    if (ip.family == AddressFamily::IPv4) {
        auto* sin = reinterpret_cast<sockaddr_in*>(&out);
        sin->sin_family = AF_INET;
        sin->sin_port = htons(port);
        std::memcpy(&sin->sin_addr, ip.bytes, 4);
        out_len = static_cast<int>(sizeof(sockaddr_in));
        return true;
    }
    if (ip.family == AddressFamily::IPv6) {
        auto* sin6 = reinterpret_cast<sockaddr_in6*>(&out);
        sin6->sin6_family = AF_INET6;
        sin6->sin6_port = htons(port);
        std::memcpy(&sin6->sin6_addr, ip.bytes, 16);
        out_len = static_cast<int>(sizeof(sockaddr_in6));
        return true;
    }
    out_len = 0;
    return false;
}

} // namespace winmtr
