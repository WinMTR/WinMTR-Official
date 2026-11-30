#include "core/cli_parser.hpp"
#include "main_window.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <string>
#include <vector>

namespace {

std::string wide_to_utf8(const wchar_t* s) {
    if (!s || !*s) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return {};
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), len - 1, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        MessageBoxW(nullptr, L"Failed to initialize Winsock 2.2.", L"WinMTR2", MB_ICONERROR);
        return 1;
    }

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_LISTVIEW_CLASSES | ICC_TAB_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    // Safe Unicode command-line parsing (replaces legacy strcat(m_lpCmdLine, " "))
    int argc = 0;
    LPWSTR* argv_w = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    if (argv_w) {
        for (int i = 1; i < argc; ++i) {
            args.push_back(wide_to_utf8(argv_w[i]));
        }
        LocalFree(argv_w);
    }

    auto parsed = winmtr::parse_cli_args(args);
    if (!parsed.ok) {
        std::wstring msg = utf8_to_wide("Invalid command-line argument: " + parsed.error + "\n\n" + winmtr::cli_help_text());
        MessageBoxW(nullptr, msg.c_str(), L"WinMTR2", MB_ICONERROR);
        WSACleanup();
        return 2;
    }
    if (parsed.options.show_help) {
        std::wstring msg = utf8_to_wide(winmtr::cli_help_text());
        MessageBoxW(nullptr, msg.c_str(), L"WinMTR2 — Help", MB_ICONINFORMATION);
        WSACleanup();
        return 0;
    }
    if (parsed.options.show_version) {
        MessageBoxW(nullptr, L"WinMTR2 v2.0.0\nDual-Stack Network Diagnostic Tool (GPL v2)", L"WinMTR2", MB_ICONINFORMATION);
        WSACleanup();
        return 0;
    }

    winmtr::gui::MainWindow main_win(hInstance, parsed.options);
    if (!main_win.create(nCmdShow)) {
        MessageBoxW(nullptr, L"Failed to create WinMTR2 main window.", L"WinMTR2", MB_ICONERROR);
        WSACleanup();
        return 1;
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(main_win.hwnd(), &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    WSACleanup();
    return static_cast<int>(msg.wParam);
}
