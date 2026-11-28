#include "cli_parser.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>

namespace winmtr {

namespace {

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool parse_int(const std::string& s, int& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    long val = std::strtol(s.c_str(), &end, 10);
    if (!end || *end != '\0') return false;
    if (val < -1000000 || val > 1000000) return false;
    out = static_cast<int>(val);
    return true;
}

bool parse_double(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    double val = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0') return false;
    out = val;
    return true;
}

} // namespace

std::vector<std::string> split_command_line(const std::string& cmdline) {
    std::vector<std::string> result;
    std::string current;
    bool in_quotes = false;

    for (size_t i = 0; i < cmdline.size(); ++i) {
        char c = cmdline[i];
        if (c == '"') {
            in_quotes = !in_quotes;
        } else if (!in_quotes && std::isspace(static_cast<unsigned char>(c))) {
            if (!current.empty()) {
                result.push_back(std::move(current));
                current.clear();
            }
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty()) {
        result.push_back(std::move(current));
    }
    return result;
}

CliParseResult parse_cli_args(int argc, char** argv) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        if (argv[i]) {
            args.emplace_back(argv[i]);
        }
    }
    return parse_cli_args(args);
}

CliParseResult parse_cli_args(const std::vector<std::string>& args) {
    CliParseResult res;
    auto& opts = res.options;

    auto require_value = [&](size_t& idx, const std::string& flag, std::string& out) -> bool {
        if (idx + 1 >= args.size()) {
            res.ok = false;
            res.error = "Missing value for option: " + flag;
            return false;
        }
        out = args[++idx];
        return true;
    };

    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg.empty()) continue;

        if (arg == "-h" || arg == "--help") {
            opts.show_help = true;
            return res;
        }
        if (arg == "-v" || arg == "--version") {
            opts.show_version = true;
            return res;
        }
        if (arg == "-4" || arg == "--ipv4") {
            opts.trace.family = AddressFamily::IPv4;
        } else if (arg == "-6" || arg == "--ipv6") {
            opts.trace.family = AddressFamily::IPv6;
        } else if (arg == "-n" || arg == "--numeric") {
            opts.trace.resolve_dns = false;
            opts.has_numeric = true;
        } else if (arg == "--no-asn") {
            opts.trace.lookup_asn = false;
        } else if (arg == "--asn") {
            opts.trace.lookup_asn = true;
        } else if (arg == "-r" || arg == "--report") {
            opts.report_mode = true;
            if (opts.trace.max_cycles == 0) {
                opts.trace.max_cycles = 10;
            }
        } else if (arg == "-j" || arg == "--json") {
            opts.export_format = ExportFormat::Json;
        } else if (arg == "--csv") {
            opts.export_format = ExportFormat::Csv;
        } else if (arg == "--markdown" || arg == "--md") {
            opts.export_format = ExportFormat::Markdown;
        } else if (arg == "--html") {
            opts.export_format = ExportFormat::Html;
        } else if (arg == "--text") {
            opts.export_format = ExportFormat::Text;
        } else if (arg == "--prometheus") {
            opts.export_format = ExportFormat::Prometheus;
        } else if (arg == "--stream-ndjson") {
            opts.stream_ndjson = true;
            opts.export_format = ExportFormat::Ndjson;
        } else if (arg == "-i" || arg == "--interval") {
            std::string val;
            if (!require_value(i, arg, val)) return res;
            double d = 0.0;
            if (!parse_double(val, d) || d <= 0.0) {
                res.ok = false;
                res.error = "Invalid interval: " + val;
                return res;
            }
            opts.trace.interval_sec = d;
            opts.has_interval = true;
        } else if (arg == "-s" || arg == "--size") {
            std::string val;
            if (!require_value(i, arg, val)) return res;
            int n = 0;
            if (!parse_int(val, n) || n < 16 || n > 65500) {
                res.ok = false;
                res.error = "Invalid ping size (must be 16..65500): " + val;
                return res;
            }
            opts.trace.ping_size = n;
            opts.has_size = true;
        } else if (arg == "-c" || arg == "--cycles" || arg == "--report-cycles") {
            std::string val;
            if (!require_value(i, arg, val)) return res;
            int n = 0;
            if (!parse_int(val, n) || n < 1) {
                res.ok = false;
                res.error = "Invalid cycles count: " + val;
                return res;
            }
            opts.trace.max_cycles = n;
        } else if (arg == "-m" || arg == "--max-hops") {
            std::string val;
            if (!require_value(i, arg, val)) return res;
            int n = 0;
            if (!parse_int(val, n) || n < 1 || n > 64) {
                res.ok = false;
                res.error = "Invalid max hops (must be 1..64): " + val;
                return res;
            }
            opts.trace.max_hops = n;
        } else if (arg == "--maxLRU") {
            std::string val;
            if (!require_value(i, arg, val)) return res;
            int n = 0;
            if (!parse_int(val, n) || n < 0 || n > 1000) {
                res.ok = false;
                res.error = "Invalid maxLRU: " + val;
                return res;
            }
            opts.max_lru = n;
            opts.has_max_lru = true;
        } else if (arg == "-t" || arg == "--timeout") {
            std::string val;
            if (!require_value(i, arg, val)) return res;
            int n = 0;
            if (!parse_int(val, n) || n < 200 || n > 15000) {
                res.ok = false;
                res.error = "Invalid timeout_ms (200..15000): " + val;
                return res;
            }
            opts.trace.timeout_ms = n;
        } else if (arg == "-P" || arg == "--protocol") {
            std::string val;
            if (!require_value(i, arg, val)) return res;
            std::string lower = to_lower(val);
            if (lower == "icmp") {
                opts.trace.protocol = ProbeProtocol::ICMP;
            } else if (lower == "tcp") {
                opts.trace.protocol = ProbeProtocol::TCP;
            } else if (lower == "udp") {
                opts.trace.protocol = ProbeProtocol::UDP;
            } else {
                res.ok = false;
                res.error = "Unknown protocol (expected icmp, tcp, or udp): " + val;
                return res;
            }
        } else if (arg == "--port") {
            std::string val;
            if (!require_value(i, arg, val)) return res;
            int n = 0;
            if (!parse_int(val, n) || n < 1 || n > 65535) {
                res.ok = false;
                res.error = "Invalid port (1..65535): " + val;
                return res;
            }
            opts.trace.dest_port = static_cast<uint16_t>(n);
        } else if (arg == "-o" || arg == "--output") {
            std::string val;
            if (!require_value(i, arg, val)) return res;
            opts.output_file = val;
        } else if (arg == "--metrics-port") {
            std::string val;
            if (!require_value(i, arg, val)) return res;
            int n = 0;
            if (!parse_int(val, n) || n < 1 || n > 65535) {
                res.ok = false;
                res.error = "Invalid metrics port (1..65535): " + val;
                return res;
            }
            opts.metrics_port = n;
        } else if (arg == "--theme") {
            std::string val;
            if (!require_value(i, arg, val)) return res;
            std::string lower = to_lower(val);
            if (lower == "system") opts.theme_override = ThemeMode::System;
            else if (lower == "light") opts.theme_override = ThemeMode::Light;
            else if (lower == "dark") opts.theme_override = ThemeMode::Dark;
            else {
                res.ok = false;
                res.error = "Invalid theme (expected system, light, or dark): " + val;
                return res;
            }
        } else if (arg[0] == '-') {
            res.ok = false;
            res.error = "Unknown option: " + arg;
            return res;
        } else {
            if (!opts.trace.target.empty()) {
                res.ok = false;
                res.error = "Unexpected extra argument: " + arg;
                return res;
            }
            opts.trace.target = arg;
        }
    }

    opts.trace.clamp();
    return res;
}

std::string cli_help_text() {
    std::ostringstream oss;
    oss << "WinMTR2 - Modern Dual-Stack Network Diagnostic Tool\n"
        << "\n"
        << "Usage:\n"
        << "  winmtr-cli [options] <host>\n"
        << "  WinMTR     [options] [host]\n"
        << "\n"
        << "Options:\n"
        << "  -4, --ipv4                 Force IPv4\n"
        << "  -6, --ipv6                 Force IPv6\n"
        << "  -P, --protocol <p>         Probe protocol: icmp (default), tcp, udp\n"
        << "      --port <port>          Destination port for TCP/UDP probes (default: 80)\n"
        << "  -i, --interval <sec>       Probe interval in seconds (default: 1.0)\n"
        << "  -s, --size <bytes>         Ping payload size, 16..65500 (default: 64)\n"
        << "  -m, --max-hops <n>         Maximum TTL hops, 1..64 (default: 30)\n"
        << "  -t, --timeout <ms>         Probe timeout in ms, 200..15000 (default: 3000)\n"
        << "  -n, --numeric              Disable reverse DNS lookups\n"
        << "      --no-asn               Disable ASN lookups\n"
        << "  -r, --report               Headless report mode (exits after cycles)\n"
        << "  -c, --cycles <n>           Number of probe cycles (default: 10 in report mode)\n"
        << "  -j, --json                 Export as mtr-compatible JSON\n"
        << "      --csv                  Export as CSV\n"
        << "      --markdown             Export as Markdown table\n"
        << "      --html                 Export as modern HTML report with sparklines\n"
        << "      --prometheus           Export as Prometheus text exposition format\n"
        << "      --stream-ndjson        Stream live snapshots as NDJSON lines\n"
        << "  -o, --output <file>        Write report output to file\n"
        << "      --metrics-port <port>  Start local HTTP API (/api/v1/snapshot, /metrics)\n"
        << "      --theme <mode>         GUI theme: system, light, dark\n"
        << "  -h, --help                 Show this help message\n"
        << "  -v, --version              Show version\n";
    return oss.str();
}

} // namespace winmtr
