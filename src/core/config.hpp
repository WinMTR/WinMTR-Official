#pragma once

#include "types.hpp"

#include <string>
#include <vector>

namespace winmtr {

struct AppConfig {
    double interval_sec = 1.0;
    int ping_size = 64;
    int max_hops = 30;
    int timeout_ms = 3000;
    uint16_t dest_port = 80;
    bool resolve_dns = true;
    bool lookup_asn = true;
    AddressFamily family = AddressFamily::Auto;
    ProbeProtocol protocol = ProbeProtocol::ICMP;
    ThemeMode theme = ThemeMode::System;
    int max_lru = 64;
    int metrics_port = 0;
    std::vector<std::string> history;

    void add_history(const std::string& host);
    void clear_history();
};

class ConfigStore {
public:
    static std::string default_config_path();
    static bool load(const std::string& path, AppConfig& out);
    static bool save(const std::string& path, const AppConfig& cfg);
    static std::string serialize_json(const AppConfig& cfg);
    static bool deserialize_json(const std::string& json, AppConfig& out);
};

} // namespace winmtr
