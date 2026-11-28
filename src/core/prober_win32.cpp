#include "prober.hpp"
#include "ip_address.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>

namespace winmtr {

namespace {

std::string icmp_status_to_string(ULONG status) {
    switch (status) {
        case IP_SUCCESS:               return "OK";
        case IP_TTL_EXPIRED_TRANSIT:   return "TTL expired in transit";
        case IP_REQ_TIMED_OUT:         return "Request timed out";
        case IP_DEST_NET_UNREACHABLE:  return "Destination network unreachable";
        case IP_DEST_HOST_UNREACHABLE: return "Destination host unreachable";
        case IP_DEST_PROT_UNREACHABLE: return "Destination protocol unreachable";
        case IP_DEST_PORT_UNREACHABLE: return "Destination port unreachable";
        case IP_PACKET_TOO_BIG:        return "Packet too big";
        case IP_BAD_ROUTE:             return "Bad route";
        case IP_TTL_EXPIRED_REASSEM:   return "TTL expired during reassembly";
        case IP_PARAM_PROBLEM:         return "Parameter problem";
        case IP_BUF_TOO_SMALL:         return "Reply buffer too small";
        case IP_NO_RESOURCES:          return "Insufficient IP resources";
        case IP_BAD_DESTINATION:       return "Bad destination";
        default:                       return "ICMP error (" + std::to_string(status) + ")";
    }
}

class Win32Prober final : public IProber {
public:
    Win32Prober() {
        h_icmp4_ = IcmpCreateFile();
        h_icmp6_ = Icmp6CreateFile();
    }

    ~Win32Prober() override {
        if (h_icmp4_ != INVALID_HANDLE_VALUE) {
            IcmpCloseHandle(h_icmp4_);
        }
        if (h_icmp6_ != INVALID_HANDLE_VALUE) {
            IcmpCloseHandle(h_icmp6_);
        }
    }

    ProbeResult probe(const IpAddress& target, int ttl, const TraceConfig& cfg) override {
        if (cfg.protocol == ProbeProtocol::TCP) {
            return probe_tcp(target, ttl, cfg);
        }
        if (cfg.protocol == ProbeProtocol::UDP) {
            return probe_udp(target, ttl, cfg);
        }
        if (target.is_v6()) {
            return probe_icmp6(target, ttl, cfg);
        }
        return probe_icmp4(target, ttl, cfg);
    }

private:
    HANDLE h_icmp4_ = INVALID_HANDLE_VALUE;
    HANDLE h_icmp6_ = INVALID_HANDLE_VALUE;

    ProbeResult probe_icmp4(const IpAddress& target, int ttl, const TraceConfig& cfg) {
        ProbeResult out;
        out.ttl = ttl;

        if (h_icmp4_ == INVALID_HANDLE_VALUE) {
            out.status_message = "IcmpCreateFile failed";
            return out;
        }

        const WORD payload_len = static_cast<WORD>(std::clamp(cfg.ping_size, 16, 65000));
        std::vector<uint8_t> send_buf(payload_len, 0x20);
        const DWORD reply_size = static_cast<DWORD>(sizeof(ICMP_ECHO_REPLY) + payload_len + 64);
        std::vector<uint8_t> reply_buf(reply_size, 0);

        IP_OPTION_INFORMATION ip_opt{};
        ip_opt.Ttl = static_cast<UCHAR>(std::clamp(ttl, 1, 255));
        ip_opt.Flags = IP_FLAG_DF;

        IPAddr dst_addr = 0;
        std::memcpy(&dst_addr, target.bytes, 4);

        HANDLE evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!evt) {
            out.status_message = "CreateEvent failed";
            return out;
        }

        auto t0 = std::chrono::steady_clock::now();
        DWORD ret = IcmpSendEcho2(
            h_icmp4_,
            evt,
            nullptr,
            nullptr,
            dst_addr,
            send_buf.data(),
            payload_len,
            &ip_opt,
            reply_buf.data(),
            reply_size,
            static_cast<DWORD>(cfg.timeout_ms));

        if (ret == 0 && GetLastError() == ERROR_IO_PENDING) {
            DWORD wait_rc = WaitForSingleObject(evt, static_cast<DWORD>(cfg.timeout_ms + 500));
            if (wait_rc == WAIT_OBJECT_0) {
                ret = IcmpParseReplies(reply_buf.data(), reply_size);
            } else {
                CloseHandle(evt);
                out.status_message = "Request timed out";
                return out;
            }
        }
        auto t1 = std::chrono::steady_clock::now();
        CloseHandle(evt);

        if (ret == 0) {
            out.status_message = icmp_status_to_string(GetLastError());
            return out;
        }

        const auto* reply = reinterpret_cast<const ICMP_ECHO_REPLY*>(reply_buf.data());
        double elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        // Use high-resolution steady_clock for sub-ms precision when OS RTT is 0 or close
        double rtt_ms = (reply->RoundTripTime == 0 && elapsed_ms < 2.0)
            ? elapsed_ms
            : static_cast<double>(reply->RoundTripTime);

        if (reply->Status == IP_SUCCESS || reply->Status == IP_TTL_EXPIRED_TRANSIT) {
            out.received = true;
            out.reached_destination = (reply->Status == IP_SUCCESS);
            out.rtt_ms = rtt_ms;
            out.responder.family = AddressFamily::IPv4;
            std::memcpy(out.responder.bytes, &reply->Address, 4);
            out.status_message = icmp_status_to_string(reply->Status);
        } else {
            out.status_message = icmp_status_to_string(reply->Status);
        }
        return out;
    }

    ProbeResult probe_icmp6(const IpAddress& target, int ttl, const TraceConfig& cfg) {
        ProbeResult out;
        out.ttl = ttl;

        if (h_icmp6_ == INVALID_HANDLE_VALUE) {
            out.status_message = "Icmp6CreateFile failed";
            return out;
        }

        const WORD payload_len = static_cast<WORD>(std::clamp(cfg.ping_size, 16, 65000));
        std::vector<uint8_t> send_buf(payload_len, 0x20);
        const DWORD reply_size = static_cast<DWORD>(sizeof(ICMPV6_ECHO_REPLY) + payload_len + 64);
        std::vector<uint8_t> reply_buf(reply_size, 0);

        IP_OPTION_INFORMATION ip_opt{};
        ip_opt.Ttl = static_cast<UCHAR>(std::clamp(ttl, 1, 255));

        sockaddr_in6 src_addr{};
        src_addr.sin6_family = AF_INET6;
        src_addr.sin6_addr = in6addr_any;

        sockaddr_in6 dst_addr{};
        dst_addr.sin6_family = AF_INET6;
        std::memcpy(&dst_addr.sin6_addr, target.bytes, 16);

        HANDLE evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!evt) {
            out.status_message = "CreateEvent failed";
            return out;
        }

        auto t0 = std::chrono::steady_clock::now();
        DWORD ret = Icmp6SendEcho2(
            h_icmp6_,
            evt,
            nullptr,
            nullptr,
            &src_addr,
            &dst_addr,
            send_buf.data(),
            payload_len,
            &ip_opt,
            reply_buf.data(),
            reply_size,
            static_cast<DWORD>(cfg.timeout_ms));

        if (ret == 0 && GetLastError() == ERROR_IO_PENDING) {
            DWORD wait_rc = WaitForSingleObject(evt, static_cast<DWORD>(cfg.timeout_ms + 500));
            if (wait_rc == WAIT_OBJECT_0) {
                ret = Icmp6ParseReplies(reply_buf.data(), reply_size);
            } else {
                CloseHandle(evt);
                out.status_message = "Request timed out";
                return out;
            }
        }
        auto t1 = std::chrono::steady_clock::now();
        CloseHandle(evt);

        if (ret == 0) {
            out.status_message = icmp_status_to_string(GetLastError());
            return out;
        }

        const auto* reply = reinterpret_cast<const ICMPV6_ECHO_REPLY*>(reply_buf.data());
        double elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        double rtt_ms = (reply->RoundTripTime == 0 && elapsed_ms < 2.0)
            ? elapsed_ms
            : static_cast<double>(reply->RoundTripTime);

        if (reply->Status == IP_SUCCESS || reply->Status == IP_TTL_EXPIRED_TRANSIT) {
            out.received = true;
            out.reached_destination = (reply->Status == IP_SUCCESS);
            out.rtt_ms = rtt_ms;
            out.responder.family = AddressFamily::IPv6;
            std::memcpy(out.responder.bytes, reply->Address.sin6_addr, 16);
            out.status_message = icmp_status_to_string(reply->Status);
        } else {
            out.status_message = icmp_status_to_string(reply->Status);
        }
        return out;
    }

    ProbeResult probe_tcp(const IpAddress& target, int ttl, const TraceConfig& cfg) {
        ProbeResult out;
        out.ttl = ttl;

        int af = target.is_v6() ? AF_INET6 : AF_INET;
        SOCKET sock = socket(af, SOCK_STREAM, IPPROTO_TCP);
        if (sock == INVALID_SOCKET) {
            out.status_message = "TCP socket creation failed";
            return out;
        }

        DWORD ttl_val = static_cast<DWORD>(ttl);
        if (target.is_v6()) {
            setsockopt(sock, IPPROTO_IPV6, IPV6_UNICAST_HOPS, reinterpret_cast<const char*>(&ttl_val), sizeof(ttl_val));
        } else {
            setsockopt(sock, IPPROTO_IP, IP_TTL, reinterpret_cast<const char*>(&ttl_val), sizeof(ttl_val));
        }

        u_long nonblock = 1;
        ioctlsocket(sock, FIONBIO, &nonblock);

        sockaddr_storage ss{};
        int ss_len = 0;
        ip_to_sockaddr(target, cfg.dest_port, ss, ss_len);

        auto t0 = std::chrono::steady_clock::now();
        int rc = connect(sock, reinterpret_cast<const sockaddr*>(&ss), ss_len);
        if (rc == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
            fd_set wfds, efds;
            FD_ZERO(&wfds);
            FD_ZERO(&efds);
            FD_SET(sock, &wfds);
            FD_SET(sock, &efds);

            timeval tv{};
            tv.tv_sec = cfg.timeout_ms / 1000;
            tv.tv_usec = (cfg.timeout_ms % 1000) * 1000;

            int sel = select(0, nullptr, &wfds, &efds, &tv);
            auto t1 = std::chrono::steady_clock::now();
            double rtt = std::chrono::duration<double, std::milli>(t1 - t0).count();

            if (sel > 0) {
                int so_err = 0;
                int opt_len = sizeof(so_err);
                getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_err), &opt_len);
                if (so_err == 0 || so_err == WSAECONNREFUSED) {
                    out.received = true;
                    out.reached_destination = true;
                    out.responder = target;
                    out.rtt_ms = rtt;
                    out.status_message = (so_err == 0) ? "TCP SYN-ACK" : "TCP RST";
                } else {
                    out.status_message = "TCP error (" + std::to_string(so_err) + ")";
                }
            } else {
                out.status_message = "Request timed out";
            }
        } else if (rc == 0) {
            auto t1 = std::chrono::steady_clock::now();
            out.received = true;
            out.reached_destination = true;
            out.responder = target;
            out.rtt_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            out.status_message = "TCP SYN-ACK";
        } else {
            out.status_message = "TCP connect error";
        }

        closesocket(sock);
        return out;
    }

    ProbeResult probe_udp(const IpAddress& target, int ttl, const TraceConfig& cfg) {
        // On Windows without raw socket admin privileges, use ICMP for intermediate TTLs
        // and fallback to UDP datagram probe to target port.
        ProbeResult icmp_res = target.is_v6()
            ? probe_icmp6(target, ttl, cfg)
            : probe_icmp4(target, ttl, cfg);
        if (icmp_res.received) {
            return icmp_res;
        }

        ProbeResult out;
        out.ttl = ttl;
        int af = target.is_v6() ? AF_INET6 : AF_INET;
        SOCKET sock = socket(af, SOCK_DGRAM, IPPROTO_UDP);
        if (sock == INVALID_SOCKET) {
            out.status_message = "UDP socket creation failed";
            return out;
        }

        DWORD ttl_val = static_cast<DWORD>(ttl);
        if (target.is_v6()) {
            setsockopt(sock, IPPROTO_IPV6, IPV6_UNICAST_HOPS, reinterpret_cast<const char*>(&ttl_val), sizeof(ttl_val));
        } else {
            setsockopt(sock, IPPROTO_IP, IP_TTL, reinterpret_cast<const char*>(&ttl_val), sizeof(ttl_val));
        }

        sockaddr_storage ss{};
        int ss_len = 0;
        ip_to_sockaddr(target, cfg.dest_port, ss, ss_len);
        std::vector<uint8_t> payload(static_cast<size_t>(std::clamp(cfg.ping_size, 16, 1400)), 0x42);

        sendto(sock, reinterpret_cast<const char*>(payload.data()), static_cast<int>(payload.size()),
               0, reinterpret_cast<const sockaddr*>(&ss), ss_len);
        closesocket(sock);
        out.status_message = "Request timed out";
        return out;
    }
};

} // namespace

std::unique_ptr<IProber> create_platform_prober() {
    return std::make_unique<Win32Prober>();
}

} // namespace winmtr
