// engine/src/net/connect_limiter.h
// Internal to the engine (and its tests): the CONNECT rate limiter behind
// makeEnetTransport().
#pragma once

#include "net/transport.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <unordered_map>

namespace ge::net
{

// M8-06: token buckets for CONNECT datagrams, by source address and overall.
class ConnectLimiter
{
public:
    explicit ConnectLimiter(const ConnectLimits& limits) : m_limits(limits)
    {
        m_global.tokens = limits.globalBurst;
    }

    // True when a connection request from `address` may proceed.
    bool admit(std::uint32_t address, double nowSeconds)
    {
        refill(m_global, nowSeconds, m_limits.globalRate, m_limits.globalBurst);
        auto it = m_sources.find(address);
        if (it == m_sources.end()) {
            if (m_sources.size() >= kMaxTrackedSources) {
                prune(nowSeconds);
            }
            if (m_sources.size() >= kMaxTrackedSources) {
                return false; // too many distinct sources at once: refuse new ones
            }
            it = m_sources.emplace(address, Bucket{m_limits.perAddressBurst, nowSeconds}).first;
        }
        Bucket& source = it->second;
        refill(source, nowSeconds, m_limits.perAddressRate, m_limits.perAddressBurst);
        if (source.tokens < 1.0 || m_global.tokens < 1.0) {
            return false;
        }
        source.tokens -= 1.0;
        m_global.tokens -= 1.0;
        return true;
    }

private:
    struct Bucket {
        double tokens = 0.0;
        double last = 0.0;
    };
    static constexpr std::size_t kMaxTrackedSources = 4096;

    static void refill(Bucket& b, double now, double rate, double burst)
    {
        if (now < b.last) {
            // The clock went back (ENet's 32-bit millisecond clock wraps after
            // 49.7 days). Refilling only once `now` passed the old time again
            // left an exhausted bucket refusing every connection until then.
            b.last = now;
            return;
        }
        b.tokens = std::min(burst, b.tokens + (now - b.last) * rate);
        b.last = now;
    }
    void prune(double now)
    {
        // A refilled bucket carries no state worth keeping.
        for (auto it = m_sources.begin(); it != m_sources.end();) {
            refill(it->second, now, m_limits.perAddressRate, m_limits.perAddressBurst);
            it =
                it->second.tokens >= m_limits.perAddressBurst ? m_sources.erase(it) : std::next(it);
        }
    }

    ConnectLimits m_limits;
    Bucket m_global;
    std::unordered_map<std::uint32_t, Bucket> m_sources;
};

} // namespace ge::net
