#include "core/cli_parser.hpp"
#include "core/config.hpp"
#include "core/dns_asn.hpp"
#include "core/exporter.hpp"
#include "core/http_api.hpp"
#include "core/ip_address.hpp"
#include "core/stats.hpp"
#include "core/trace_engine.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {

int g_passed = 0;
int g_failed = 0;

#define EXPECT_TRUE(cond) do { \
    if (!(cond)) { \
        std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #cond "\n"; \
        ++g_failed; \
    } else { \
        ++g_passed; \
    } \
} while (0)

#define EXPECT_EQ(a, b) do { \
    if (!((a) == (b))) { \
        std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " #a " == " #b "\n"; \
        ++g_failed; \
    } else { \
        ++g_passed; \
    } \
} while (0)

#define EXPECT_NEAR(a, b, eps) do { \
    if (std::fabs((a) - (b)) > (eps)) { \
        std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " << (a) << " vs " << (b) << "\n"; \
        ++g_failed; \
    } else { \
        ++g_passed; \
    } \
} while (0)

void test_ip_address() {
    using namespace winmtr;

    auto v4 = IpAddress::parse("8.8.8.8");
    EXPECT_TRUE(v4.has_value());
    EXPECT_TRUE(v4->is_v4());
    EXPECT_EQ(v4->to_string(), std::string("8.8.8.8"));

    auto v6 = IpAddress::parse("2001:4860:4860::8888");
    EXPECT_TRUE(v6.has_value());
    EXPECT_TRUE(v6->is_v6());
    EXPECT_EQ(v6->to_string(), std::string("2001:4860:4860::8888"));

    auto v6_bracketed = IpAddress::parse("[2606:4700:4700::1111]");
    EXPECT_TRUE(v6_bracketed.has_value());
    EXPECT_TRUE(v6_bracketed->is_v6());
    EXPECT_EQ(v6_bracketed->to_string(), std::string("2606:4700:4700::1111"));

    auto v6_zone = IpAddress::parse("fe80::1%eth0");
    EXPECT_TRUE(v6_zone.has_value());
    EXPECT_TRUE(v6_zone->is_v6());

    EXPECT_TRUE(!IpAddress::parse("not.an.ip").has_value());
    EXPECT_TRUE(!IpAddress::parse("").has_value());
    EXPECT_TRUE(!IpAddress::parse("999.999.999.999").has_value());
}

void test_stats_and_ecmp() {
    using namespace winmtr;

    HopAggregator hop(3, 5);

    // Regression test for classic WinMTR v0.92 bug:
    // If packet #1 times out, Best must NOT get stuck at 0.0 ms!
    ProbeResult timeout_probe;
    timeout_probe.ttl = 3;
    timeout_probe.received = false;
    timeout_probe.status_message = "Request timed out";
    hop.record_probe(timeout_probe);

    auto ip_a = *IpAddress::parse("198.51.100.1");
    auto ip_b = *IpAddress::parse("198.51.100.2");

    hop.record_probe(ProbeResult{3, true, false, ip_a, 10.0, "OK"});
    hop.record_probe(ProbeResult{3, true, false, ip_a, 20.0, "OK"});
    hop.record_probe(ProbeResult{3, true, false, ip_a, 30.0, "OK"});

    // ECMP second responder at the same TTL
    hop.record_probe(ProbeResult{3, true, false, ip_b, 15.0, "OK"});
    hop.record_probe(ProbeResult{3, true, false, ip_b, 25.0, "OK"});

    auto snap = hop.snapshot();
    EXPECT_EQ(snap.total_sent, 6ULL);
    EXPECT_EQ(snap.total_received, 5ULL);
    EXPECT_TRUE(snap.has_route_change);
    EXPECT_EQ(snap.responders.size(), 2ULL);

    // Check primary responder stats (10, 20, 30 ms -> best=10, avg=20, worst=30, stddev=10, jitter=10)
    const auto& ra = snap.responders[0];
    EXPECT_EQ(ra.address, ip_a);
    EXPECT_NEAR(ra.best_rtt_ms, 10.0, 0.001);
    EXPECT_NEAR(ra.avg_rtt_ms, 20.0, 0.001);
    EXPECT_NEAR(ra.worst_rtt_ms, 30.0, 0.001);
    EXPECT_NEAR(ra.last_rtt_ms, 30.0, 0.001);
    EXPECT_NEAR(ra.stddev_rtt_ms, 10.0, 0.001);
    EXPECT_NEAR(ra.jitter_ms, 10.0, 0.001);

    // Check ECMP responder B
    const auto& rb = snap.responders[1];
    EXPECT_EQ(rb.address, ip_b);
    EXPECT_NEAR(rb.best_rtt_ms, 15.0, 0.001);
    EXPECT_NEAR(rb.avg_rtt_ms, 20.0, 0.001);
    EXPECT_NEAR(rb.worst_rtt_ms, 25.0, 0.001);

    // Rolling sparkline history clamped to 5 samples
    EXPECT_EQ(snap.rtt_history.size(), 5ULL);
    EXPECT_NEAR(snap.rtt_history.front(), 10.0, 0.001);
    EXPECT_NEAR(snap.rtt_history.back(), 25.0, 0.001);

    // TraceStatistics should not emit empty unprobed rows on initial load or after reset
    TraceStatistics stats(30, 60);
    EXPECT_TRUE(stats.snapshot().hops.empty());
    stats.record_probe(ProbeResult{1, true, false, ip_a, 5.0, "OK"});
    EXPECT_EQ(stats.snapshot().hops.size(), 2ULL);
    stats.reset_stats();
    EXPECT_TRUE(stats.snapshot().hops.empty());
}

void test_cli_parser() {
    using namespace winmtr;

    auto r1 = parse_cli_args({"-6", "-P", "tcp", "--port", "443", "-r", "-c", "15", "--json", "-i", "0.5", "-s", "128", "-m", "20", "example.com"});
    EXPECT_TRUE(r1.ok);
    EXPECT_EQ(r1.options.trace.family, AddressFamily::IPv6);
    EXPECT_EQ(r1.options.trace.protocol, ProbeProtocol::TCP);
    EXPECT_EQ(r1.options.trace.dest_port, 443);
    EXPECT_TRUE(r1.options.report_mode);
    EXPECT_EQ(r1.options.trace.max_cycles, 15);
    EXPECT_EQ(r1.options.export_format, ExportFormat::Json);
    EXPECT_NEAR(r1.options.trace.interval_sec, 0.5, 0.001);
    EXPECT_EQ(r1.options.trace.ping_size, 128);
    EXPECT_EQ(r1.options.trace.max_hops, 20);
    EXPECT_EQ(r1.options.trace.target, std::string("example.com"));

    // Bounds safety regressions (legacy WinMTR overflowed stack on -s 90000)
    auto r_bad_size = parse_cli_args({"-s", "90000", "example.com"});
    EXPECT_TRUE(!r_bad_size.ok);

    auto r_bad_proto = parse_cli_args({"-P", "sctp", "example.com"});
    EXPECT_TRUE(!r_bad_proto.ok);

    auto r_missing = parse_cli_args({"-i"});
    EXPECT_TRUE(!r_missing.ok);

    // Empty & edge-case command line splitting (regression for cmd[size-1] OOB read)
    auto empty_args = split_command_line("   ");
    EXPECT_TRUE(empty_args.empty());
    auto r_empty = parse_cli_args(empty_args);
    EXPECT_TRUE(r_empty.ok);
    EXPECT_TRUE(r_empty.options.trace.target.empty());
}

void test_cymru_asn() {
    using namespace winmtr;

    auto ip4 = *IpAddress::parse("8.8.8.8");
    EXPECT_EQ(build_cymru_asn_query(ip4), std::string("8.8.8.8.origin.asn.cymru.com"));

    auto ip4_rev = *IpAddress::parse("1.2.3.4");
    EXPECT_EQ(build_cymru_asn_query(ip4_rev), std::string("4.3.2.1.origin.asn.cymru.com"));

    // Private IPs should return empty query
    auto priv = *IpAddress::parse("192.168.1.1");
    EXPECT_TRUE(build_cymru_asn_query(priv).empty());

    auto ip6 = *IpAddress::parse("2001:4860:4860::8888");
    std::string q6 = build_cymru_asn_query(ip6);
    EXPECT_TRUE(q6.find("origin6.asn.cymru.com") != std::string::npos);

    auto parsed = parse_cymru_txt_record("15169 | 8.8.8.0/24 | US | arin | 1992-12-01");
    EXPECT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->asn, std::string("AS15169"));
    EXPECT_EQ(parsed->org, std::string("US / arin"));
}

void test_exporters() {
    using namespace winmtr;

    TraceSnapshot snap;
    snap.target = "test<script>.example";
    snap.resolved_target = *IpAddress::parse("2001:db8::1");
    snap.active_family = AddressFamily::IPv6;
    snap.protocol = ProbeProtocol::ICMP;
    snap.ping_size = 64;

    HopSnapshot h1;
    h1.ttl = 1;
    h1.total_sent = 10;
    h1.total_received = 9;
    h1.rtt_history = { 1.2, 1.5, -1.0, 2.0 };
    ResponderStats r1;
    r1.address = *IpAddress::parse("2001:db8::1");
    r1.hostname = "router<b>.local";
    r1.asn = "AS64512";
    r1.sent = 10;
    r1.received = 9;
    r1.best_rtt_ms = 1.2;
    r1.avg_rtt_ms = 1.5;
    r1.worst_rtt_ms = 2.0;
    r1.last_rtt_ms = 2.0;
    r1.jitter_ms = 0.4;
    r1.stddev_rtt_ms = 0.3;
    h1.responders.push_back(r1);
    snap.hops.push_back(h1);

    std::string json = export_json(snap, true);
    EXPECT_TRUE(json.find("\"report\"") != std::string::npos);
    EXPECT_TRUE(json.find("\"hubs\"") != std::string::npos);
    EXPECT_TRUE(json.find("2001:db8::1") != std::string::npos);
    EXPECT_TRUE(json.find("AS64512") != std::string::npos);

    std::string html = export_html(snap);
    EXPECT_TRUE(html.find("<script>") == std::string::npos);
    EXPECT_TRUE(html.find("&lt;script&gt;") != std::string::npos);
    EXPECT_TRUE(html.find("<svg ") != std::string::npos);

    std::string csv = export_csv(snap);
    EXPECT_TRUE(csv.find("hop,responder_idx,ip,hostname") != std::string::npos);
    EXPECT_TRUE(csv.find("AS64512") != std::string::npos);

    std::string md = export_markdown(snap);
    EXPECT_TRUE(md.find("| Hop | Host | ASN |") != std::string::npos);

    std::string prom = export_prometheus(snap);
    EXPECT_TRUE(prom.find("winmtr_hop_loss_percent{") != std::string::npos);
    EXPECT_TRUE(prom.find("winmtr_hop_jitter_ms{") != std::string::npos);

    std::string ndjson = export_ndjson_line(snap);
    EXPECT_TRUE(ndjson.back() == '\n');
    EXPECT_EQ(ndjson.find('\n'), ndjson.size() - 1);
}

void test_config_store() {
    using namespace winmtr;

    AppConfig cfg;
    cfg.interval_sec = 0.5;
    cfg.ping_size = 128;
    cfg.max_hops = 24;
    cfg.theme = ThemeMode::Dark;
    cfg.family = AddressFamily::IPv6;
    cfg.protocol = ProbeProtocol::TCP;
    cfg.max_lru = 2;
    cfg.add_history("one.example");
    cfg.add_history("two.example");
    cfg.add_history("three.example");
    EXPECT_EQ(cfg.history.size(), 2ULL);
    EXPECT_EQ(cfg.history[0], std::string("three.example"));
    EXPECT_EQ(cfg.history[1], std::string("two.example"));

    std::string serialized = ConfigStore::serialize_json(cfg);
    AppConfig loaded;
    EXPECT_TRUE(ConfigStore::deserialize_json(serialized, loaded));
    EXPECT_NEAR(loaded.interval_sec, 0.5, 0.001);
    EXPECT_EQ(loaded.ping_size, 128);
    EXPECT_EQ(loaded.max_hops, 24);
    EXPECT_EQ(loaded.theme, ThemeMode::Dark);
    EXPECT_EQ(loaded.family, AddressFamily::IPv6);
    EXPECT_EQ(loaded.protocol, ProbeProtocol::TCP);
    EXPECT_EQ(loaded.history.size(), 2ULL);
}

class MockProber final : public winmtr::IProber {
public:
    std::atomic<int> call_count{0};

    winmtr::ProbeResult probe(const winmtr::IpAddress& target, int ttl, const winmtr::TraceConfig&) override {
        int c = ++call_count;
        winmtr::ProbeResult r;
        r.ttl = ttl;
        if (ttl == 1) {
            r.received = true;
            r.responder = *winmtr::IpAddress::parse("10.0.0.1");
            r.rtt_ms = 1.0;
        } else if (ttl == 2) {
            r.received = true;
            // Alternate between two ECMP routers
            r.responder = (c % 2 == 0)
                ? *winmtr::IpAddress::parse("198.51.100.10")
                : *winmtr::IpAddress::parse("198.51.100.11");
            r.rtt_ms = 5.0;
        } else if (ttl == 3) {
            r.received = true;
            r.reached_destination = true;
            r.responder = target;
            r.rtt_ms = 12.0;
        }
        return r;
    }
};

void test_trace_engine_and_http_api() {
    using namespace winmtr;

    auto mock = std::make_unique<MockProber>();
    TraceEngine engine(std::move(mock));

    TraceConfig cfg;
    cfg.target = "203.0.113.50";
    cfg.interval_sec = 0.1;
    cfg.max_hops = 10;
    cfg.max_cycles = 3;
    cfg.resolve_dns = false;
    cfg.lookup_asn = false;

    std::atomic<int> updates{0};
    engine.set_update_callback([&updates](const TraceSnapshot&) { ++updates; });

    auto dst = *IpAddress::parse("203.0.113.50");
    EXPECT_TRUE(engine.start_resolved(cfg, dst));
    engine.wait();

    auto snap = engine.snapshot();
    // Should converge to 3 hops (destination at TTL 3)
    EXPECT_EQ(snap.hops.size(), 3ULL);
    EXPECT_EQ(snap.hops[0].total_received, 3ULL);
    EXPECT_EQ(snap.hops[2].responders[0].address, dst);
    EXPECT_TRUE(updates.load() >= 3);

    // Test LocalHttpApiServer on an ephemeral high port
    LocalHttpApiServer server;
    constexpr int kTestPort = 19847;
    if (server.start(kTestPort, [&snap]() { return snap; })) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        auto fetch = [](int port, const std::string& path) -> std::string {
            int fd = static_cast<int>(::socket(AF_INET, SOCK_STREAM, 0));
            if (fd < 0) return {};
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(static_cast<uint16_t>(port));
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
#ifdef _WIN32
                closesocket(fd);
#else
                ::close(fd);
#endif
                return {};
            }
            std::string req = "GET " + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n";
            ::send(fd, req.data(), static_cast<int>(req.size()), 0);
            std::string resp;
            char buf[1024];
            int n = 0;
            while ((n = static_cast<int>(::recv(fd, buf, sizeof(buf), 0))) > 0) {
                resp.append(buf, static_cast<size_t>(n));
            }
#ifdef _WIN32
            closesocket(fd);
#else
            ::close(fd);
#endif
            return resp;
        };

        std::string health = fetch(kTestPort, "/health");
        EXPECT_TRUE(health.find("200 OK") != std::string::npos);
        EXPECT_TRUE(health.find("\"status\":\"ok\"") != std::string::npos);

        std::string api_json = fetch(kTestPort, "/api/v1/snapshot");
        EXPECT_TRUE(api_json.find("203.0.113.50") != std::string::npos);

        std::string metrics = fetch(kTestPort, "/metrics");
        EXPECT_TRUE(metrics.find("winmtr_hop_loss_percent") != std::string::npos);

        server.stop();
    }
}

class SlowProber final : public winmtr::IProber {
public:
    winmtr::ProbeResult probe(const winmtr::IpAddress& target, int ttl, const winmtr::TraceConfig&) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        winmtr::ProbeResult r;
        r.ttl = ttl;
        r.received = true;
        r.reached_destination = true;
        r.responder = target;
        r.rtt_ms = 1500.0;
        return r;
    }
};

void test_trace_engine_immediate_stop() {
    using namespace winmtr;

    auto slow = std::make_unique<SlowProber>();
    TraceEngine engine(std::move(slow));

    TraceConfig cfg;
    cfg.target = "203.0.113.51";
    cfg.interval_sec = 1.0;
    cfg.max_hops = 5;
    cfg.resolve_dns = false;
    cfg.lookup_asn = false;

    auto dst = *IpAddress::parse("203.0.113.51");
    EXPECT_TRUE(engine.start_resolved(cfg, dst));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));

    auto t0 = std::chrono::steady_clock::now();
    engine.stop();
    auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - t0).count();

    EXPECT_TRUE(!engine.is_running());
    EXPECT_TRUE(elapsed_ms < 200);
}

} // namespace

int main() {
#ifdef _WIN32
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif

    test_ip_address();
    test_stats_and_ecmp();
    test_cli_parser();
    test_cymru_asn();
    test_exporters();
    test_config_store();
    test_trace_engine_and_http_api();
    test_trace_engine_immediate_stop();

#ifdef _WIN32
    WSACleanup();
#endif

    std::cout << "WinMTR2 Tests: " << g_passed << " passed, " << g_failed << " failed.\n";
    return (g_failed == 0) ? 0 : 1;
}
