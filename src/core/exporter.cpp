#include "exporter.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <sstream>

namespace winmtr {

namespace {

std::string format_double(double val, int precision = 1) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(precision) << val;
    return oss.str();
}

const char* protocol_name(ProbeProtocol p) {
    switch (p) {
        case ProbeProtocol::ICMP: return "ICMP";
        case ProbeProtocol::TCP:  return "TCP";
        case ProbeProtocol::UDP:  return "UDP";
    }
    return "ICMP";
}

const char* family_name(AddressFamily f) {
    switch (f) {
        case AddressFamily::IPv4: return "IPv4";
        case AddressFamily::IPv6: return "IPv6";
        case AddressFamily::Auto: return "Auto";
    }
    return "Auto";
}

std::string display_host(const ResponderStats& r) {
    std::string ip = r.address.to_string();
    if (!r.hostname.empty() && r.hostname != ip) {
        return r.hostname + " (" + ip + ")";
    }
    return ip.empty() ? "???" : ip;
}

std::string render_svg_sparkline(const std::vector<double>& history) {
    if (history.empty()) return {};
    constexpr double width = 120.0;
    constexpr double height = 22.0;

    double max_rtt = 1.0;
    for (double v : history) {
        if (v > max_rtt) max_rtt = v;
    }

    std::ostringstream svg;
    svg << "<svg width=\"120\" height=\"22\" viewBox=\"0 0 120 22\" xmlns=\"http://www.w3.org/2000/svg\">";

    const size_t n = history.size();
    const double step = (n > 1) ? (width / static_cast<double>(n - 1)) : width;

    std::ostringstream points;
    bool in_segment = false;
    for (size_t i = 0; i < n; ++i) {
        const double x = static_cast<double>(i) * step;
        if (history[i] < 0.0) {
            if (in_segment) {
                svg << "<polyline fill=\"none\" stroke=\"#38bdf8\" stroke-width=\"1.5\" points=\""
                    << points.str() << "\"/>";
                points.str("");
                points.clear();
                in_segment = false;
            }
            svg << "<line x1=\"" << format_double(x, 1) << "\" y1=\"2\" x2=\""
                << format_double(x, 1) << "\" y2=\"20\" stroke=\"#ef4444\" stroke-width=\"1.5\"/>";
        } else {
            const double norm = std::clamp(history[i] / max_rtt, 0.0, 1.0);
            const double y = (height - 2.0) - norm * (height - 4.0);
            if (in_segment) points << ' ';
            points << format_double(x, 1) << ',' << format_double(y, 1);
            in_segment = true;
        }
    }
    if (in_segment) {
        svg << "<polyline fill=\"none\" stroke=\"#38bdf8\" stroke-width=\"1.5\" points=\""
            << points.str() << "\"/>";
    }

    svg << "</svg>";
    return svg.str();
}

} // namespace

std::string json_escape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char c : input) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::string html_escape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (char c : input) {
        switch (c) {
            case '&':  out += "&amp;";  break;
            case '<':  out += "&lt;";   break;
            case '>':  out += "&gt;";   break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&#39;";  break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

std::string csv_escape(const std::string& input) {
    bool needs_quotes = false;
    for (char c : input) {
        if (c == ',' || c == '"' || c == '\n' || c == '\r') {
            needs_quotes = true;
            break;
        }
    }
    if (!needs_quotes) return input;
    std::string out = "\"";
    for (char c : input) {
        if (c == '"') out += "\"\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string export_text(const TraceSnapshot& snap) {
    std::ostringstream oss;
    oss << "WinMTR2 Report — Target: " << snap.target;
    if (snap.resolved_target.is_valid()) {
        oss << " (" << snap.resolved_target.to_string() << ")";
    }
    oss << " [" << family_name(snap.active_family) << "/" << protocol_name(snap.protocol)
        << ", " << snap.ping_size << "B]\n";

    oss << "+----+------------------------------------------+----------+-------+------+------+-------+-------+-------+-------+-------+\n";
    oss << "| Nr | Host                                     | ASN      | Loss% | Sent | Recv |  Best |  Avrg | Worst |  Last |  Jitr |\n";
    oss << "+----+------------------------------------------+----------+-------+------+------+-------+-------+-------+-------+-------+\n";

    for (const auto& hop : snap.hops) {
        if (hop.responders.empty()) {
            std::string msg = hop.last_error.empty() ? "No response from host" : hop.last_error;
            if (msg.size() > 40) msg = msg.substr(0, 37) + "...";
            oss << "| " << std::setw(2) << hop.ttl << " | "
                << std::left << std::setw(40) << msg << std::right << " | "
                << std::setw(8) << "-" << " | "
                << std::setw(5) << format_double(hop.loss_percent(), 1) << " | "
                << std::setw(4) << hop.total_sent << " | "
                << std::setw(4) << hop.total_received << " | "
                << std::setw(5) << "-" << " | "
                << std::setw(5) << "-" << " | "
                << std::setw(5) << "-" << " | "
                << std::setw(5) << "-" << " | "
                << std::setw(5) << "-" << " |\n";
            continue;
        }

        for (size_t idx = 0; idx < hop.responders.size(); ++idx) {
            const auto& r = hop.responders[idx];
            std::string host = display_host(r);
            if (idx > 0) host = "  [ECMP] " + host;
            if (host.size() > 40) host = host.substr(0, 37) + "...";

            std::string asn = r.asn.empty() ? "-" : r.asn;
            if (asn.size() > 8) asn = asn.substr(0, 8);

            oss << "| " << std::setw(2) << (idx == 0 ? std::to_string(hop.ttl) : "") << " | "
                << std::left << std::setw(40) << host << std::right << " | "
                << std::setw(8) << asn << " | "
                << std::setw(5) << format_double(r.loss_percent(), 1) << " | "
                << std::setw(4) << r.sent << " | "
                << std::setw(4) << r.received << " | "
                << std::setw(5) << format_double(r.best_rtt_ms, 1) << " | "
                << std::setw(5) << format_double(r.avg_rtt_ms, 1) << " | "
                << std::setw(5) << format_double(r.worst_rtt_ms, 1) << " | "
                << std::setw(5) << format_double(r.last_rtt_ms, 1) << " | "
                << std::setw(5) << format_double(r.jitter_ms, 1) << " |\n";
        }
    }

    oss << "+----+------------------------------------------+----------+-------+------+------+-------+-------+-------+-------+-------+\n";
    return oss.str();
}

std::string export_json(const TraceSnapshot& snap, bool pretty) {
    const std::string nl = pretty ? "\n" : "";
    const std::string i1 = pretty ? "  " : "";
    const std::string i2 = pretty ? "    " : "";
    const std::string i3 = pretty ? "      " : "";
    const std::string i4 = pretty ? "        " : "";

    // Matches Linux `mtr --json` top-level `report.mtr` + `report.hubs` schema,
    // extended with ECMP responders, ASN, and Jitter fields.
    std::ostringstream oss;
    oss << "{" << nl
        << i1 << "\"report\": {" << nl
        << i2 << "\"mtr\": {" << nl
        << i3 << "\"src\": \"localhost\"," << nl
        << i3 << "\"dst\": \"" << json_escape(snap.target) << "\"," << nl
        << i3 << "\"dst_ip\": \"" << json_escape(snap.resolved_target.to_string()) << "\"," << nl
        << i3 << "\"family\": \"" << family_name(snap.active_family) << "\"," << nl
        << i3 << "\"protocol\": \"" << protocol_name(snap.protocol) << "\"," << nl
        << i3 << "\"psize\": " << snap.ping_size << "," << nl
        << i3 << "\"started_epoch_ms\": " << snap.started_epoch_ms << "," << nl
        << i3 << "\"updated_epoch_ms\": " << snap.updated_epoch_ms << nl
        << i2 << "}," << nl
        << i2 << "\"hubs\": [" << nl;

    for (size_t h = 0; h < snap.hops.size(); ++h) {
        const auto& hop = snap.hops[h];
        const bool has_r = !hop.responders.empty();
        const ResponderStats* primary = has_r ? &hop.responders[0] : nullptr;

        oss << i3 << "{" << nl
            << i4 << "\"count\": " << hop.ttl << "," << nl
            << i4 << "\"host\": \"" << json_escape(primary ? (primary->hostname.empty() ? primary->address.to_string() : primary->hostname) : "???") << "\"," << nl
            << i4 << "\"ip\": \"" << json_escape(primary ? primary->address.to_string() : "") << "\"," << nl
            << i4 << "\"asn\": \"" << json_escape(primary ? primary->asn : "") << "\"," << nl
            << i4 << "\"asn_org\": \"" << json_escape(primary ? primary->asn_org : "") << "\"," << nl
            << i4 << "\"Loss%\": " << format_double(hop.loss_percent(), 2) << "," << nl
            << i4 << "\"Snt\": " << hop.total_sent << "," << nl
            << i4 << "\"Recv\": " << hop.total_received << "," << nl
            << i4 << "\"Last\": " << format_double(primary ? primary->last_rtt_ms : 0.0, 2) << "," << nl
            << i4 << "\"Avg\": " << format_double(primary ? primary->avg_rtt_ms : 0.0, 2) << "," << nl
            << i4 << "\"Best\": " << format_double(primary ? primary->best_rtt_ms : 0.0, 2) << "," << nl
            << i4 << "\"Wrst\": " << format_double(primary ? primary->worst_rtt_ms : 0.0, 2) << "," << nl
            << i4 << "\"StDev\": " << format_double(primary ? primary->stddev_rtt_ms : 0.0, 2) << "," << nl
            << i4 << "\"Javg\": " << format_double(primary ? primary->jitter_ms : 0.0, 2) << "," << nl
            << i4 << "\"route_change\": " << (hop.has_route_change ? "true" : "false") << "," << nl
            << i4 << "\"responders\": [";

        for (size_t r_idx = 0; r_idx < hop.responders.size(); ++r_idx) {
            const auto& r = hop.responders[r_idx];
            if (r_idx > 0) oss << ",";
            oss << "{\"ip\":\"" << json_escape(r.address.to_string())
                << "\",\"hostname\":\"" << json_escape(r.hostname)
                << "\",\"asn\":\"" << json_escape(r.asn)
                << "\",\"sent\":" << r.sent
                << ",\"recv\":" << r.received
                << ",\"loss_pct\":" << format_double(r.loss_percent(), 2)
                << ",\"best_ms\":" << format_double(r.best_rtt_ms, 2)
                << ",\"avg_ms\":" << format_double(r.avg_rtt_ms, 2)
                << ",\"worst_ms\":" << format_double(r.worst_rtt_ms, 2)
                << ",\"last_ms\":" << format_double(r.last_rtt_ms, 2)
                << ",\"stddev_ms\":" << format_double(r.stddev_rtt_ms, 2)
                << ",\"jitter_ms\":" << format_double(r.jitter_ms, 2)
                << "}";
        }
        oss << "]" << nl
            << i3 << "}" << (h + 1 < snap.hops.size() ? "," : "") << nl;
    }

    oss << i2 << "]" << nl
        << i1 << "}" << nl
        << "}";
    if (pretty) oss << "\n";
    return oss.str();
}

std::string export_ndjson_line(const TraceSnapshot& snap) {
    return export_json(snap, false) + "\n";
}

std::string export_csv(const TraceSnapshot& snap) {
    std::ostringstream oss;
    oss << "hop,responder_idx,ip,hostname,asn,asn_org,loss_pct,sent,recv,best_ms,avg_ms,worst_ms,last_ms,stddev_ms,jitter_ms,route_change\n";

    for (const auto& hop : snap.hops) {
        if (hop.responders.empty()) {
            oss << hop.ttl << ",0,,,,,";
            oss << format_double(hop.loss_percent(), 2) << ","
                << hop.total_sent << "," << hop.total_received
                << ",0.0,0.0,0.0,0.0,0.0,0.0,"
                << (hop.has_route_change ? "true" : "false") << "\n";
            continue;
        }
        for (size_t idx = 0; idx < hop.responders.size(); ++idx) {
            const auto& r = hop.responders[idx];
            oss << hop.ttl << "," << idx << ","
                << csv_escape(r.address.to_string()) << ","
                << csv_escape(r.hostname) << ","
                << csv_escape(r.asn) << ","
                << csv_escape(r.asn_org) << ","
                << format_double(r.loss_percent(), 2) << ","
                << r.sent << "," << r.received << ","
                << format_double(r.best_rtt_ms, 2) << ","
                << format_double(r.avg_rtt_ms, 2) << ","
                << format_double(r.worst_rtt_ms, 2) << ","
                << format_double(r.last_rtt_ms, 2) << ","
                << format_double(r.stddev_rtt_ms, 2) << ","
                << format_double(r.jitter_ms, 2) << ","
                << (hop.has_route_change ? "true" : "false") << "\n";
        }
    }
    return oss.str();
}

std::string export_markdown(const TraceSnapshot& snap) {
    std::ostringstream oss;
    oss << "### WinMTR2 Trace: `" << snap.target << "`";
    if (snap.resolved_target.is_valid()) {
        oss << " (`" << snap.resolved_target.to_string() << "`)";
    }
    oss << " — " << family_name(snap.active_family) << " / " << protocol_name(snap.protocol) << "\n\n";

    oss << "| Hop | Host | ASN | Loss % | Sent | Recv | Best (ms) | Avg (ms) | Worst (ms) | Last (ms) | Jitter (ms) | StDev (ms) |\n";
    oss << "|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n";

    for (const auto& hop : snap.hops) {
        if (hop.responders.empty()) {
            oss << "| " << hop.ttl << " | *No response* | - | "
                << format_double(hop.loss_percent(), 1) << "% | "
                << hop.total_sent << " | " << hop.total_received
                << " | - | - | - | - | - | - |\n";
            continue;
        }
        for (size_t idx = 0; idx < hop.responders.size(); ++idx) {
            const auto& r = hop.responders[idx];
            std::string host = display_host(r);
            if (idx > 0) host = "↳ ECMP: " + host;
            oss << "| " << (idx == 0 ? std::to_string(hop.ttl) : "") << " | `"
                << host << "` | "
                << (r.asn.empty() ? "-" : r.asn) << " | "
                << format_double(r.loss_percent(), 1) << "% | "
                << r.sent << " | " << r.received << " | "
                << format_double(r.best_rtt_ms, 1) << " | "
                << format_double(r.avg_rtt_ms, 1) << " | "
                << format_double(r.worst_rtt_ms, 1) << " | "
                << format_double(r.last_rtt_ms, 1) << " | "
                << format_double(r.jitter_ms, 1) << " | "
                << format_double(r.stddev_rtt_ms, 1) << " |\n";
        }
    }
    return oss.str();
}

std::string export_html(const TraceSnapshot& snap) {
    std::ostringstream oss;
    oss << "<!DOCTYPE html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n"
        << "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">\n"
        << "<title>WinMTR2 Report - " << html_escape(snap.target) << "</title>\n"
        << "<style>\n"
        << "  :root { color-scheme: dark light; }\n"
        << "  body { font-family: -apple-system, BlinkMacSystemFont, 'Segoe UI', Roboto, sans-serif; "
        << "background: #0f172a; color: #e2e8f0; margin: 24px; }\n"
        << "  h1 { font-size: 1.35rem; margin-bottom: 4px; }\n"
        << "  .meta { color: #94a3b8; font-size: 0.9rem; margin-bottom: 16px; }\n"
        << "  table { width: 100%; border-collapse: collapse; font-size: 0.88rem; background: #1e293b; border-radius: 8px; overflow: hidden; }\n"
        << "  th, td { padding: 8px 10px; border-bottom: 1px solid #334155; text-align: right; }\n"
        << "  th { background: #0f172a; color: #94a3b8; font-weight: 600; text-transform: uppercase; font-size: 0.75rem; }\n"
        << "  td.left, th.left { text-align: left; }\n"
        << "  tr:hover { background: #263449; }\n"
        << "  .loss-ok { color: #4ade80; }\n"
        << "  .loss-warn { color: #fbbf24; font-weight: 600; }\n"
        << "  .loss-bad { color: #f87171; font-weight: 700; }\n"
        << "  .ecmp { color: #a78bfa; font-size: 0.75rem; margin-left: 6px; }\n"
        << "</style>\n</head>\n<body>\n";

    oss << "<h1>WinMTR2 Network Diagnostic Report</h1>\n"
        << "<div class=\"meta\">Target: <strong>" << html_escape(snap.target) << "</strong>";
    if (snap.resolved_target.is_valid()) {
        oss << " (" << html_escape(snap.resolved_target.to_string()) << ")";
    }
    oss << " &middot; " << family_name(snap.active_family)
        << " / " << protocol_name(snap.protocol)
        << " &middot; " << snap.ping_size << " bytes</div>\n";

    oss << "<table>\n<thead><tr>"
        << "<th>Hop</th><th class=\"left\">Host</th><th class=\"left\">ASN</th>"
        << "<th>Loss %</th><th>Sent</th><th>Recv</th>"
        << "<th>Best</th><th>Avg</th><th>Worst</th><th>Last</th><th>Jitter</th><th>StDev</th>"
        << "<th class=\"left\">Trend</th>"
        << "</tr></thead>\n<tbody>\n";

    for (const auto& hop : snap.hops) {
        auto loss_cls = [](double pct) {
            if (pct >= 10.0) return "loss-bad";
            if (pct > 0.0) return "loss-warn";
            return "loss-ok";
        };

        if (hop.responders.empty()) {
            oss << "<tr><td>" << hop.ttl << "</td><td class=\"left\"><em>"
                << html_escape(hop.last_error.empty() ? "No response from host" : hop.last_error)
                << "</em></td><td class=\"left\">-</td>"
                << "<td class=\"" << loss_cls(hop.loss_percent()) << "\">"
                << format_double(hop.loss_percent(), 1) << "%</td>"
                << "<td>" << hop.total_sent << "</td><td>" << hop.total_received << "</td>"
                << "<td>-</td><td>-</td><td>-</td><td>-</td><td>-</td><td>-</td>"
                << "<td class=\"left\">" << render_svg_sparkline(hop.rtt_history) << "</td></tr>\n";
            continue;
        }

        for (size_t idx = 0; idx < hop.responders.size(); ++idx) {
            const auto& r = hop.responders[idx];
            oss << "<tr><td>" << (idx == 0 ? std::to_string(hop.ttl) : "") << "</td>"
                << "<td class=\"left\">" << html_escape(display_host(r));
            if (idx > 0) oss << "<span class=\"ecmp\">ECMP</span>";
            else if (hop.has_route_change) oss << "<span class=\"ecmp\">MULTI-PATH</span>";
            oss << "</td><td class=\"left\">" << html_escape(r.asn.empty() ? "-" : r.asn) << "</td>"
                << "<td class=\"" << loss_cls(r.loss_percent()) << "\">"
                << format_double(r.loss_percent(), 1) << "%</td>"
                << "<td>" << r.sent << "</td><td>" << r.received << "</td>"
                << "<td>" << format_double(r.best_rtt_ms, 1) << "</td>"
                << "<td>" << format_double(r.avg_rtt_ms, 1) << "</td>"
                << "<td>" << format_double(r.worst_rtt_ms, 1) << "</td>"
                << "<td>" << format_double(r.last_rtt_ms, 1) << "</td>"
                << "<td>" << format_double(r.jitter_ms, 1) << "</td>"
                << "<td>" << format_double(r.stddev_rtt_ms, 1) << "</td>"
                << "<td class=\"left\">" << (idx == 0 ? render_svg_sparkline(hop.rtt_history) : "")
                << "</td></tr>\n";
        }
    }

    oss << "</tbody>\n</table>\n</body>\n</html>\n";
    return oss.str();
}

std::string export_prometheus(const TraceSnapshot& snap) {
    std::ostringstream oss;
    oss << "# HELP winmtr_hop_loss_percent Packet loss percentage for hop\n"
        << "# TYPE winmtr_hop_loss_percent gauge\n"
        << "# HELP winmtr_hop_rtt_avg_ms Average RTT in milliseconds\n"
        << "# TYPE winmtr_hop_rtt_avg_ms gauge\n"
        << "# HELP winmtr_hop_rtt_last_ms Last RTT in milliseconds\n"
        << "# TYPE winmtr_hop_rtt_last_ms gauge\n"
        << "# HELP winmtr_hop_jitter_ms Smoothed RFC 3550 jitter in milliseconds\n"
        << "# TYPE winmtr_hop_jitter_ms gauge\n"
        << "# HELP winmtr_hop_packets_sent_total Total probes sent to hop\n"
        << "# TYPE winmtr_hop_packets_sent_total counter\n";

    const std::string target_esc = json_escape(snap.target);
    for (const auto& hop : snap.hops) {
        const std::string ip = hop.responders.empty() ? "unknown" : hop.responders[0].address.to_string();
        const std::string asn = hop.responders.empty() ? "" : hop.responders[0].asn;
        const std::string labels = "target=\"" + target_esc + "\",hop=\"" + std::to_string(hop.ttl) +
                                   "\",ip=\"" + json_escape(ip) + "\",asn=\"" + json_escape(asn) + "\"";
        oss << "winmtr_hop_loss_percent{" << labels << "} " << format_double(hop.loss_percent(), 2) << "\n";
        oss << "winmtr_hop_packets_sent_total{" << labels << "} " << hop.total_sent << "\n";
        if (!hop.responders.empty()) {
            const auto& r = hop.responders[0];
            oss << "winmtr_hop_rtt_avg_ms{" << labels << "} " << format_double(r.avg_rtt_ms, 3) << "\n";
            oss << "winmtr_hop_rtt_last_ms{" << labels << "} " << format_double(r.last_rtt_ms, 3) << "\n";
            oss << "winmtr_hop_jitter_ms{" << labels << "} " << format_double(r.jitter_ms, 3) << "\n";
        }
    }
    return oss.str();
}

std::string export_snapshot(const TraceSnapshot& snap, ExportFormat format) {
    switch (format) {
        case ExportFormat::Text:       return export_text(snap);
        case ExportFormat::Json:       return export_json(snap, true);
        case ExportFormat::Ndjson:     return export_ndjson_line(snap);
        case ExportFormat::Csv:        return export_csv(snap);
        case ExportFormat::Markdown:   return export_markdown(snap);
        case ExportFormat::Html:       return export_html(snap);
        case ExportFormat::Prometheus: return export_prometheus(snap);
    }
    return export_text(snap);
}

} // namespace winmtr
