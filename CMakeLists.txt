cmake_minimum_required(VERSION 3.20)
project(WinMTR2 VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(WINMTR_BUILD_TESTS "Build WinMTR2 unit tests" ON)
option(WINMTR_BUILD_GUI "Build native Windows GUI (WinMTR.exe)" ON)

# =============================================================================
# Core library (UI-agnostic, cross-platform C++20)
# =============================================================================
set(WINMTR_CORE_SOURCES
    src/core/ip_address.cpp
    src/core/stats.cpp
    src/core/cli_parser.cpp
    src/core/exporter.cpp
    src/core/config.cpp
    src/core/dns_asn.cpp
    src/core/trace_engine.cpp
    src/core/http_api.cpp
)

if(WIN32)
    list(APPEND WINMTR_CORE_SOURCES src/core/prober_win32.cpp)
else()
    list(APPEND WINMTR_CORE_SOURCES src/core/prober_posix.cpp)
endif()

add_library(winmtr-core STATIC ${WINMTR_CORE_SOURCES})
target_include_directories(winmtr-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

if(WIN32)
    target_compile_definitions(winmtr-core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
    target_link_libraries(winmtr-core PUBLIC ws2_32 iphlpapi dnsapi)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(winmtr-core PUBLIC Threads::Threads)
endif()

if(MSVC)
    target_compile_options(winmtr-core PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(winmtr-core PRIVATE -Wall -Wextra -Wpedantic)
endif()

# =============================================================================
# Headless CLI executable (winmtr-cli)
# =============================================================================
add_executable(winmtr-cli src/cli/main.cpp)
target_link_libraries(winmtr-cli PRIVATE winmtr-core)

if(MINGW)
    target_link_options(winmtr-cli PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# =============================================================================
# Native Windows GUI executable (WinMTR.exe, zero MFC)
# =============================================================================
if(WIN32 AND WINMTR_BUILD_GUI)
    add_executable(WinMTR WIN32
        src/gui/winmain.cpp
        src/gui/main_window.cpp
        src/gui/dark_mode.cpp
        src/gui/WinMTR.rc
    )
    target_link_libraries(WinMTR PRIVATE
        winmtr-core
        comctl32
        comdlg32
        dwmapi
        uxtheme
        shell32
        gdi32
        user32
        advapi32
    )
    if(MSVC)
        target_compile_options(WinMTR PRIVATE /W4 /permissive- /utf-8)
        set_target_properties(WinMTR PROPERTIES
            LINK_FLAGS "/ENTRY:wWinMainCRTStartup /MANIFEST:NO"
        )
    elseif(MINGW)
        target_compile_options(WinMTR PRIVATE -municode -Wall -Wextra)
        target_link_options(WinMTR PRIVATE -municode -static -static-libgcc -static-libstdc++)
    endif()
endif()

# =============================================================================
# Unit Tests (CTest)
# =============================================================================
if(WINMTR_BUILD_TESTS)
    enable_testing()
    add_executable(winmtr_tests tests/test_main.cpp)
    target_link_libraries(winmtr_tests PRIVATE winmtr-core)
    if(MINGW)
        target_link_options(winmtr_tests PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
    add_test(NAME winmtr_unit_tests COMMAND winmtr_tests)
endif()
