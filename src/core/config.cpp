#include "config.hpp"
#include "exporter.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace winmtr {

namespace {

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

bool extract_json_number(const std::string& json, const std::string& key, double& out) {
    std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (pos >= json.size()) return false;
    char* end = nullptr;
    double val = std::strtod(json.c_str() + pos, &end);
    if (end == json.c_str() + pos) return false;
    out = val;
    return true;
}

bool extract_json_bool(const std::string& json, const std::string& key, bool& out) {
    std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (json.compare(pos, 4, "true") == 0) {
        out = true;
        return true;
    }
    if (json.compare(pos, 5, "false") == 0) {
        out = false;
        return true;
    }
    return false;
}

bool extract_json_string_array(const std::string& json, const std::string& key, std::vector<std::string>& out) {
    std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos) return false;
    pos = json.find('[', pos + needle.size());
    if (pos == std::string::npos) return false;
    auto end = json.find(']', pos + 1);
    if (end == std::string::npos) return false;

    out.clear();
    size_t cur = pos + 1;
    while (cur < end) {
        auto q1 = json.find('"', cur);
        if (q1 == std::string::npos || q1 >= end) break;
        ++q1;
        std::string item;
        while (q1 < end && json[q1] != '"') {
            if (json[q1] == '\\' && q1 + 1 < end) {
                ++q1;
            }
            item.push_back(json[q1++]);
        }
        if (!item.empty()) {
            out.push_back(std::move(item));
        }
        cur = q1 + 1;
    }
    return true;
}

} // namespace

void AppConfig::add_history(const std::string& host) {
    std::string cleaned = trim(host);
    if (cleaned.empty() || max_lru <= 0) return;

    // Move to front if already present (LRU)
    auto it = std::find(history.begin(), history.end(), cleaned);
    if (it != history.end()) {
        history.erase(it);
    }
    history.insert(history.begin(), std::move(cleaned));
    if (static_cast<int>(history.size()) > max_lru) {
        history.resize(static_cast<size_t>(max_lru));
    }
}

void AppConfig::clear_history() {
    history.clear();
}

std::string ConfigStore::default_config_path() {
    namespace fs = std::filesystem;
#ifdef _WIN32
    wchar_t exe_path[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exe_path, MAX_PATH) > 0) {
        fs::path dir = fs::path(exe_path).parent_path();
        fs::path portable = dir / "winmtr2.json";
        // Prefer portable config if it already exists or directory is writable
        if (fs::exists(portable)) {
            return portable.string();
        }
        std::ofstream probe(portable, std::ios::app);
        if (probe.good()) {
            probe.close();
            if (fs::file_size(portable) == 0) {
                std::error_code ec;
                fs::remove(portable, ec);
            }
            return portable.string();
        }
    }
    const char* appdata = std::getenv("APPDATA");
    if (appdata && *appdata) {
        fs::path dir = fs::path(appdata) / "WinMTR2";
        std::error_code ec;
        fs::create_directories(dir, ec);
        return (dir / "winmtr2.json").string();
    }
    return "winmtr2.json";
#else
    const char* home = std::getenv("HOME");
    if (home && *home) {
        fs::path dir = fs::path(home) / ".config" / "winmtr2";
        std::error_code ec;
        fs::create_directories(dir, ec);
        return (dir / "winmtr2.json").string();
    }
    return "winmtr2.json";
#endif
}

std::string ConfigStore::serialize_json(const AppConfig& cfg) {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"interval_sec\": " << cfg.interval_sec << ",\n"
        << "  \"ping_size\": " << cfg.ping_size << ",\n"
        << "  \"max_hops\": " << cfg.max_hops << ",\n"
        << "  \"timeout_ms\": " << cfg.timeout_ms << ",\n"
        << "  \"dest_port\": " << cfg.dest_port << ",\n"
        << "  \"resolve_dns\": " << (cfg.resolve_dns ? "true" : "false") << ",\n"
        << "  \"lookup_asn\": " << (cfg.lookup_asn ? "true" : "false") << ",\n"
        << "  \"family\": " << static_cast<int>(cfg.family) << ",\n"
        << "  \"protocol\": " << static_cast<int>(cfg.protocol) << ",\n"
        << "  \"theme\": " << static_cast<int>(cfg.theme) << ",\n"
        << "  \"max_lru\": " << cfg.max_lru << ",\n"
        << "  \"metrics_port\": " << cfg.metrics_port << ",\n"
        << "  \"history\": [";
    for (size_t i = 0; i < cfg.history.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << "\"" << json_escape(cfg.history[i]) << "\"";
    }
    oss << "]\n}\n";
    return oss.str();
}

bool ConfigStore::deserialize_json(const std::string& json, AppConfig& out) {
    if (json.empty()) return false;
    double d = 0.0;
    bool b = false;

    if (extract_json_number(json, "interval_sec", d)) out.interval_sec = std::clamp(d, 0.1, 60.0);
    if (extract_json_number(json, "ping_size", d)) out.ping_size = std::clamp(static_cast<int>(d), 16, 65500);
    if (extract_json_number(json, "max_hops", d)) out.max_hops = std::clamp(static_cast<int>(d), 1, 64);
    if (extract_json_number(json, "timeout_ms", d)) out.timeout_ms = std::clamp(static_cast<int>(d), 200, 15000);
    if (extract_json_number(json, "dest_port", d)) out.dest_port = static_cast<uint16_t>(std::clamp(static_cast<int>(d), 1, 65535));
    if (extract_json_bool(json, "resolve_dns", b)) out.resolve_dns = b;
    if (extract_json_bool(json, "lookup_asn", b)) out.lookup_asn = b;
    if (extract_json_number(json, "family", d)) {
        int v = static_cast<int>(d);
        if (v == 4) out.family = AddressFamily::IPv4;
        else if (v == 6) out.family = AddressFamily::IPv6;
        else out.family = AddressFamily::Auto;
    }
    if (extract_json_number(json, "protocol", d)) {
        int v = static_cast<int>(d);
        if (v == 1) out.protocol = ProbeProtocol::TCP;
        else if (v == 2) out.protocol = ProbeProtocol::UDP;
        else out.protocol = ProbeProtocol::ICMP;
    }
    if (extract_json_number(json, "theme", d)) {
        int v = static_cast<int>(d);
        if (v == 1) out.theme = ThemeMode::Light;
        else if (v == 2) out.theme = ThemeMode::Dark;
        else out.theme = ThemeMode::System;
    }
    if (extract_json_number(json, "max_lru", d)) out.max_lru = std::clamp(static_cast<int>(d), 0, 1000);
    if (extract_json_number(json, "metrics_port", d)) out.metrics_port = std::clamp(static_cast<int>(d), 0, 65535);
    extract_json_string_array(json, "history", out.history);
    if (static_cast<int>(out.history.size()) > out.max_lru) {
        out.history.resize(static_cast<size_t>(out.max_lru));
    }
    return true;
}

bool ConfigStore::load(const std::string& path, AppConfig& out) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return false;
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return deserialize_json(oss.str(), out);
}

bool ConfigStore::save(const std::string& path, const AppConfig& cfg) {
    std::ofstream ofs(path, std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs << serialize_json(cfg);
    return ofs.good();
}

} // namespace winmtr
