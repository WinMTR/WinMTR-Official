#include "dns_asn.hpp"
#include "ip_address.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windns.h>
#else
#include <netdb.h>
#include <sys/socket.h>
#include <sys/types.h>
#endif

namespace winmtr {

namespace {

std::string trim_copy(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

bool is_private_or_special(const IpAddress& ip) {
    if (ip.is_v4()) {
        uint8_t a = ip.bytes[0], b = ip.bytes[1];
        if (a == 10 || a == 127 || a == 0) return true;
        if (a == 172 && b >= 16 && b <= 31) return true;
        if (a == 192 && b == 168) return true;
        if (a == 169 && b == 254) return true;
        if (a == 100 && b >= 64 && b <= 127) return true; // CGNAT
        return false;
    }
    if (ip.is_v6()) {
        // Loopback ::1, Link-local fe80::/10, ULA fc00::/7
        if (ip.bytes[0] == 0xfe && (ip.bytes[1] & 0xc0) == 0x80) return true;
        if ((ip.bytes[0] & 0xfe) == 0xfc) return true;
        bool all_zero = true;
        for (int i = 0; i < 15; ++i) {
            if (ip.bytes[i] != 0) { all_zero = false; break; }
        }
        if (all_zero && (ip.bytes[15] == 0 || ip.bytes[15] == 1)) return true;
    }
    return false;
}

} // namespace

std::optional<IpAddress> resolve_target_host(const std::string& host, AddressFamily preferred, std::string* error_out) {
    std::string cleaned = trim_copy(host);
    if (cleaned.empty()) {
        if (error_out) *error_out = "Empty hostname";
        return std::nullopt;
    }

    // Fast path: IP literal
    if (auto literal = IpAddress::parse(cleaned)) {
        if (preferred != AddressFamily::Auto && literal->family != preferred) {
            if (error_out) {
                *error_out = (preferred == AddressFamily::IPv6)
                    ? "IPv4 literal provided while IPv6-only mode is selected"
                    : "IPv6 literal provided while IPv4-only mode is selected";
            }
            return std::nullopt;
        }
        return literal;
    }

    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    if (preferred == AddressFamily::IPv4) hints.ai_family = AF_INET;
    else if (preferred == AddressFamily::IPv6) hints.ai_family = AF_INET6;
    else hints.ai_family = AF_UNSPEC;

    addrinfo* res = nullptr;
    int rc = getaddrinfo(cleaned.c_str(), nullptr, &hints, &res);
    if (rc != 0 || !res) {
        if (error_out) {
            *error_out = "Unable to resolve hostname: " + cleaned;
        }
        return std::nullopt;
    }

    std::optional<IpAddress> first_v4;
    std::optional<IpAddress> first_v6;
    for (addrinfo* p = res; p != nullptr; p = p->ai_next) {
        if (p->ai_family == AF_INET && !first_v4) {
            first_v4 = ip_from_sockaddr(p->ai_addr);
        } else if (p->ai_family == AF_INET6 && !first_v6) {
            first_v6 = ip_from_sockaddr(p->ai_addr);
        }
    }
    freeaddrinfo(res);

    if (preferred == AddressFamily::IPv6) {
        if (first_v6) return first_v6;
        if (error_out) *error_out = "No AAAA (IPv6) record found for: " + cleaned;
        return std::nullopt;
    }
    if (preferred == AddressFamily::IPv4) {
        if (first_v4) return first_v4;
        if (error_out) *error_out = "No A (IPv4) record found for: " + cleaned;
        return std::nullopt;
    }

    // Auto: prefer OS order (v4 if available, else v6 — or v6 if only v6 exists)
    if (first_v4) return first_v4;
    if (first_v6) return first_v6;

    if (error_out) *error_out = "No IP address found for: " + cleaned;
    return std::nullopt;
}

std::string reverse_dns_lookup(const IpAddress& ip) {
    if (!ip.is_valid()) return {};
    sockaddr_storage ss{};
    int ss_len = 0;
    if (!ip_to_sockaddr(ip, 0, ss, ss_len)) return {};

    char host[NI_MAXHOST] = {};
    int rc = getnameinfo(
        reinterpret_cast<const sockaddr*>(&ss),
        static_cast<socklen_t>(ss_len),
        host,
        sizeof(host),
        nullptr,
        0,
        NI_NAMEREQD);
    if (rc == 0) {
        return std::string(host);
    }
    return {};
}

std::string build_cymru_asn_query(const IpAddress& ip) {
    if (!ip.is_valid() || is_private_or_special(ip)) return {};

    if (ip.is_v4()) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u.origin.asn.cymru.com",
                      ip.bytes[3], ip.bytes[2], ip.bytes[1], ip.bytes[0]);
        return std::string(buf);
    }

    if (ip.is_v6()) {
        static constexpr char hex[] = "0123456789abcdef";
        std::string q;
        q.reserve(96);
        for (int i = 15; i >= 0; --i) {
            uint8_t b = ip.bytes[i];
            q.push_back(hex[b & 0x0f]);
            q.push_back('.');
            q.push_back(hex[(b >> 4) & 0x0f]);
            q.push_back('.');
        }
        q += "origin6.asn.cymru.com";
        return q;
    }
    return {};
}

std::optional<AsnInfo> parse_cymru_txt_record(const std::string& txt) {
    // Format: "15169 | 8.8.8.0/24 | US | arin | 1992-12-01"
    std::vector<std::string> parts;
    std::stringstream ss(txt);
    std::string item;
    while (std::getline(ss, item, '|')) {
        parts.push_back(trim_copy(item));
    }
    if (parts.empty() || parts[0].empty()) return std::nullopt;

    // First field can contain space-separated ASNs; take the first numeric ASN
    std::stringstream asn_ss(parts[0]);
    std::string first_asn;
    asn_ss >> first_asn;
    if (first_asn.empty()) return std::nullopt;
    for (char c : first_asn) {
        if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
    }

    AsnInfo info;
    info.asn = "AS" + first_asn;
    if (parts.size() >= 4) {
        info.org = parts[2] + " / " + parts[3];
    } else if (parts.size() >= 3) {
        info.org = parts[2];
    }
    return info;
}

std::optional<AsnInfo> lookup_asn_live(const IpAddress& ip) {
    std::string query = build_cymru_asn_query(ip);
    if (query.empty()) return std::nullopt;

#ifdef _WIN32
    PDNS_RECORDA record = nullptr;
    DNS_STATUS status = DnsQuery_A(
        query.c_str(),
        DNS_TYPE_TEXT,
        DNS_QUERY_STANDARD,
        nullptr,
        reinterpret_cast<PDNS_RECORD*>(&record),
        nullptr);
    if (status == 0 && record != nullptr) {
        std::optional<AsnInfo> result;
        for (PDNS_RECORDA cur = record; cur != nullptr; cur = cur->pNext) {
            if (cur->wType == DNS_TYPE_TEXT && cur->Data.TXT.dwStringCount > 0 && cur->Data.TXT.pStringArray[0]) {
                result = parse_cymru_txt_record(cur->Data.TXT.pStringArray[0]);
                if (result) break;
            }
        }
        DnsRecordListFree(record, DnsFreeRecordList);
        return result;
    }
#endif
    return std::nullopt;
}

std::string DnsAsnCache::resolve_ptr(const IpAddress& ip) {
    if (!ip.is_valid()) return {};
    std::string key = ip.to_string();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = ptr_cache_.find(key);
        if (it != ptr_cache_.end()) return it->second;
    }
    std::string host = reverse_dns_lookup(ip);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ptr_cache_[key] = host;
    }
    return host;
}

std::optional<AsnInfo> DnsAsnCache::resolve_asn(const IpAddress& ip) {
    if (!ip.is_valid()) return std::nullopt;
    std::string key = ip.to_string();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = asn_cache_.find(key);
        if (it != asn_cache_.end()) return it->second;
    }
    auto info = lookup_asn_live(ip);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        asn_cache_[key] = info;
    }
    return info;
}

void DnsAsnCache::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    ptr_cache_.clear();
    asn_cache_.clear();
}

} // namespace winmtr
