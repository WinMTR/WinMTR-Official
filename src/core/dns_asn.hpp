#pragma once

#include "types.hpp"

#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

namespace winmtr {

struct AsnInfo {
    std::string asn;      // e.g. "AS15169"
    std::string org;      // e.g. "US | arin" or org description
};

// Resolves a hostname or IP literal to an IpAddress respecting the preferred AddressFamily.
std::optional<IpAddress> resolve_target_host(const std::string& host, AddressFamily preferred, std::string* error_out = nullptr);

// Reverse DNS lookup via getnameinfo.
std::string reverse_dns_lookup(const IpAddress& ip);

// Builds the Team Cymru DNS TXT query domain for an IPv4 or IPv6 address.
std::string build_cymru_asn_query(const IpAddress& ip);

// Parses a Team Cymru TXT record like "15169 | 8.8.8.0/24 | US | arin | 1992-12-01"
std::optional<AsnInfo> parse_cymru_txt_record(const std::string& txt);

// Performs a DNS TXT lookup against Team Cymru (Windows DnsQuery_A).
std::optional<AsnInfo> lookup_asn_live(const IpAddress& ip);

class DnsAsnCache {
public:
    std::string resolve_ptr(const IpAddress& ip);
    std::optional<AsnInfo> resolve_asn(const IpAddress& ip);
    void clear();

private:
    std::mutex mutex_;
    std::unordered_map<std::string, std::string> ptr_cache_;
    std::unordered_map<std::string, std::optional<AsnInfo>> asn_cache_;
};

} // namespace winmtr
