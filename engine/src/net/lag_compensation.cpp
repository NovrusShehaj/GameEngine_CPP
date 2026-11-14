// engine/src/net/lag_compensation.cpp
// Server-side hitbox rewind (M6-05).
#include "net/lag_compensation.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace ge::net
{

LagCompensationHistory::LagCompensationHistory(unsigned tickRate, double windowSeconds)
{
    if (tickRate == 0 || !std::isfinite(windowSeconds) || windowSeconds <= 0.0 ||
        windowSeconds > 0.25) {
        throw std::invalid_argument("invalid rewind window");
    }
    m_windowTicks = static_cast<unsigned>(std::ceil(windowSeconds * tickRate));
}

void LagCompensationHistory::record(std::uint32_t tick, std::vector<RecordedHitboxes> players)
{
    if (!m_frames.empty() && tick <= m_frames.back().tick) {
        return;
    }
    std::sort(
        players.begin(), players.end(),
        [](const RecordedHitboxes& a, const RecordedHitboxes& b) { return a.player < b.player; });
    m_frames.push_back({tick, std::move(players)});
    // One extra frame so the oldest accepted view still has a frame below it.
    while (m_frames.size() > m_windowTicks + 2) {
        m_frames.pop_front();
    }
}

void LagCompensationHistory::clear()
{
    m_frames.clear();
}

bool LagCompensationHistory::accepts(double viewTick, std::uint32_t now) const noexcept
{
    if (!std::isfinite(viewTick) || viewTick < 0.0 || viewTick > static_cast<double>(now)) {
        return false;
    }
    return static_cast<double>(now) - viewTick <= static_cast<double>(m_windowTicks);
}

const LagCompensationHistory::Frame* LagCompensationHistory::frame(std::uint32_t tick) const
{
    const auto it = std::lower_bound(m_frames.begin(), m_frames.end(), tick,
                                     [](const Frame& f, std::uint32_t t) { return f.tick < t; });
    return it != m_frames.end() && it->tick == tick ? &*it : nullptr;
}

namespace
{

const RecordedHitboxes* find(const std::vector<RecordedHitboxes>& players, std::uint32_t id)
{
    const auto it =
        std::lower_bound(players.begin(), players.end(), id,
                         [](const RecordedHitboxes& r, std::uint32_t v) { return r.player < v; });
    return it != players.end() && it->player == id ? &*it : nullptr;
}

gameplay::HumanoidHitboxes lerp(const gameplay::HumanoidHitboxes& a,
                                const gameplay::HumanoidHitboxes& b, float t)
{
    gameplay::HumanoidHitboxes out = a;
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i].a = glm::mix(a[i].a, b[i].a, t);
        out[i].b = glm::mix(a[i].b, b[i].b, t);
    }
    return out;
}

} // namespace

std::optional<gameplay::HumanoidHitboxes> LagCompensationHistory::rewind(std::uint32_t player,
                                                                         double viewTick) const
{
    if (!std::isfinite(viewTick) || viewTick < 0.0) {
        return std::nullopt;
    }
    const auto base = static_cast<std::uint32_t>(std::floor(viewTick));
    const float t = static_cast<float>(viewTick - static_cast<double>(base));
    const Frame* f0 = frame(base);
    if (f0 == nullptr) {
        return std::nullopt;
    }
    const RecordedHitboxes* r0 = find(f0->players, player);
    if (r0 == nullptr) {
        return std::nullopt;
    }
    const Frame* f1 = t > 0.0f ? frame(base + 1) : nullptr;
    const RecordedHitboxes* r1 = f1 != nullptr ? find(f1->players, player) : nullptr;
    return r1 != nullptr ? lerp(r0->hitboxes, r1->hitboxes, t) : r0->hitboxes;
}

std::optional<RewindHit> LagCompensationHistory::trace(
    double viewTick, std::uint32_t now, const glm::vec3& origin, const glm::vec3& direction,
    float maxDistance, std::uint32_t shooter,
    const std::function<bool(const RecordedHitboxes&)>& skip,
    const std::function<float(const glm::vec3&, const glm::vec3&, float)>& occluder) const
{
    if (!accepts(viewTick, now) || !std::isfinite(maxDistance) || maxDistance <= 0.0f) {
        return std::nullopt;
    }
    const auto base = static_cast<std::uint32_t>(std::floor(viewTick));
    const float t = static_cast<float>(viewTick - static_cast<double>(base));
    const Frame* f0 = frame(base);
    if (f0 == nullptr) {
        return std::nullopt;
    }
    const Frame* f1 = t > 0.0f ? frame(base + 1) : nullptr;

    std::optional<RewindHit> best;
    for (const RecordedHitboxes& r0 : f0->players) {
        if (r0.player == shooter || (skip && skip(r0))) {
            continue;
        }
        const RecordedHitboxes* r1 = f1 != nullptr ? find(f1->players, r0.player) : nullptr;
        const gameplay::HumanoidHitboxes boxes =
            r1 != nullptr ? lerp(r0.hitboxes, r1->hitboxes, t) : r0.hitboxes;
        for (const gameplay::HitCapsule& capsule : boxes) {
            const float limit = best ? best->distance : maxDistance;
            if (const auto d = gameplay::rayCapsule(origin, direction, capsule, limit)) {
                if (!best || *d < best->distance) {
                    best = RewindHit{r0.player, capsule.region, *d, origin + direction * *d};
                }
            }
        }
    }
    if (best && occluder) {
        const float wall = occluder(origin, direction, best->distance);
        if (wall < best->distance) {
            return std::nullopt;
        }
    }
    return best;
}

} // namespace ge::net
