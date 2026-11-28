# WinMTR2

A modern, dual-stack **C++20** re-engineering of **WinMTR** for network engineers — combining traceroute and continuous ping in a fast, zero-dependency, portable Windows native application and headless CLI.

Licensed under **GPL v2**.

---

## What's New in WinMTR2

### 1. Memory Safety, Concurrency & Accuracy Fixes
- Eliminated legacy stack/buffer overflows (`strcat(m_lpCmdLine)`, unchecked `pingsize`, fixed `sprintf`/`strcat` export buffers, uninitialized `RegQueryValueEx` size).
- Fixed classic WinMTR v0.92 statistics bugs (e.g., `Best` staying stuck at `0 ms` when packet #1 timed out, dead `SetWorst` no-op, cross-thread MFC UI access, and mutex misuse).
- Decoupled, thread-safe C++20 `winmtr-core` engine with RAII resource management.

### 2. Core Networking & Diagnostics
- **First-Class Dual-Stack IPv4 & IPv6**: Built on `iphlpapi.dll` (`IcmpSendEcho2` / `Icmp6SendEcho2`), `GetAddrInfoW`, and `GetNameInfoW` with `Auto`, `IPv4 (-4)`, and `IPv6 (-6)` modes.
- **ECMP / Multi-Path & Route-Flap Visibility**: Tracks all responding routers per TTL with expandable ECMP sub-rows and route-change indicators.
- **Richer Telemetry**: Floating-point RTT/Loss %, **RFC 3550 smoothed Jitter**, **Welford StdDev**, and **Team Cymru DNS ASN lookups**.
- **Probe Protocols**: Supports **ICMP**, **TCP**, and **UDP** probing with configurable destination port, payload size (16–65500 B), max hops (1–64), and timeout.
- **Multi-Tabbed Sessions**: Trace multiple endpoints concurrently with **Pause/Resume** and **Reset Stats**.

### 3. Modern Native Windows UI (Zero MFC)
- **Windows 10/11 Dark Mode**: Respects system theme (`DWMWA_USE_IMMERSIVE_DARK_MODE` + `DarkMode_Explorer`), plus manual Light / Dark / System selector.
- **Per-Monitor V2 DPI Awareness & Unicode (UTF-16)** throughout.
- **Visual Diagnostics**: Color-coded packet loss & latency thresholds and live inline GDI **latency sparklines**.
- **Right-Click Context Menu**: Copy IP, Copy Hostname, Copy Row, Trace Hop in New Tab, RDAP/WHOIS Lookup, Hop Properties.
- **Portable Configuration**: Saves settings and LRU host history to `winmtr2.json` alongside the executable (falling back to `%APPDATA%\WinMTR2\winmtr2.json`).

### 4. Structured Exports, Headless CLI & API Hooks
- **Export Formats**: `mtr --json`-compatible **JSON**, **CSV**, **Markdown** tables, modern escaped **HTML** reports with embedded SVG sparklines, classic ASCII **Text**, **NDJSON** streaming, and **Prometheus** exposition format.
- **Headless CLI (`winmtr-cli`)**:
  ```powershell
  # Run a 20-cycle IPv6 report and output mtr-compatible JSON
  winmtr-cli -6 -r -c 20 --json example.com

  # TCP probe on port 443, export HTML report with sparklines
  winmtr-cli -P tcp --port 443 -r -c 15 --html -o report.html example.com

  # Stream live NDJSON snapshots + expose local HTTP/Prometheus API
  winmtr-cli --stream-ndjson --metrics-port 9115 1.1.1.1
  ```
- **Local HTTP API** (`--metrics-port <port>` or Options dialog, bound to `127.0.0.1`):
  - `GET /api/v1/snapshot` — Live JSON snapshot
  - `GET /metrics` — Prometheus metrics (`winmtr_hop_loss_percent`, `winmtr_hop_rtt_avg_ms`, `winmtr_hop_jitter_ms`, etc.)
  - `GET /health` — Health check

---

## Building

### Windows (MSVC / Visual Studio 2022)
```powershell
cmake -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

### Cross-Compiling Windows x64 from Linux (MinGW-w64)
```bash
cmake -B build-win64 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake
cmake --build build-win64
```

### Linux (Core Library, CLI & Unit Tests)
```bash
cmake -B build-linux -G Ninja
cmake --build build-linux
ctest --test-dir build-linux --output-on-failure
```

---

## Packaging
Manifest templates for **winget**, **Scoop**, and **Chocolatey** are provided under [`packaging/`](packaging/), alongside automated GitHub Actions CI in [`.github/workflows/ci.yml`](.github/workflows/ci.yml) for `x64` and `ARM64` Windows builds and Linux unit tests.
