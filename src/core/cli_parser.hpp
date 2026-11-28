#pragma once

#include "types.hpp"

#include <optional>
#include <string>
#include <vector>

namespace winmtr {

struct CliOptions {
    TraceConfig trace;
    bool show_help = false;
    bool show_version = false;
    bool report_mode = false;
    bool stream_ndjson = false;
    ExportFormat export_format = ExportFormat::Text;
    std::string output_file;
    int metrics_port = 0; // 0 = disabled
    std::optional<ThemeMode> theme_override;
    int max_lru = 128;
    bool has_interval = false;
    bool has_size = false;
    bool has_numeric = false;
    bool has_max_lru = false;
};

struct CliParseResult {
    bool ok = true;
    std::string error;
    CliOptions options;
};

CliParseResult parse_cli_args(const std::vector<std::string>& args);
CliParseResult parse_cli_args(int argc, char** argv);
std::vector<std::string> split_command_line(const std::string& cmdline);
std::string cli_help_text();

} // namespace winmtr
