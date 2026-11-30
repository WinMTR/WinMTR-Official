#pragma once

#include "core/types.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace winmtr::gui {

struct ThemePalette {
    bool dark = false;
    COLORREF window_bg = RGB(243, 244, 246);
    COLORREF surface_bg = RGB(255, 255, 255);
    COLORREF alt_row_bg = RGB(248, 250, 252);
    COLORREF text_primary = RGB(15, 23, 42);
    COLORREF text_muted = RGB(100, 116, 139);
    COLORREF border = RGB(203, 213, 225);
    COLORREF loss_ok = RGB(22, 163, 74);
    COLORREF loss_warn = RGB(217, 119, 6);
    COLORREF loss_bad = RGB(220, 38, 38);
    COLORREF sparkline_line = RGB(2, 132, 199);
    COLORREF sparkline_loss = RGB(220, 38, 38);
    COLORREF ecmp_badge = RGB(124, 58, 237);
};

bool is_windows_dark_mode_enabled();
bool resolve_dark_mode(ThemeMode mode);
ThemePalette get_theme_palette(bool dark);

void apply_window_dark_mode(HWND hwnd, bool dark);
void apply_control_dark_mode(HWND ctrl, bool dark);

} // namespace winmtr::gui
