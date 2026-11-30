#pragma once

#include "core/cli_parser.hpp"
#include "core/config.hpp"
#include "core/http_api.hpp"
#include "core/trace_engine.hpp"
#include "dark_mode.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commctrl.h>

#include <memory>
#include <string>
#include <vector>

namespace winmtr::gui {

struct DisplayRow {
    int hop_ttl = 0;
    bool is_ecmp_subrow = false;
    bool has_route_change = false;
    std::string ip;
    std::string host;
    std::string asn;
    std::string asn_org;
    double loss_pct = 0.0;
    uint64_t sent = 0;
    uint64_t recv = 0;
    double best_ms = 0.0;
    double avg_ms = 0.0;
    double worst_ms = 0.0;
    double last_ms = 0.0;
    double jitter_ms = 0.0;
    double stddev_ms = 0.0;
    std::vector<double> rtt_history;
};

struct TraceSession {
    std::string title = "New Trace";
    std::string target;
    AddressFamily family = AddressFamily::Auto;
    ProbeProtocol protocol = ProbeProtocol::ICMP;
    std::unique_ptr<TraceEngine> engine;
    TraceSnapshot last_snapshot;
};

class MainWindow {
public:
    MainWindow(HINSTANCE hInstance, const CliOptions& cli_opts);
    ~MainWindow();

    bool create(int nCmdShow);
    HWND hwnd() const noexcept { return hwnd_; }

private:
    static constexpr UINT WM_APP_TRACE_UPDATE = WM_APP + 101;
    static constexpr UINT_PTR kUiRefreshTimerId = 1;

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    HFONT ui_font_ = nullptr;
    HBRUSH bg_brush_ = nullptr;
    HBRUSH surface_brush_ = nullptr;
    UINT dpi_ = 96;

    // Controls
    HWND combo_host_ = nullptr;
    HWND combo_family_ = nullptr;
    HWND combo_proto_ = nullptr;
    HWND btn_start_ = nullptr;
    HWND btn_pause_ = nullptr;
    HWND btn_reset_ = nullptr;
    HWND btn_newtab_ = nullptr;
    HWND btn_closetab_ = nullptr;
    HWND btn_export_ = nullptr;
    HWND btn_options_ = nullptr;
    HWND tab_sessions_ = nullptr;
    HWND list_hops_ = nullptr;
    HWND status_bar_ = nullptr;

    AppConfig config_;
    std::string config_path_;
    ThemePalette palette_;
    LocalHttpApiServer api_server_;

    std::vector<std::unique_ptr<TraceSession>> sessions_;
    int active_session_ = 0;
    std::vector<DisplayRow> display_rows_;

    CliOptions initial_cli_;

    int scale(int px) const noexcept;
    void create_controls();
    void update_fonts();
    void layout_controls(int width, int height);
    void apply_theme();
    void populate_history_combo();

    TraceSession* current_session();
    void add_session(const std::string& target = "", bool auto_start = false);
    void close_active_session();
    void switch_session(int index);
    void sync_toolbar_from_session();
    void refresh_list_view();
    void update_status_bar();

    void on_start_stop();
    void on_pause_resume();
    void on_reset();
    void on_export_menu();
    void on_options();
    void on_context_menu(POINT screen_pt);
    void show_hop_properties(int row_idx);

    void copy_text_to_clipboard(const std::string& utf8);
    void export_to_file(ExportFormat fmt, const wchar_t* filter, const wchar_t* def_ext);
    void restart_http_api();

    LRESULT handle_custom_draw(NMLVCUSTOMDRAW* cd);
    void draw_sparkline(HDC hdc, const RECT& rc, const std::vector<double>& history);

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT on_message(UINT msg, WPARAM wp, LPARAM lp);

    static INT_PTR CALLBACK options_dlg_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp);
};

} // namespace winmtr::gui
