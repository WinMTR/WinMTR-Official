#pragma once

#include "types.hpp"

#include <string>

namespace winmtr {

std::string json_escape(const std::string& input);
std::string html_escape(const std::string& input);
std::string csv_escape(const std::string& input);

std::string export_text(const TraceSnapshot& snap);
std::string export_json(const TraceSnapshot& snap, bool pretty = true);
std::string export_ndjson_line(const TraceSnapshot& snap);
std::string export_csv(const TraceSnapshot& snap);
std::string export_markdown(const TraceSnapshot& snap);
std::string export_html(const TraceSnapshot& snap);
std::string export_prometheus(const TraceSnapshot& snap);

std::string export_snapshot(const TraceSnapshot& snap, ExportFormat format);

} // namespace winmtr
