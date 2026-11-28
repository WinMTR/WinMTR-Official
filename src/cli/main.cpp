#include "core/cli_parser.hpp"
#include "core/exporter.hpp"
#include "core/http_api.hpp"
#include "core/trace_engine.hpp"

#include <atomic>
#include <csignal>
#include <fstream>
#include <iostream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#endif

namespace {

std::atomic<bool> g_interrupted{false};

void signal_handler(int) {
    g_interrupted.store(true);
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "Error: WSAStartup failed\n";
        return 1;
    }
#endif

    auto parsed = winmtr::parse_cli_args(argc, argv);
    if (!parsed.ok) {
        std::cerr << "Error: " << parsed.error << "\n\n" << winmtr::cli_help_text();
#ifdef _WIN32
        WSACleanup();
#endif
        return 2;
    }

    const auto& opts = parsed.options;
    if (opts.show_help) {
        std::cout << winmtr::cli_help_text();
#ifdef _WIN32
        WSACleanup();
#endif
        return 0;
    }
    if (opts.show_version) {
        std::cout << "WinMTR2 v2.0.0\n";
#ifdef _WIN32
        WSACleanup();
#endif
        return 0;
    }
    if (opts.trace.target.empty()) {
        std::cerr << "Error: No target host specified.\n\n" << winmtr::cli_help_text();
#ifdef _WIN32
        WSACleanup();
#endif
        return 2;
    }

    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    winmtr::TraceEngine engine;
    winmtr::LocalHttpApiServer api_server;

    if (opts.metrics_port > 0) {
        if (api_server.start(opts.metrics_port, [&engine]() { return engine.snapshot(); })) {
            std::cerr << "HTTP API listening on http://127.0.0.1:" << opts.metrics_port
                      << " (/api/v1/snapshot, /metrics)\n";
        } else {
            std::cerr << "Warning: Failed to bind HTTP API on port " << opts.metrics_port << "\n";
        }
    }

    if (opts.stream_ndjson) {
        engine.set_update_callback([](const winmtr::TraceSnapshot& snap) {
            std::cout << winmtr::export_ndjson_line(snap) << std::flush;
        });
    } else if (!opts.report_mode) {
        engine.set_update_callback([](const winmtr::TraceSnapshot& snap) {
            std::cout << "\033[2J\033[H" << winmtr::export_text(snap) << std::flush;
        });
    }

    std::string err;
    if (!engine.start(opts.trace, &err)) {
        std::cerr << "Error: " << err << "\n";
#ifdef _WIN32
        WSACleanup();
#endif
        return 1;
    }

    if (opts.report_mode || opts.trace.max_cycles > 0) {
        engine.wait();
    } else {
        while (engine.is_running() && !g_interrupted.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        engine.stop();
    }

    if (!opts.stream_ndjson) {
        auto snap = engine.snapshot();
        std::string output = winmtr::export_snapshot(snap, opts.export_format);
        if (!opts.output_file.empty()) {
            std::ofstream ofs(opts.output_file, std::ios::binary | std::ios::trunc);
            if (!ofs.is_open()) {
                std::cerr << "Error: Failed to write output file: " << opts.output_file << "\n";
                api_server.stop();
#ifdef _WIN32
                WSACleanup();
#endif
                return 1;
            }
            ofs << output;
        } else {
            std::cout << output;
        }
    }

    api_server.stop();
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
