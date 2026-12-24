// engine/include/net/lag_compensation.h
// Server-side rewind of animated hitboxes for shot validation (M6-05).
//
// After every tick the server records each living player's posed humanoid
// capsules. A shot names the (fractional) tick the shooter was rendering
// other players at; the server interpolates every target's capsules to that
// moment, finds the nearest hit, and lets the static world occlude it. The
// window is bounded: the match clamps a claimed view into
// [now - window, now] before tracing, so lying about the view time buys no
// more rewind than an honest high-latency client gets, and a claim from the
// future cannot see ahead. Rewinding never touches live state.
#pragma once

#include "gameplay/humanoid.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <vector>

namespace ge::net
{

struct RecordedHitboxes {
    std::uint32_t player = 0;
    std::uint8_t team = 0;
    gameplay::HumanoidHitboxes hitboxes{};
};

struct RewindHit {
    std::uint32_t player = 0;
    gameplay::HitRegion region = gameplay::HitRegion::Chest;
    float distance = 0.0f;
    glm::vec3 point{0.0f};
};

class LagCompensationHistory
{
public:
    // `windowSeconds` is the furthest back a shot may rewind (at most 0.25 s).
    LagCompensationHistory(unsigned tickRate, double windowSeconds = 0.2);

    // Records the state after `tick`. Ticks must increase; a repeated or older
    // tick is ignored.
    void record(std::uint32_t tick, std::vector<RecordedHitboxes> frame);
    void clear();

    // True when a view at `viewTick` (fractional) may be rewound to from `now`.
    bool accepts(double viewTick, std::uint32_t now) const noexcept;

    // Closest capsule hit along a normalized ray at the rewound moment,
    // skipping `shooter` and any player `skip` returns true for (teammates).
    // `occluder` returns the distance to the first static-world hit (or a
    // value >= maxDistance when clear); a capsule behind it is not hit.
    std::optional<RewindHit>
    trace(double viewTick, std::uint32_t now, const glm::vec3& origin, const glm::vec3& direction,
          float maxDistance, std::uint32_t shooter,
          const std::function<bool(const RecordedHitboxes&)>& skip,
          const std::function<float(const glm::vec3&, const glm::vec3&, float)>& occluder) const;

    // The interpolated capsules of one player at `viewTick`, for tests and the
    // debug overlay.
    std::optional<gameplay::HumanoidHitboxes> rewind(std::uint32_t player, double viewTick) const;

    std::size_t frames() const noexcept
    {
        return m_frames.size();
    }
    unsigned windowTicks() const noexcept
    {
        return m_windowTicks;
    }

private:
    struct Frame {
        std::uint32_t tick = 0;
        std::vector<RecordedHitboxes> players;
    };
    const Frame* frame(std::uint32_t tick) const;

    unsigned m_windowTicks = 13;
    std::deque<Frame> m_frames;
};

} // namespace ge::net
