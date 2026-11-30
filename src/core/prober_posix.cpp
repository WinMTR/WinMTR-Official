#include "prober.hpp"
#include "ip_address.hpp"

#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace winmtr {

namespace {

class PosixProber final : public IProber {
public:
    ProbeResult probe(const IpAddress& target, int ttl, const TraceConfig& cfg) override {
        ProbeResult out;
        out.ttl = ttl;

        int af = target.is_v6() ? AF_INET6 : AF_INET;
        int sock = ::socket(af, SOCK_STREAM, IPPROTO_TCP);
        if (sock < 0) {
            out.status_message = "socket() failed";
            return out;
        }

        if (target.is_v6()) {
            ::setsockopt(sock, IPPROTO_IPV6, IPV6_UNICAST_HOPS, &ttl, sizeof(ttl));
        } else {
            ::setsockopt(sock, IPPROTO_IP, IP_TTL, &ttl, sizeof(ttl));
        }

        int flags = ::fcntl(sock, F_GETFL, 0);
        ::fcntl(sock, F_SETFL, flags | O_NONBLOCK);

        sockaddr_storage ss{};
        int ss_len = 0;
        ip_to_sockaddr(target, cfg.dest_port, ss, ss_len);

        auto t0 = std::chrono::steady_clock::now();
        int rc = ::connect(sock, reinterpret_cast<const sockaddr*>(&ss), static_cast<socklen_t>(ss_len));
        if (rc < 0 && errno == EINPROGRESS) {
            pollfd pfd{};
            pfd.fd = sock;
            pfd.events = POLLOUT;
            int prc = ::poll(&pfd, 1, cfg.timeout_ms);
            auto t1 = std::chrono::steady_clock::now();
            if (prc > 0) {
                int so_err = 0;
                socklen_t len = sizeof(so_err);
                ::getsockopt(sock, SOL_SOCKET, SO_ERROR, &so_err, &len);
                if (so_err == 0 || so_err == ECONNREFUSED) {
                    out.received = true;
                    out.reached_destination = true;
                    out.responder = target;
                    out.rtt_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
                    out.status_message = (so_err == 0) ? "TCP SYN-ACK" : "TCP RST";
                } else {
                    out.status_message = "Probe error";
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
            out.status_message = "Connect failed";
        }

        ::close(sock);
        return out;
    }
};

} // namespace

std::unique_ptr<IProber> create_platform_prober() {
    return std::make_unique<PosixProber>();
}

} // namespace winmtr
