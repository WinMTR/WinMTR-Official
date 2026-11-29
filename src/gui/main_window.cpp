#include "main_window.hpp"
#include "core/exporter.hpp"
#include "resource.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace winmtr::gui {

namespace {

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::string wide_to_utf8(const std::wstring& s) {
    if (s.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring format_num(double v, int prec = 1) {
    wchar_t buf[32];
    std::swprintf(buf, 32, L"%.*f", prec, v);
    return std::wstring(buf);
}

struct ColumnDef {
    const wchar_t* title;
    int width;
    int fmt;
};

constexpr ColumnDef kColumns[] = {
    { L"Hop",     42,  LVCFMT_RIGHT },
    { L"Host",    240, LVCFMT_LEFT  },
    { L"ASN",     82,  LVCFMT_LEFT  },
    { L"Loss %",  62,  LVCFMT_RIGHT },
    { L"Sent",    52,  LVCFMT_RIGHT },
    { L"Recv",    52,  LVCFMT_RIGHT },
    { L"Best",    58,  LVCFMT_RIGHT },
    { L"Avg",     58,  LVCFMT_RIGHT },
    { L"Worst",   58,  LVCFMT_RIGHT },
    { L"Last",    58,  LVCFMT_RIGHT },
    { L"Jitter",  58,  LVCFMT_RIGHT },
    { L"StDev",   58,  LVCFMT_RIGHT },
    { L"Trend",   124, LVCFMT_LEFT  },
};

constexpr int kColTrend = 12;

} // namespace

MainWindow::MainWindow(HINSTANCE hInstance, const CliOptions& cli_opts)
    : hinst_(hInstance), initial_cli_(cli_opts) {
    config_path_ = ConfigStore::default_config_path();
    ConfigStore::load(config_path_, config_);

    if (cli_opts.has_interval) config_.interval_sec = cli_opts.trace.interval_sec;
    if (cli_opts.has_size) config_.ping_size = cli_opts.trace.ping_size;
    if (cli_opts.has_numeric) config_.resolve_dns = cli_opts.trace.resolve_dns;
    if (cli_opts.has_max_lru) config_.max_lru = cli_opts.max_lru;
    if (cli_opts.metrics_port > 0) config_.metrics_port = cli_opts.metrics_port;
    if (cli_opts.theme_override) config_.theme = *cli_opts.theme_override;
    if (cli_opts.trace.family != AddressFamily::Auto) config_.family = cli_opts.trace.family;
    if (cli_opts.trace.protocol != ProbeProtocol::ICMP) config_.protocol = cli_opts.trace.protocol;
}

MainWindow::~MainWindow() {
    api_server_.stop();
    for (auto& s : sessions_) {
        if (s && s->engine) s->engine->stop();
    }
    ConfigStore::save(config_path_, config_);
    if (ui_font_) DeleteObject(ui_font_);
    if (bg_brush_) DeleteObject(bg_brush_);
    if (surface_brush_) DeleteObject(surface_brush_);
}

int MainWindow::scale(int px) const noexcept {
    return MulDiv(px, static_cast<int>(dpi_), 96);
}

bool MainWindow::create(int nCmdShow) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = &MainWindow::wnd_proc;
    wc.hInstance = hinst_;
    wc.hIcon = LoadIconW(hinst_, MAKEINTRESOURCEW(IDI_WINMTR));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"WinMTR2MainWindow";

    if (!RegisterClassExW(&wc)) {
        return false;
    }

    hwnd_ = CreateWindowExW(
        0,
        wc.lpszClassName,
        L"WinMTR2 — Dual-Stack Network Diagnostics",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
        CW_USEDEFAULT, CW_USEDEFAULT,
        1120, 620,
        nullptr, nullptr, hinst_, this);

    if (!hwnd_) return false;

    ShowWindow(hwnd_, nCmdShow);
    UpdateWindow(hwnd_);
    return true;
}

void MainWindow::create_controls() {
    combo_host_ = CreateWindowExW(
        0, WC_COMBOBOXW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL,
        0, 0, 100, 200, hwnd_, reinterpret_cast<HMENU>(IDC_COMBO_HOST), hinst_, nullptr);

    combo_family_ = CreateWindowExW(
        0, WC_COMBOBOXW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
        0, 0, 70, 120, hwnd_, reinterpret_cast<HMENU>(IDC_COMBO_FAMILY), hinst_, nullptr);
    SendMessageW(combo_family_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Auto"));
    SendMessageW(combo_family_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"IPv4"));
    SendMessageW(combo_family_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"IPv6"));
    SendMessageW(combo_family_, CB_SETCURSEL, 0, 0);

    combo_proto_ = CreateWindowExW(
        0, WC_COMBOBOXW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
        0, 0, 70, 120, hwnd_, reinterpret_cast<HMENU>(IDC_COMBO_PROTO), hinst_, nullptr);
    SendMessageW(combo_proto_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ICMP"));
    SendMessageW(combo_proto_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"TCP"));
    SendMessageW(combo_proto_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"UDP"));
    SendMessageW(combo_proto_, CB_SETCURSEL, 0, 0);

    btn_start_ = CreateWindowExW(0, WC_BUTTONW, L"Start",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0, 0, 70, 26, hwnd_, reinterpret_cast<HMENU>(IDC_BTN_START), hinst_, nullptr);

    btn_pause_ = CreateWindowExW(0, WC_BUTTONW, L"Pause",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 70, 26, hwnd_, reinterpret_cast<HMENU>(IDC_BTN_PAUSE), hinst_, nullptr);
    EnableWindow(btn_pause_, FALSE);

    btn_reset_ = CreateWindowExW(0, WC_BUTTONW, L"Reset",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 64, 26, hwnd_, reinterpret_cast<HMENU>(IDC_BTN_RESET), hinst_, nullptr);

    btn_newtab_ = CreateWindowExW(0, WC_BUTTONW, L"+ Tab",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 60, 26, hwnd_, reinterpret_cast<HMENU>(IDC_BTN_NEWTAB), hinst_, nullptr);

    btn_closetab_ = CreateWindowExW(0, WC_BUTTONW, L"- Tab",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 60, 26, hwnd_, reinterpret_cast<HMENU>(IDC_BTN_CLOSETAB), hinst_, nullptr);

    btn_export_ = CreateWindowExW(0, WC_BUTTONW, L"Export \u25BE",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 76, 26, hwnd_, reinterpret_cast<HMENU>(IDC_BTN_EXPORT), hinst_, nullptr);

    btn_options_ = CreateWindowExW(0, WC_BUTTONW, L"Options",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 72, 26, hwnd_, reinterpret_cast<HMENU>(IDC_BTN_OPTIONS), hinst_, nullptr);

    tab_sessions_ = CreateWindowExW(
        0, WC_TABCONTROLW, L"",
        WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TCS_TABS,
        0, 0, 200, 28, hwnd_, reinterpret_cast<HMENU>(IDC_TAB_SESSIONS), hinst_, nullptr);

    list_hops_ = CreateWindowExW(
        WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        0, 0, 400, 300, hwnd_, reinterpret_cast<HMENU>(IDC_LIST_HOPS), hinst_, nullptr);

    ListView_SetExtendedListViewStyle(
        list_hops_,
        LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);

    for (int i = 0; i < static_cast<int>(std::size(kColumns)); ++i) {
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        col.pszText = const_cast<LPWSTR>(kColumns[i].title);
        col.cx = scale(kColumns[i].width);
        col.fmt = kColumns[i].fmt;
        ListView_InsertColumn(list_hops_, i, &col);
    }

    status_bar_ = CreateWindowExW(
        0, STATUSCLASSNAMEW, L"",
        WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP,
        0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(IDC_STATUS_BAR), hinst_, nullptr);

    update_fonts();
    populate_history_combo();
}

void MainWindow::update_fonts() {
    if (ui_font_) DeleteObject(ui_font_);
    ui_font_ = CreateFontW(
        -MulDiv(9, static_cast<int>(dpi_), 72),
        0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        L"Segoe UI");

    HWND ctrls[] = {
        combo_host_, combo_family_, combo_proto_,
        btn_start_, btn_pause_, btn_reset_, btn_newtab_, btn_closetab_,
        btn_export_, btn_options_, tab_sessions_, list_hops_, status_bar_
    };
    for (HWND c : ctrls) {
        if (c) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font_), TRUE);
    }
}

void MainWindow::layout_controls(int width, int height) {
    if (!list_hops_) return;

    const int pad = scale(8);
    const int row_h = scale(26);
    int y = pad;
    int x = pad;

    const int w_family = scale(68);
    const int w_proto  = scale(68);
    const int w_start  = scale(70);
    const int w_pause  = scale(68);
    const int w_reset  = scale(60);
    const int w_newtab = scale(58);
    const int w_close  = scale(58);
    const int w_export = scale(76);
    const int w_opts   = scale(68);
    const int gap = scale(6);

    int fixed_right = w_family + w_proto + w_start + w_pause + w_reset +
                      w_newtab + w_close + w_export + w_opts + gap * 9;
    int w_host = std::max(scale(140), width - pad * 2 - fixed_right);

    MoveWindow(combo_host_, x, y, w_host, scale(200), TRUE); x += w_host + gap;
    MoveWindow(combo_family_, x, y, w_family, scale(140), TRUE); x += w_family + gap;
    MoveWindow(combo_proto_, x, y, w_proto, scale(140), TRUE); x += w_proto + gap;
    MoveWindow(btn_start_, x, y, w_start, row_h, TRUE); x += w_start + gap;
    MoveWindow(btn_pause_, x, y, w_pause, row_h, TRUE); x += w_pause + gap;
    MoveWindow(btn_reset_, x, y, w_reset, row_h, TRUE); x += w_reset + gap;
    MoveWindow(btn_newtab_, x, y, w_newtab, row_h, TRUE); x += w_newtab + gap;
    MoveWindow(btn_closetab_, x, y, w_close, row_h, TRUE); x += w_close + gap;
    MoveWindow(btn_export_, x, y, w_export, row_h, TRUE); x += w_export + gap;
    MoveWindow(btn_options_, x, y, w_opts, row_h, TRUE);

    y += row_h + pad;
    int tab_h = scale(26);
    MoveWindow(tab_sessions_, pad, y, std::max(100, width - pad * 2), tab_h, TRUE);
    y += tab_h + scale(2);

    SendMessageW(status_bar_, WM_SIZE, 0, 0);
    RECT sb_rc{};
    GetWindowRect(status_bar_, &sb_rc);
    int sb_h = sb_rc.bottom - sb_rc.top;

    int list_h = std::max(scale(100), height - y - sb_h - pad);
    MoveWindow(list_hops_, pad, y, std::max(100, width - pad * 2), list_h, TRUE);
}

void MainWindow::apply_theme() {
    bool dark = resolve_dark_mode(config_.theme);
    palette_ = get_theme_palette(dark);

    if (bg_brush_) DeleteObject(bg_brush_);
    if (surface_brush_) DeleteObject(surface_brush_);
    bg_brush_ = CreateSolidBrush(palette_.window_bg);
    surface_brush_ = CreateSolidBrush(palette_.surface_bg);

    apply_window_dark_mode(hwnd_, dark);
    HWND ctrls[] = {
        combo_host_, combo_family_, combo_proto_,
        btn_start_, btn_pause_, btn_reset_, btn_newtab_, btn_closetab_,
        btn_export_, btn_options_, tab_sessions_, list_hops_, status_bar_
    };
    for (HWND c : ctrls) {
        apply_control_dark_mode(c, dark);
    }

    if (list_hops_) {
        ListView_SetBkColor(list_hops_, palette_.surface_bg);
        ListView_SetTextBkColor(list_hops_, palette_.surface_bg);
        ListView_SetTextColor(list_hops_, palette_.text_primary);
        HWND hdr = ListView_GetHeader(list_hops_);
        apply_control_dark_mode(hdr, dark);
    }

    RedrawWindow(hwnd_, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void MainWindow::populate_history_combo() {
    if (!combo_host_) return;
    wchar_t cur_text[512] = {};
    GetWindowTextW(combo_host_, cur_text, 512);
    SendMessageW(combo_host_, CB_RESETCONTENT, 0, 0);
    for (const auto& h : config_.history) {
        std::wstring wh = utf8_to_wide(h);
        SendMessageW(combo_host_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wh.c_str()));
    }
    SetWindowTextW(combo_host_, cur_text);
}

TraceSession* MainWindow::current_session() {
    if (active_session_ < 0 || active_session_ >= static_cast<int>(sessions_.size())) {
        return nullptr;
    }
    return sessions_[static_cast<size_t>(active_session_)].get();
}

void MainWindow::add_session(const std::string& target, bool auto_start) {
    auto s = std::make_unique<TraceSession>();
    s->target = target;
    s->title = target.empty() ? "New Trace" : target;
    s->family = config_.family;
    s->protocol = config_.protocol;
    s->engine = std::make_unique<TraceEngine>();

    int new_idx = static_cast<int>(sessions_.size());
    s->engine->set_update_callback([this](const TraceSnapshot&) {
        if (hwnd_) PostMessageW(hwnd_, WM_APP_TRACE_UPDATE, 0, 0);
    });

    sessions_.push_back(std::move(s));

    std::wstring wtitle = utf8_to_wide(sessions_.back()->title);
    TCITEMW tie{};
    tie.mask = TCIF_TEXT;
    tie.pszText = wtitle.data();
    TabCtrl_InsertItem(tab_sessions_, new_idx, &tie);

    switch_session(new_idx);
    if (auto_start && !target.empty()) {
        on_start_stop();
    }
}

void MainWindow::close_active_session() {
    if (sessions_.size() <= 1) {
        if (auto* s = current_session()) {
            s->engine->stop();
            s->engine->reset_stats();
            refresh_list_view();
            sync_toolbar_from_session();
        }
        return;
    }

    int idx = active_session_;
    sessions_[static_cast<size_t>(idx)]->engine->stop();
    sessions_.erase(sessions_.begin() + idx);
    TabCtrl_DeleteItem(tab_sessions_, idx);

    int next_idx = std::min(idx, static_cast<int>(sessions_.size()) - 1);
    switch_session(next_idx);
}

void MainWindow::switch_session(int index) {
    if (index < 0 || index >= static_cast<int>(sessions_.size())) return;
    active_session_ = index;
    TabCtrl_SetCurSel(tab_sessions_, index);
    sync_toolbar_from_session();
    refresh_list_view();
    update_status_bar();
}

void MainWindow::sync_toolbar_from_session() {
    auto* s = current_session();
    if (!s) return;

    std::wstring wtarget = utf8_to_wide(s->target);
    SetWindowTextW(combo_host_, wtarget.c_str());

    int fam_idx = (s->family == AddressFamily::IPv4) ? 1 : (s->family == AddressFamily::IPv6 ? 2 : 0);
    SendMessageW(combo_family_, CB_SETCURSEL, fam_idx, 0);

    int proto_idx = (s->protocol == ProbeProtocol::TCP) ? 1 : (s->protocol == ProbeProtocol::UDP ? 2 : 0);
    SendMessageW(combo_proto_, CB_SETCURSEL, proto_idx, 0);

    bool running = s->engine->is_running();
    bool paused = s->engine->is_paused();
    SetWindowTextW(btn_start_, running ? L"Stop" : L"Start");
    SetWindowTextW(btn_pause_, paused ? L"Resume" : L"Pause");
    EnableWindow(btn_pause_, running ? TRUE : FALSE);
    EnableWindow(btn_closetab_, sessions_.size() > 1 ? TRUE : FALSE);
    EnableWindow(combo_host_, running ? FALSE : TRUE);
    EnableWindow(combo_family_, running ? FALSE : TRUE);
    EnableWindow(combo_proto_, running ? FALSE : TRUE);
}

void MainWindow::on_start_stop() {
    auto* s = current_session();
    if (!s) return;

    if (s->engine->is_running()) {
        s->engine->stop();
        sync_toolbar_from_session();
        update_status_bar();
        return;
    }

    wchar_t buf[512] = {};
    GetWindowTextW(combo_host_, buf, 512);
    std::string target = wide_to_utf8(buf);
    while (!target.empty() && std::isspace(static_cast<unsigned char>(target.front()))) target.erase(target.begin());
    while (!target.empty() && std::isspace(static_cast<unsigned char>(target.back()))) target.pop_back();

    if (target.empty()) {
        MessageBoxW(hwnd_, L"Please enter a hostname or IPv4/IPv6 address.", L"WinMTR2", MB_ICONINFORMATION);
        SetFocus(combo_host_);
        return;
    }

    int fam_sel = static_cast<int>(SendMessageW(combo_family_, CB_GETCURSEL, 0, 0));
    s->family = (fam_sel == 1) ? AddressFamily::IPv4 : (fam_sel == 2 ? AddressFamily::IPv6 : AddressFamily::Auto);

    int proto_sel = static_cast<int>(SendMessageW(combo_proto_, CB_GETCURSEL, 0, 0));
    s->protocol = (proto_sel == 1) ? ProbeProtocol::TCP : (proto_sel == 2 ? ProbeProtocol::UDP : ProbeProtocol::ICMP);

    s->target = target;
    s->title = target;

    TraceConfig tc;
    tc.target = target;
    tc.family = s->family;
    tc.protocol = s->protocol;
    tc.interval_sec = config_.interval_sec;
    tc.ping_size = config_.ping_size;
    tc.max_hops = config_.max_hops;
    tc.timeout_ms = config_.timeout_ms;
    tc.dest_port = config_.dest_port;
    tc.resolve_dns = config_.resolve_dns;
    tc.lookup_asn = config_.lookup_asn;

    std::string err;
    if (!s->engine->start(tc, &err)) {
        std::wstring werr = utf8_to_wide(err);
        MessageBoxW(hwnd_, werr.c_str(), L"WinMTR2 — Resolution Error", MB_ICONERROR);
        return;
    }

    // Update tab title and LRU history
    std::wstring wtitle = utf8_to_wide(s->title);
    TCITEMW tie{};
    tie.mask = TCIF_TEXT;
    tie.pszText = wtitle.data();
    TabCtrl_SetItem(tab_sessions_, active_session_, &tie);

    config_.add_history(target);
    ConfigStore::save(config_path_, config_);
    populate_history_combo();

    sync_toolbar_from_session();
    update_status_bar();
}

void MainWindow::on_pause_resume() {
    auto* s = current_session();
    if (!s || !s->engine->is_running()) return;
    if (s->engine->is_paused()) s->engine->resume();
    else s->engine->pause();
    sync_toolbar_from_session();
    update_status_bar();
}

void MainWindow::on_reset() {
    auto* s = current_session();
    if (!s) return;
    s->engine->reset_stats();
    refresh_list_view();
}

void MainWindow::refresh_list_view() {
    auto* s = current_session();
    if (!s || !list_hops_) return;

    s->last_snapshot = s->engine->snapshot();
    display_rows_.clear();

    for (const auto& hop : s->last_snapshot.hops) {
        if (hop.responders.empty()) {
            DisplayRow row;
            row.hop_ttl = hop.ttl;
            row.host = hop.last_error.empty() ? "No response from host" : hop.last_error;
            row.loss_pct = hop.loss_percent();
            row.sent = hop.total_sent;
            row.recv = hop.total_received;
            row.rtt_history = hop.rtt_history;
            display_rows_.push_back(std::move(row));
            continue;
        }
        for (size_t idx = 0; idx < hop.responders.size(); ++idx) {
            const auto& r = hop.responders[idx];
            DisplayRow row;
            row.hop_ttl = hop.ttl;
            row.is_ecmp_subrow = (idx > 0);
            row.has_route_change = hop.has_route_change;
            row.ip = r.address.to_string();
            row.host = (!r.hostname.empty() && r.hostname != row.ip)
                ? (r.hostname + " (" + row.ip + ")")
                : row.ip;
            if (idx > 0) row.host = "  \xE2\x86\xB3 ECMP: " + row.host;
            row.asn = r.asn;
            row.asn_org = r.asn_org;
            row.loss_pct = r.loss_percent();
            row.sent = r.sent;
            row.recv = r.received;
            row.best_ms = r.best_rtt_ms;
            row.avg_ms = r.avg_rtt_ms;
            row.worst_ms = r.worst_rtt_ms;
            row.last_ms = r.last_rtt_ms;
            row.jitter_ms = r.jitter_ms;
            row.stddev_ms = r.stddev_rtt_ms;
            if (idx == 0) row.rtt_history = hop.rtt_history;
            display_rows_.push_back(std::move(row));
        }
    }

    SendMessageW(list_hops_, WM_SETREDRAW, FALSE, 0);

    int existing = ListView_GetItemCount(list_hops_);
    int needed = static_cast<int>(display_rows_.size());
    while (existing > needed) {
        ListView_DeleteItem(list_hops_, --existing);
    }

    for (int i = 0; i < needed; ++i) {
        const auto& r = display_rows_[static_cast<size_t>(i)];
        std::wstring c0 = r.is_ecmp_subrow ? L"" : std::to_wstring(r.hop_ttl);

        if (i >= existing) {
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = i;
            item.pszText = c0.data();
            ListView_InsertItem(list_hops_, &item);
        } else {
            ListView_SetItemText(list_hops_, i, 0, c0.data());
        }

        auto set_col = [&](int col, const std::wstring& txt) {
            ListView_SetItemText(list_hops_, i, col, const_cast<LPWSTR>(txt.c_str()));
        };

        set_col(1, utf8_to_wide(r.host));
        set_col(2, r.asn.empty() ? L"-" : utf8_to_wide(r.asn));
        set_col(3, format_num(r.loss_pct, 1) + L"%");
        set_col(4, std::to_wstring(r.sent));
        set_col(5, std::to_wstring(r.recv));

        if (r.recv > 0) {
            set_col(6, format_num(r.best_ms, 1));
            set_col(7, format_num(r.avg_ms, 1));
            set_col(8, format_num(r.worst_ms, 1));
            set_col(9, format_num(r.last_ms, 1));
            set_col(10, format_num(r.jitter_ms, 1));
            set_col(11, format_num(r.stddev_ms, 1));
        } else {
            for (int c = 6; c <= 11; ++c) set_col(c, L"-");
        }
        set_col(12, L""); // Sparkline is custom-drawn in NM_CUSTOMDRAW
    }

    SendMessageW(list_hops_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list_hops_, nullptr, FALSE);
}

void MainWindow::update_status_bar() {
    if (!status_bar_) return;
    auto* s = current_session();
    std::wstring msg = L"Ready — Right-click any hop for actions, double-click for details";
    if (s) {
        if (s->engine->is_running()) {
            std::string ip = s->last_snapshot.resolved_target.to_string();
            std::string state = s->engine->is_paused() ? "Paused" : "Tracing";
            msg = utf8_to_wide(state + " " + s->target + (ip.empty() ? "" : (" (" + ip + ")")));
        }
    }
    if (api_server_.is_running()) {
        msg += L"  |  HTTP API: http://127.0.0.1:" + std::to_wstring(api_server_.port());
    }
    SendMessageW(status_bar_, SB_SETTEXTW, 0, reinterpret_cast<LPARAM>(msg.c_str()));
}

void MainWindow::draw_sparkline(HDC hdc, const RECT& rc, const std::vector<double>& history) {
    if (history.empty()) return;
    int w = rc.right - rc.left - 8;
    int h = rc.bottom - rc.top - 4;
    if (w < 8 || h < 6) return;

    double max_rtt = 1.0;
    for (double v : history) {
        if (v > max_rtt) max_rtt = v;
    }

    HPEN line_pen = CreatePen(PS_SOLID, 1, palette_.sparkline_line);
    HPEN loss_pen = CreatePen(PS_SOLID, 2, palette_.sparkline_loss);
    HGDIOBJ old_pen = SelectObject(hdc, line_pen);

    const size_t n = history.size();
    const double step = (n > 1) ? static_cast<double>(w) / static_cast<double>(n - 1) : static_cast<double>(w);
    const int x0 = rc.left + 4;
    const int y0 = rc.top + 2;

    bool has_prev = false;
    for (size_t i = 0; i < n; ++i) {
        int x = x0 + static_cast<int>(static_cast<double>(i) * step);
        if (history[i] < 0.0) {
            SelectObject(hdc, loss_pen);
            MoveToEx(hdc, x, y0, nullptr);
            LineTo(hdc, x, y0 + h);
            SelectObject(hdc, line_pen);
            has_prev = false;
        } else {
            double norm = std::clamp(history[i] / max_rtt, 0.0, 1.0);
            int y = y0 + h - static_cast<int>(norm * static_cast<double>(h));
            if (!has_prev) {
                MoveToEx(hdc, x, y, nullptr);
                has_prev = true;
            } else {
                LineTo(hdc, x, y);
            }
        }
    }

    SelectObject(hdc, old_pen);
    DeleteObject(line_pen);
    DeleteObject(loss_pen);
}

LRESULT MainWindow::handle_custom_draw(NMLVCUSTOMDRAW* cd) {
    switch (cd->nmcd.dwDrawStage) {
        case CDDS_PREPAINT:
            return CDRF_NOTIFYITEMDRAW;
        case CDDS_ITEMPREPAINT:
            return CDRF_NOTIFYSUBITEMDRAW;
        case CDDS_SUBITEM | CDDS_ITEMPREPAINT: {
            int row_idx = static_cast<int>(cd->nmcd.dwItemSpec);
            int col = cd->iSubItem;
            if (row_idx < 0 || row_idx >= static_cast<int>(display_rows_.size())) {
                return CDRF_DODEFAULT;
            }
            const auto& r = display_rows_[static_cast<size_t>(row_idx)];

            cd->clrTextBk = (row_idx % 2 == 1) ? palette_.alt_row_bg : palette_.surface_bg;
            cd->clrText = r.is_ecmp_subrow ? palette_.ecmp_badge : palette_.text_primary;

            if (col == 3) { // Loss %
                if (r.loss_pct >= 10.0) cd->clrText = palette_.loss_bad;
                else if (r.loss_pct > 0.0) cd->clrText = palette_.loss_warn;
                else cd->clrText = palette_.loss_ok;
            } else if ((col == 7 || col == 9) && r.recv > 0) { // Avg / Last RTT highlight
                double val = (col == 7) ? r.avg_ms : r.last_ms;
                if (val >= 150.0) cd->clrText = palette_.loss_bad;
                else if (val >= 75.0) cd->clrText = palette_.loss_warn;
            } else if (col == 2) {
                cd->clrText = palette_.text_muted;
            } else if (col == kColTrend) {
                return CDRF_NOTIFYPOSTPAINT;
            }
            return CDRF_NEWFONT;
        }
        case CDDS_SUBITEM | CDDS_ITEMPOSTPAINT: {
            if (cd->iSubItem == kColTrend) {
                int row_idx = static_cast<int>(cd->nmcd.dwItemSpec);
                if (row_idx >= 0 && row_idx < static_cast<int>(display_rows_.size())) {
                    RECT rc{};
                    ListView_GetSubItemRect(list_hops_, row_idx, kColTrend, LVIR_BOUNDS, &rc);
                    draw_sparkline(cd->nmcd.hdc, rc, display_rows_[static_cast<size_t>(row_idx)].rtt_history);
                }
            }
            return CDRF_DODEFAULT;
        }
        default:
            return CDRF_DODEFAULT;
    }
}

void MainWindow::copy_text_to_clipboard(const std::string& utf8) {
    std::wstring w = utf8_to_wide(utf8);
    if (!OpenClipboard(hwnd_)) return;
    EmptyClipboard();
    size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        void* ptr = GlobalLock(mem);
        if (ptr) {
            std::memcpy(ptr, w.c_str(), bytes);
            GlobalUnlock(mem);
            SetClipboardData(CF_UNICODETEXT, mem);
        }
    }
    CloseClipboard();
}

void MainWindow::export_to_file(ExportFormat fmt, const wchar_t* filter, const wchar_t* def_ext) {
    auto* s = current_session();
    if (!s) return;

    wchar_t filename[MAX_PATH] = {};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = filename;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = def_ext;
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;

    if (!GetSaveFileNameW(&ofn)) return;

    std::string content = export_snapshot(s->engine->snapshot(), fmt);
    std::ofstream ofs(wide_to_utf8(filename), std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        MessageBoxW(hwnd_, L"Failed to save report file.", L"WinMTR2", MB_ICONERROR);
        return;
    }
    ofs << content;
}

void MainWindow::on_export_menu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IDM_COPY_TEXT, L"Copy Text Table");
    AppendMenuW(menu, MF_STRING, IDM_COPY_MARKDOWN, L"Copy Markdown Table");
    AppendMenuW(menu, MF_STRING, IDM_COPY_JSON, L"Copy JSON (mtr schema)");
    AppendMenuW(menu, MF_STRING, IDM_COPY_CSV, L"Copy CSV");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXPORT_TEXT, L"Export Text (.txt)...");
    AppendMenuW(menu, MF_STRING, IDM_EXPORT_JSON, L"Export JSON (.json)...");
    AppendMenuW(menu, MF_STRING, IDM_EXPORT_CSV, L"Export CSV (.csv)...");
    AppendMenuW(menu, MF_STRING, IDM_EXPORT_MARKDOWN, L"Export Markdown (.md)...");
    AppendMenuW(menu, MF_STRING, IDM_EXPORT_HTML, L"Export HTML Report (.html)...");

    RECT rc{};
    GetWindowRect(btn_export_, &rc);
    TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_TOPALIGN, rc.left, rc.bottom, 0, hwnd_, nullptr);
    DestroyMenu(menu);
}

void MainWindow::on_context_menu(POINT screen_pt) {
    int sel = ListView_GetNextItem(list_hops_, -1, LVNI_SELECTED);
    if (sel < 0 || sel >= static_cast<int>(display_rows_.size())) return;

    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IDM_CTX_COPY_IP, L"Copy IP Address");
    AppendMenuW(menu, MF_STRING, IDM_CTX_COPY_HOST, L"Copy Hostname");
    AppendMenuW(menu, MF_STRING, IDM_CTX_COPY_ROW, L"Copy Row Summary");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_CTX_TRACE_HOP, L"Trace This Hop in New Tab");
    AppendMenuW(menu, MF_STRING, IDM_CTX_RDAP_LOOKUP, L"RDAP / WHOIS Lookup in Browser");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_CTX_PROPERTIES, L"Hop Properties...");

    TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_TOPALIGN, screen_pt.x, screen_pt.y, 0, hwnd_, nullptr);
    DestroyMenu(menu);
}

void MainWindow::show_hop_properties(int row_idx) {
    if (row_idx < 0 || row_idx >= static_cast<int>(display_rows_.size())) return;
    const auto& r = display_rows_[static_cast<size_t>(row_idx)];

    std::ostringstream oss;
    oss << "Hop #" << r.hop_ttl << (r.is_ecmp_subrow ? " (ECMP Responder)" : "") << "\n"
        << "Host:   " << r.host << "\n"
        << "IP:     " << (r.ip.empty() ? "-" : r.ip) << "\n"
        << "ASN:    " << (r.asn.empty() ? "-" : r.asn) << (r.asn_org.empty() ? "" : (" (" + r.asn_org + ")")) << "\n\n"
        << std::fixed << std::setprecision(2)
        << "Sent:   " << r.sent << "   Recv: " << r.recv << "   Loss: " << r.loss_pct << "%\n"
        << "Best:   " << r.best_ms << " ms\n"
        << "Avg:    " << r.avg_ms << " ms\n"
        << "Worst:  " << r.worst_ms << " ms\n"
        << "Last:   " << r.last_ms << " ms\n"
        << "Jitter: " << r.jitter_ms << " ms\n"
        << "StDev:  " << r.stddev_ms << " ms\n";

    std::wstring msg = utf8_to_wide(oss.str());
    MessageBoxW(hwnd_, msg.c_str(), L"WinMTR2 — Hop Properties", MB_OK | MB_ICONINFORMATION);
}

void MainWindow::restart_http_api() {
    api_server_.stop();
    if (config_.metrics_port > 0) {
        api_server_.start(config_.metrics_port, [this]() {
            if (auto* s = current_session()) {
                return s->engine->snapshot();
            }
            return TraceSnapshot{};
        });
    }
    update_status_bar();
}

struct OptionsDialogState {
    AppConfig* cfg = nullptr;
    bool history_cleared = false;
};

INT_PTR CALLBACK MainWindow::options_dlg_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<OptionsDialogState*>(GetWindowLongPtrW(dlg, GWLP_USERDATA));
    switch (msg) {
        case WM_INITDIALOG: {
            st = reinterpret_cast<OptionsDialogState*>(lp);
            SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
            apply_window_dark_mode(dlg, resolve_dark_mode(st->cfg->theme));

            SetDlgItemTextW(dlg, IDC_OPT_INTERVAL, format_num(st->cfg->interval_sec, 1).c_str());
            SetDlgItemInt(dlg, IDC_OPT_SIZE, static_cast<UINT>(st->cfg->ping_size), FALSE);
            SetDlgItemInt(dlg, IDC_OPT_MAXHOPS, static_cast<UINT>(st->cfg->max_hops), FALSE);
            SetDlgItemInt(dlg, IDC_OPT_TIMEOUT, static_cast<UINT>(st->cfg->timeout_ms), FALSE);
            SetDlgItemInt(dlg, IDC_OPT_PORT, static_cast<UINT>(st->cfg->dest_port), FALSE);
            SetDlgItemInt(dlg, IDC_OPT_METRICS_PORT, static_cast<UINT>(st->cfg->metrics_port), FALSE);

            CheckDlgButton(dlg, IDC_OPT_DNS, st->cfg->resolve_dns ? BST_CHECKED : BST_UNCHECKED);
            CheckDlgButton(dlg, IDC_OPT_ASN, st->cfg->lookup_asn ? BST_CHECKED : BST_UNCHECKED);

            HWND cb = GetDlgItem(dlg, IDC_OPT_THEME);
            SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"System"));
            SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Light"));
            SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Dark"));
            SendMessageW(cb, CB_SETCURSEL, static_cast<WPARAM>(st->cfg->theme), 0);
            return TRUE;
        }
        case WM_COMMAND: {
            switch (LOWORD(wp)) {
                case IDC_OPT_CLEAR_HISTORY:
                    if (st && st->cfg) {
                        st->cfg->clear_history();
                        st->history_cleared = true;
                        MessageBoxW(dlg, L"Host history cleared.", L"WinMTR2", MB_OK | MB_ICONINFORMATION);
                    }
                    return TRUE;
                case IDOK: {
                    if (st && st->cfg) {
                        wchar_t buf[64] = {};
                        GetDlgItemTextW(dlg, IDC_OPT_INTERVAL, buf, 64);
                        double iv = std::wcstod(buf, nullptr);
                        if (iv >= 0.1 && iv <= 60.0) st->cfg->interval_sec = iv;

                        BOOL ok = FALSE;
                        UINT v = GetDlgItemInt(dlg, IDC_OPT_SIZE, &ok, FALSE);
                        if (ok) st->cfg->ping_size = std::clamp(static_cast<int>(v), 16, 65500);

                        v = GetDlgItemInt(dlg, IDC_OPT_MAXHOPS, &ok, FALSE);
                        if (ok) st->cfg->max_hops = std::clamp(static_cast<int>(v), 1, 64);

                        v = GetDlgItemInt(dlg, IDC_OPT_TIMEOUT, &ok, FALSE);
                        if (ok) st->cfg->timeout_ms = std::clamp(static_cast<int>(v), 200, 15000);

                        v = GetDlgItemInt(dlg, IDC_OPT_PORT, &ok, FALSE);
                        if (ok) st->cfg->dest_port = static_cast<uint16_t>(std::clamp(static_cast<int>(v), 1, 65535));

                        v = GetDlgItemInt(dlg, IDC_OPT_METRICS_PORT, &ok, FALSE);
                        if (ok) st->cfg->metrics_port = std::clamp(static_cast<int>(v), 0, 65535);

                        st->cfg->resolve_dns = (IsDlgButtonChecked(dlg, IDC_OPT_DNS) == BST_CHECKED);
                        st->cfg->lookup_asn = (IsDlgButtonChecked(dlg, IDC_OPT_ASN) == BST_CHECKED);

                        int sel = static_cast<int>(SendDlgItemMessageW(dlg, IDC_OPT_THEME, CB_GETCURSEL, 0, 0));
                        st->cfg->theme = (sel == 1) ? ThemeMode::Light : (sel == 2 ? ThemeMode::Dark : ThemeMode::System);
                    }
                    EndDialog(dlg, IDOK);
                    return TRUE;
                }
                case IDCANCEL:
                    EndDialog(dlg, IDCANCEL);
                    return TRUE;
            }
            break;
        }
    }
    return FALSE;
}

void MainWindow::on_options() {
    OptionsDialogState st{ &config_, false };
    if (DialogBoxParamW(hinst_, MAKEINTRESOURCEW(IDD_OPTIONS), hwnd_, &MainWindow::options_dlg_proc, reinterpret_cast<LPARAM>(&st)) == IDOK) {
        ConfigStore::save(config_path_, config_);
        apply_theme();
        restart_http_api();
        if (st.history_cleared) {
            populate_history_combo();
        }
    }
}

LRESULT CALLBACK MainWindow::wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    MainWindow* self = reinterpret_cast<MainWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<MainWindow*>(cs->lpCreateParams);
        self->hwnd_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self) {
        return self->on_message(msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT MainWindow::on_message(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            HDC hdc = GetDC(hwnd_);
            dpi_ = static_cast<UINT>(GetDeviceCaps(hdc, LOGPIXELSX));
            ReleaseDC(hwnd_, hdc);

            create_controls();
            apply_theme();

            add_session(initial_cli_.trace.target, !initial_cli_.trace.target.empty());
            restart_http_api();
            SetTimer(hwnd_, kUiRefreshTimerId, 500, nullptr);
            return 0;
        }
        case WM_SIZE:
            layout_controls(LOWORD(lp), HIWORD(lp));
            return 0;
        case WM_DPICHANGED: {
            dpi_ = HIWORD(wp);
            update_fonts();
            const auto* suggested = reinterpret_cast<const RECT*>(lp);
            SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_SETTINGCHANGE:
            if (config_.theme == ThemeMode::System) {
                apply_theme();
            }
            return 0;
        case WM_ERASEBKGND: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            FillRect(hdc, &rc, bg_brush_ ? bg_brush_ : reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1));
            return 1;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, palette_.text_primary);
            SetBkColor(hdc, palette_.window_bg);
            return reinterpret_cast<LRESULT>(bg_brush_);
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC hdc = reinterpret_cast<HDC>(wp);
            SetTextColor(hdc, palette_.text_primary);
            SetBkColor(hdc, palette_.surface_bg);
            return reinterpret_cast<LRESULT>(surface_brush_);
        }
        case WM_APP_TRACE_UPDATE:
        case WM_TIMER:
            refresh_list_view();
            update_status_bar();
            return 0;
        case WM_NOTIFY: {
            auto* hdr = reinterpret_cast<NMHDR*>(lp);
            if (hdr->hwndFrom == tab_sessions_ && hdr->code == TCN_SELCHANGE) {
                switch_session(TabCtrl_GetCurSel(tab_sessions_));
                return 0;
            }
            if (hdr->hwndFrom == list_hops_) {
                if (hdr->code == NM_CUSTOMDRAW) {
                    return handle_custom_draw(reinterpret_cast<NMLVCUSTOMDRAW*>(lp));
                }
                if (hdr->code == NM_DBLCLK) {
                    auto* act = reinterpret_cast<NMITEMACTIVATE*>(lp);
                    show_hop_properties(act->iItem);
                    return 0;
                }
                if (hdr->code == NM_RCLICK) {
                    POINT pt{};
                    GetCursorPos(&pt);
                    on_context_menu(pt);
                    return 0;
                }
            }
            break;
        }
        case DM_GETDEFID:
            return MAKELRESULT(IDC_BTN_START, DC_HASDEFID);
        case WM_COMMAND: {
            int id = LOWORD(wp);
            auto* s = current_session();
            switch (id) {
                case IDOK:
                case IDC_BTN_START:    on_start_stop(); return 0;
                case IDC_BTN_PAUSE:    on_pause_resume(); return 0;
                case IDC_BTN_RESET:    on_reset(); return 0;
                case IDC_BTN_NEWTAB:   add_session(); return 0;
                case IDC_BTN_CLOSETAB: close_active_session(); return 0;
                case IDC_BTN_EXPORT:   on_export_menu(); return 0;
                case IDC_BTN_OPTIONS:  on_options(); return 0;

                case IDM_COPY_TEXT:
                    if (s) copy_text_to_clipboard(export_text(s->engine->snapshot()));
                    return 0;
                case IDM_COPY_MARKDOWN:
                    if (s) copy_text_to_clipboard(export_markdown(s->engine->snapshot()));
                    return 0;
                case IDM_COPY_JSON:
                    if (s) copy_text_to_clipboard(export_json(s->engine->snapshot(), true));
                    return 0;
                case IDM_COPY_CSV:
                    if (s) copy_text_to_clipboard(export_csv(s->engine->snapshot()));
                    return 0;

                case IDM_EXPORT_TEXT:
                    export_to_file(ExportFormat::Text, L"Text Files (*.txt)\0*.txt\0All Files (*.*)\0*.*\0", L"txt");
                    return 0;
                case IDM_EXPORT_JSON:
                    export_to_file(ExportFormat::Json, L"JSON Files (*.json)\0*.json\0All Files (*.*)\0*.*\0", L"json");
                    return 0;
                case IDM_EXPORT_CSV:
                    export_to_file(ExportFormat::Csv, L"CSV Files (*.csv)\0*.csv\0All Files (*.*)\0*.*\0", L"csv");
                    return 0;
                case IDM_EXPORT_MARKDOWN:
                    export_to_file(ExportFormat::Markdown, L"Markdown Files (*.md)\0*.md\0All Files (*.*)\0*.*\0", L"md");
                    return 0;
                case IDM_EXPORT_HTML:
                    export_to_file(ExportFormat::Html, L"HTML Reports (*.html)\0*.html\0All Files (*.*)\0*.*\0", L"html");
                    return 0;

                case IDM_CTX_COPY_IP:
                case IDM_CTX_COPY_HOST:
                case IDM_CTX_COPY_ROW:
                case IDM_CTX_TRACE_HOP:
                case IDM_CTX_RDAP_LOOKUP:
                case IDM_CTX_PROPERTIES: {
                    int sel = ListView_GetNextItem(list_hops_, -1, LVNI_SELECTED);
                    if (sel >= 0 && sel < static_cast<int>(display_rows_.size())) {
                        const auto& r = display_rows_[static_cast<size_t>(sel)];
                        if (id == IDM_CTX_COPY_IP && !r.ip.empty()) {
                            copy_text_to_clipboard(r.ip);
                        } else if (id == IDM_CTX_COPY_HOST) {
                            copy_text_to_clipboard(r.host);
                        } else if (id == IDM_CTX_COPY_ROW) {
                            std::ostringstream oss;
                            oss << r.hop_ttl << "\t" << r.host << "\t" << r.asn << "\t"
                                << r.loss_pct << "%\t" << r.sent << "\t" << r.recv << "\t"
                                << r.best_ms << "\t" << r.avg_ms << "\t" << r.worst_ms << "\t"
                                << r.last_ms << "\t" << r.jitter_ms;
                            copy_text_to_clipboard(oss.str());
                        } else if (id == IDM_CTX_TRACE_HOP && !r.ip.empty()) {
                            add_session(r.ip, true);
                        } else if (id == IDM_CTX_RDAP_LOOKUP && !r.ip.empty()) {
                            std::wstring url = utf8_to_wide("https://rdap.arin.net/registry/ip/" + r.ip);
                            ShellExecuteW(hwnd_, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                        } else if (id == IDM_CTX_PROPERTIES) {
                            show_hop_properties(sel);
                        }
                    }
                    return 0;
                }
            }
            break;
        }
        case WM_DESTROY:
            KillTimer(hwnd_, kUiRefreshTimerId);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

} // namespace winmtr::gui
