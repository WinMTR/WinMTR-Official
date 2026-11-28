#pragma once

#include "types.hpp"

#include <cstring>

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
#endif

namespace winmtr {

IpAddress ip_from_sockaddr(const sockaddr* sa);
bool ip_to_sockaddr(const IpAddress& ip, uint16_t port, sockaddr_storage& out, int& out_len);

} // namespace winmtr
