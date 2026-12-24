// engine/include/net/simulation.h
// Client timing: clock synchronization, adaptive interpolation, and the token
// bucket the server rate-limits with (M6-04, M6-06).
#pragma once

#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>

namespace ge::net
{

// Estimates the server clock from round trips. Samples with a round trip no
// worse than the best seen move the offset quickly; worse ones barely do, so
// one delayed reply cannot yank the clock.
class ClockSync
{
public:
    bool sample(double sent, double server, double received);
    double serverTime(double local) const;
    double rtt() const noexcept
    {
        return m_rtt;
    }
    bool initialized() const noexcept
    {
        return m_initialized;
    }

private:
    bool m_initialized = false;
    double m_offset = 0.0;
    double m_rtt = 0.0;
};

// Tracks snapshot arrival jitter and recommends how far behind the newest
// snapshot to render remote entities: two snapshot intervals plus four times
// the smoothed jitter, clamped. Network-agnostic, so it is unit testable.
class AdaptiveDelay
{
public:
    explicit AdaptiveDelay(double minimum = 0.03, double maximum = 0.25);
    // `serverTime` of the snapshot and the local time it arrived.
    bool observe(double serverTime, double arrival);
    double delay() const noexcept
    {
        return m_delay;
    }
    double jitter() const noexcept
    {
        return m_jitter;
    }

private:
    double m_min, m_max;
    double m_delay;
    double m_jitter = 0.0;
    double m_lastServer = -1.0;
    double m_lastArrival = -1.0;
};

// Time-ordered states of one remote entity, sampled between the two that
// bracket the render time. Never extrapolates: past the newest state it holds,
// so a remote player can never be drawn through a wall it did not walk into.
template <typename State>
class InterpolationBuffer
{
public:
    using Lerp = std::function<State(const State&, const State&, float)>;

    explicit InterpolationBuffer(Lerp lerp, std::size_t capacity = 64)
        : m_lerp(std::move(lerp)), m_capacity(capacity)
    {
    }

    bool push(double time, const State& state)
    {
        if (!std::isfinite(time) || (!m_frames.empty() && time <= m_frames.back().time)) {
            return false;
        }
        m_frames.push_back({time, state});
        while (m_frames.size() > m_capacity) {
            m_frames.pop_front();
        }
        return true;
    }

    std::optional<State> sample(double time) const
    {
        if (m_frames.empty() || !std::isfinite(time)) {
            return std::nullopt;
        }
        if (time <= m_frames.front().time) {
            return m_frames.front().state;
        }
        for (std::size_t i = 1; i < m_frames.size(); ++i) {
            if (time <= m_frames[i].time) {
                const Frame& a = m_frames[i - 1];
                const Frame& b = m_frames[i];
                const float t = static_cast<float>((time - a.time) / (b.time - a.time));
                return m_lerp(a.state, b.state, t);
            }
        }
        return m_frames.back().state;
    }

    void clear()
    {
        m_frames.clear();
    }
    std::size_t size() const noexcept
    {
        return m_frames.size();
    }
    std::optional<double> newestTime() const
    {
        if (m_frames.empty()) {
            return std::nullopt;
        }
        return m_frames.back().time;
    }

private:
    struct Frame {
        double time;
        State state;
    };
    Lerp m_lerp;
    std::size_t m_capacity;
    std::deque<Frame> m_frames;
};

class TokenBucket
{
public:
    TokenBucket(double perSecond, double burst);
    bool take(double now, double amount = 1.0);
    double tokens() const noexcept
    {
        return m_tokens;
    }

private:
    double m_rate, m_capacity, m_tokens, m_last = 0.0;
};

} // namespace ge::net
