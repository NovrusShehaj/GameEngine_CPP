// engine/src/net/simulation.cpp
// Clock sync, adaptive interpolation delay and rate limiting.
#include "net/simulation.h"

#include <algorithm>
#include <stdexcept>

namespace ge::net
{

bool ClockSync::sample(double sent, double server, double received)
{
    if (!std::isfinite(sent) || !std::isfinite(server) || !std::isfinite(received) ||
        received < sent || received - sent > 2.0) {
        return false;
    }
    const double rtt = received - sent;
    const double offset = server - (sent + received) * 0.5;
    if (!m_initialized) {
        m_rtt = rtt;
        m_offset = offset;
        m_initialized = true;
    } else {
        const double weight = rtt <= m_rtt ? 0.25 : 0.02;
        m_offset += (offset - m_offset) * weight;
        m_rtt += (rtt - m_rtt) * 0.1;
    }
    return true;
}

double ClockSync::serverTime(double local) const
{
    return local + m_offset;
}

AdaptiveDelay::AdaptiveDelay(double minimum, double maximum)
    : m_min(minimum), m_max(maximum), m_delay(minimum)
{
    if (!std::isfinite(minimum) || !std::isfinite(maximum) || minimum <= 0.0 || maximum < minimum) {
        throw std::invalid_argument("invalid interpolation delay bounds");
    }
}

bool AdaptiveDelay::observe(double serverTime, double arrival)
{
    if (!std::isfinite(serverTime) || !std::isfinite(arrival) ||
        (m_lastServer >= 0.0 && (serverTime <= m_lastServer || arrival < m_lastArrival))) {
        return false;
    }
    if (m_lastServer >= 0.0) {
        const double interval = serverTime - m_lastServer;
        const double deviation = std::abs((arrival - m_lastArrival) - interval);
        m_jitter += (deviation - m_jitter) * 0.125;
        m_delay = std::clamp(2.0 * interval + 4.0 * m_jitter, m_min, m_max);
    }
    m_lastServer = serverTime;
    m_lastArrival = arrival;
    return true;
}

TokenBucket::TokenBucket(double rate, double burst)
    : m_rate(rate), m_capacity(burst), m_tokens(burst)
{
    if (!std::isfinite(rate) || !std::isfinite(burst) || rate <= 0.0 || burst <= 0.0) {
        throw std::invalid_argument("invalid rate limit");
    }
}

bool TokenBucket::take(double now, double amount)
{
    if (!std::isfinite(now) || !std::isfinite(amount) || amount <= 0.0 || now < m_last) {
        return false;
    }
    m_tokens = std::min(m_capacity, m_tokens + (now - m_last) * m_rate);
    m_last = now;
    if (m_tokens < amount) {
        return false;
    }
    m_tokens -= amount;
    return true;
}

} // namespace ge::net
