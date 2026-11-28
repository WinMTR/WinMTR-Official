#pragma once

#include "types.hpp"

#include <memory>

namespace winmtr {

class IProber {
public:
    virtual ~IProber() = default;
    virtual ProbeResult probe(const IpAddress& target, int ttl, const TraceConfig& cfg) = 0;
};

std::unique_ptr<IProber> create_platform_prober();

} // namespace winmtr
