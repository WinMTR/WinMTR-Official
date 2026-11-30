#include "dark_mode.hpp"

#include <dwmapi.h>
#include <uxtheme.h>

namespace winmtr::gui {

bool is_windows_dark_mode_enabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0,
            KEY_READ,
            &hKey) != ERROR_SUCCESS) {
        return false;
    }

    DWORD value = 1;
    DWORD size = sizeof(value);
    LONG rc = RegQueryValueExW(hKey, L"AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<LPBYTE>(&value), &size);
    RegCloseKey(hKey);
    return (rc == ERROR_SUCCESS && value == 0);
}

bool resolve_dark_mode(ThemeMode mode) {
    switch (mode) {
        case ThemeMode::Dark:   return true;
        case ThemeMode::Light:  return false;
        case ThemeMode::System: return is_windows_dark_mode_enabled();
    }
    return false;
}

ThemePalette get_theme_palette(bool dark) {
    ThemePalette p;
    p.dark = dark;
    if (dark) {
        p.window_bg      = RGB(24, 24, 27);
        p.surface_bg     = RGB(30, 32, 38);
        p.alt_row_bg     = RGB(36, 39, 46);
        p.text_primary   = RGB(236, 240, 246);
        p.text_muted     = RGB(148, 163, 184);
        p.border         = RGB(63, 63, 70);
        p.loss_ok        = RGB(74, 222, 128);
        p.loss_warn      = RGB(251, 191, 36);
        p.loss_bad       = RGB(248, 113, 113);
        p.sparkline_line = RGB(56, 189, 248);
        p.sparkline_loss = RGB(248, 113, 113);
        p.ecmp_badge     = RGB(167, 139, 250);
    }
    return p;
}

void apply_window_dark_mode(HWND hwnd, bool dark) {
    if (!hwnd) return;
    BOOL use_dark = dark ? TRUE : FALSE;
    // DWMWA_USE_IMMERSIVE_DARK_MODE = 20 (Win10 2004+ / Win11), fallback 19 (Win10 1809-1909)
    constexpr DWORD kDwmwaDarkMode = 20;
    constexpr DWORD kDwmwaDarkModeOld = 19;
    if (FAILED(DwmSetWindowAttribute(hwnd, kDwmwaDarkMode, &use_dark, sizeof(use_dark)))) {
        DwmSetWindowAttribute(hwnd, kDwmwaDarkModeOld, &use_dark, sizeof(use_dark));
    }
}

void apply_control_dark_mode(HWND ctrl, bool dark) {
    if (!ctrl) return;
    SetWindowTheme(ctrl, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
}

} // namespace winmtr::gui
