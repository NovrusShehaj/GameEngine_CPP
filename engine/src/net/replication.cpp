// engine/src/net/replication.cpp
// Schema-driven replication: quantization, bit-packed deltas, priority
// scheduling (M6-03).
#include "net/replication.h"

#include "wire.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <set>
#include <stdexcept>

namespace ge::net
{
namespace
{

// The low 16 bits of a lane, as Angle16 stores it (two's complement wrap).
std::int64_t wrap16(std::int64_t v) noexcept
{
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(v) & 0xFFFFu);
}

using scene::PropertyType;
using scene::PropertyValue;

unsigned lanesOf(PropertyType t)
{
    switch (t) {
    case PropertyType::Bool:
    case PropertyType::Int32:
    case PropertyType::UInt32:
    case PropertyType::Enum:
    case PropertyType::Float:
    case PropertyType::Double:
        return 1;
    case PropertyType::Vec2:
        return 2;
    case PropertyType::Vec3:
    case PropertyType::DVec3:
        return 3;
    case PropertyType::Vec4:
        return 4;
    default:
        return 0;
    }
}

bool codecFits(FieldCodec c, PropertyType t)
{
    switch (c) {
    case FieldCodec::Exact32:
        return t == PropertyType::Int32 || t == PropertyType::UInt32 || t == PropertyType::Float ||
               t == PropertyType::Vec2 || t == PropertyType::Vec3 || t == PropertyType::Vec4;
    case FieldCodec::Fixed:
        return t == PropertyType::Float || t == PropertyType::Double || t == PropertyType::Vec2 ||
               t == PropertyType::Vec3 || t == PropertyType::Vec4 || t == PropertyType::DVec3;
    case FieldCodec::Angle16:
        return t == PropertyType::Float;
    case FieldCodec::Integer:
        return t == PropertyType::Int32 || t == PropertyType::UInt32 || t == PropertyType::Enum ||
               t == PropertyType::Bool;
    case FieldCodec::Bool:
        return t == PropertyType::Bool;
    }
    return false;
}

bool isFloatType(PropertyType t)
{
    return t == PropertyType::Float || t == PropertyType::Vec2 || t == PropertyType::Vec3 ||
           t == PropertyType::Vec4;
}

std::int64_t quantize(const ReplicatedField& f, double v)
{
    switch (f.codec) {
    case FieldCodec::Fixed: {
        if (!std::isfinite(v)) {
            return 0;
        }
        const double q = std::round(v * f.scale);
        return static_cast<std::int64_t>(
            std::clamp(q, static_cast<double>(f.minLane), static_cast<double>(f.maxLane)));
    }
    case FieldCodec::Angle16: {
        if (!std::isfinite(v)) {
            return 0;
        }
        const double turns = v / (2.0 * std::numbers::pi);
        const double wrapped = turns - std::floor(turns);
        return wrap16(static_cast<std::int64_t>(std::llround(wrapped * 65536.0)));
    }
    default:
        return static_cast<std::int64_t>(v);
    }
}

std::int64_t floatLane(const ReplicatedField& f, float v)
{
    if (f.codec == FieldCodec::Exact32) {
        return static_cast<std::int64_t>(std::bit_cast<std::uint32_t>(v));
    }
    return quantize(f, static_cast<double>(v));
}

float laneFloat(const ReplicatedField& f, std::int64_t lane)
{
    switch (f.codec) {
    case FieldCodec::Exact32:
        return std::bit_cast<float>(static_cast<std::uint32_t>(lane));
    case FieldCodec::Fixed:
        return static_cast<float>(static_cast<double>(lane) / f.scale);
    case FieldCodec::Angle16:
        return static_cast<float>(static_cast<double>(lane) * (2.0 * std::numbers::pi / 65536.0));
    default:
        return static_cast<float>(lane);
    }
}

struct Fnv {
    std::uint64_t h = 1469598103934665603ULL;
    void bytes(const void* p, std::size_t n)
    {
        const auto* b = static_cast<const std::uint8_t*>(p);
        for (std::size_t i = 0; i < n; ++i) {
            h ^= b[i];
            h *= 1099511628211ULL;
        }
    }
    void str(std::string_view s)
    {
        const auto n = static_cast<std::uint32_t>(s.size());
        bytes(&n, 4);
        bytes(s.data(), s.size());
    }
    template <typename T>
    void pod(const T& v)
    {
        bytes(&v, sizeof(T));
    }
};

void writeFull(wire::BitWriter& w, const ReplicatedField& f, std::int64_t lane)
{
    switch (f.codec) {
    case FieldCodec::Exact32:
        w.put(static_cast<std::uint64_t>(lane) & 0xFFFFFFFFull, 32);
        break;
    case FieldCodec::Angle16:
        w.put(static_cast<std::uint64_t>(lane) & 0xFFFFu, 16);
        break;
    case FieldCodec::Bool:
        w.put(lane != 0 ? 1 : 0, 1);
        break;
    case FieldCodec::Fixed:
    case FieldCodec::Integer:
        w.zigzag(lane);
        break;
    }
}

std::int64_t readFull(wire::BitReader& r, const ReplicatedField& f)
{
    switch (f.codec) {
    case FieldCodec::Exact32:
        return static_cast<std::int64_t>(r.get(32));
    case FieldCodec::Angle16:
        return static_cast<std::int64_t>(r.get(16));
    case FieldCodec::Bool:
        return static_cast<std::int64_t>(r.get(1));
    case FieldCodec::Fixed:
    case FieldCodec::Integer:
        return r.zigzag();
    }
    return 0;
}

void writeDelta(wire::BitWriter& w, const ReplicatedField& f, std::int64_t now, std::int64_t old)
{
    switch (f.codec) {
    case FieldCodec::Exact32:
        w.varint((static_cast<std::uint64_t>(now) ^ static_cast<std::uint64_t>(old)) &
                 0xFFFFFFFFull);
        break;
    case FieldCodec::Angle16: {
        const std::int64_t d = wrap16(now - old + 32768) - 32768;
        w.zigzag(d);
        break;
    }
    case FieldCodec::Bool:
        w.put(now != 0 ? 1 : 0, 1);
        break;
    case FieldCodec::Fixed:
    case FieldCodec::Integer:
        w.zigzag(now - old);
        break;
    }
}

std::int64_t readDelta(wire::BitReader& r, const ReplicatedField& f, std::int64_t old)
{
    switch (f.codec) {
    case FieldCodec::Exact32: {
        const std::uint64_t x = r.varint();
        if (x > 0xFFFFFFFFull) {
            throw std::runtime_error("exact delta too wide");
        }
        return static_cast<std::int64_t>((static_cast<std::uint64_t>(old) ^ x) & 0xFFFFFFFFull);
    }
    case FieldCodec::Angle16: {
        const std::int64_t d = r.zigzag();
        if (d < -32768 || d > 32767) {
            throw std::runtime_error("angle delta out of range");
        }
        return wrap16(old + d);
    }
    case FieldCodec::Bool:
        return static_cast<std::int64_t>(r.get(1));
    case FieldCodec::Fixed:
    case FieldCodec::Integer:
        // Unsigned arithmetic: a hostile delta wraps instead of overflowing,
        // then fails the range validation.
        return static_cast<std::int64_t>(static_cast<std::uint64_t>(old) +
                                         static_cast<std::uint64_t>(r.zigzag()));
    }
    return old;
}

unsigned bitsFor(std::size_t n)
{
    return static_cast<unsigned>(n);
}

std::size_t varintBits(std::uint64_t v)
{
    std::size_t groups = 1;
    while (v >>= 4u) {
        ++groups;
    }
    return groups * 5u;
}

void append(wire::BitWriter& to, const wire::BitWriter& from)
{
    for (std::size_t i = 0; i < from.bits; ++i) {
        to.put((static_cast<unsigned>(from.bytes[i >> 3u]) >> (i & 7u)) & 1u, 1);
    }
}

} // namespace

// --- Schema ------------------------------------------------------------------

ReplicationSchema& ReplicationSchema::component(const scene::ComponentTypeInfo& type,
                                                Audience audience)
{
    if (m_components.size() >= 32) {
        throw std::invalid_argument("a schema holds at most 32 components");
    }
    ReplicatedComponent c;
    c.type = &type;
    c.audience = audience;
    c.firstLane = m_totalLanes;
    m_components.push_back(std::move(c));
    return *this;
}

ReplicationSchema& ReplicationSchema::field(std::string_view property, FieldCodec codec,
                                            double scale, std::int64_t minLane,
                                            std::int64_t maxLane)
{
    if (m_components.empty()) {
        throw std::logic_error("field() before component()");
    }
    ReplicatedComponent& c = m_components.back();
    const std::size_t index = c.type->propertyIndex(property);
    if (index >= c.type->properties.size()) {
        throw std::invalid_argument("unknown replicated property " + std::string(property));
    }
    const PropertyType t = c.type->properties[index].type;
    const unsigned lanes = lanesOf(t);
    if (lanes == 0 || !codecFits(codec, t) || !(scale > 0.0) || !std::isfinite(scale) ||
        minLane > maxLane || c.fields.size() >= 64) {
        throw std::invalid_argument("unsupported replicated field " + std::string(property));
    }
    ReplicatedField f;
    f.name = std::string(property);
    f.property = index;
    f.type = t;
    f.codec = codec;
    f.scale = scale;
    f.lanes = lanes;
    f.firstLane = c.lanes;
    if (codec == FieldCodec::Exact32) {
        f.minLane = 0;
        f.maxLane = 0xFFFFFFFFll;
    } else if (codec == FieldCodec::Angle16) {
        f.minLane = 0;
        f.maxLane = 0xFFFF;
    } else if (codec == FieldCodec::Bool || t == PropertyType::Bool) {
        f.minLane = 0;
        f.maxLane = 1;
    } else {
        f.minLane = minLane;
        f.maxLane = maxLane;
    }
    c.fields.push_back(std::move(f));
    c.lanes += lanes;
    m_totalLanes += lanes;
    return *this;
}

std::uint64_t ReplicationSchema::hash() const
{
    Fnv h;
    h.str("ge.replication.v1");
    for (const ReplicatedComponent& c : m_components) {
        h.str(c.type->name);
        h.pod(static_cast<std::uint8_t>(c.audience));
        h.pod(c.firstLane);
        for (const ReplicatedField& f : c.fields) {
            h.str(f.name);
            h.pod(static_cast<std::uint8_t>(f.codec));
            h.pod(f.scale);
            h.pod(f.minLane);
            h.pod(f.maxLane);
        }
    }
    return h.h;
}

void ReplicationSchema::capture(std::size_t index, const void* instance,
                                std::span<std::int64_t> lanes) const
{
    const ReplicatedComponent& c = m_components.at(index);
    for (const ReplicatedField& f : c.fields) {
        const PropertyValue v = c.type->properties[f.property].get(instance);
        std::int64_t* out = lanes.data() + f.firstLane;
        switch (f.type) {
        case PropertyType::Bool:
            out[0] = std::get<bool>(v) ? 1 : 0;
            break;
        case PropertyType::Int32:
        case PropertyType::Enum: {
            const std::int32_t x = std::get<std::int32_t>(v);
            out[0] = f.codec == FieldCodec::Exact32
                         ? static_cast<std::int64_t>(std::bit_cast<std::uint32_t>(x))
                         : std::clamp<std::int64_t>(x, f.minLane, f.maxLane);
            break;
        }
        case PropertyType::UInt32: {
            const std::uint32_t x = std::get<std::uint32_t>(v);
            out[0] = f.codec == FieldCodec::Exact32
                         ? static_cast<std::int64_t>(x)
                         : std::clamp<std::int64_t>(x, f.minLane, f.maxLane);
            break;
        }
        case PropertyType::Float:
            out[0] = floatLane(f, std::get<float>(v));
            break;
        case PropertyType::Double:
            out[0] = quantize(f, std::get<double>(v));
            break;
        case PropertyType::Vec2: {
            const glm::vec2 x = std::get<glm::vec2>(v);
            for (unsigned i = 0; i < 2; ++i) {
                out[i] = floatLane(f, x[static_cast<int>(i)]);
            }
            break;
        }
        case PropertyType::Vec3: {
            const glm::vec3 x = std::get<glm::vec3>(v);
            for (unsigned i = 0; i < 3; ++i) {
                out[i] = floatLane(f, x[static_cast<int>(i)]);
            }
            break;
        }
        case PropertyType::Vec4: {
            const glm::vec4 x = std::get<glm::vec4>(v);
            for (unsigned i = 0; i < 4; ++i) {
                out[i] = floatLane(f, x[static_cast<int>(i)]);
            }
            break;
        }
        case PropertyType::DVec3: {
            const glm::dvec3 x = std::get<glm::dvec3>(v);
            for (unsigned i = 0; i < 3; ++i) {
                out[i] = quantize(f, x[static_cast<int>(i)]);
            }
            break;
        }
        default:
            break;
        }
    }
}

void ReplicationSchema::apply(std::size_t index, std::span<const std::int64_t> lanes,
                              void* instance) const
{
    const ReplicatedComponent& c = m_components.at(index);
    for (const ReplicatedField& f : c.fields) {
        const std::int64_t* in = lanes.data() + f.firstLane;
        PropertyValue v;
        switch (f.type) {
        case PropertyType::Bool:
            v = in[0] != 0;
            break;
        case PropertyType::Int32:
        case PropertyType::Enum:
            v = f.codec == FieldCodec::Exact32
                    ? std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(in[0]))
                    : static_cast<std::int32_t>(in[0]);
            break;
        case PropertyType::UInt32:
            v = static_cast<std::uint32_t>(in[0]);
            break;
        case PropertyType::Float:
            v = laneFloat(f, in[0]);
            break;
        case PropertyType::Double:
            v = static_cast<double>(in[0]) / f.scale;
            break;
        case PropertyType::Vec2:
            v = glm::vec2(laneFloat(f, in[0]), laneFloat(f, in[1]));
            break;
        case PropertyType::Vec3:
            v = glm::vec3(laneFloat(f, in[0]), laneFloat(f, in[1]), laneFloat(f, in[2]));
            break;
        case PropertyType::Vec4:
            v = glm::vec4(laneFloat(f, in[0]), laneFloat(f, in[1]), laneFloat(f, in[2]),
                          laneFloat(f, in[3]));
            break;
        case PropertyType::DVec3:
            v = glm::dvec3(static_cast<double>(in[0]) / f.scale,
                           static_cast<double>(in[1]) / f.scale,
                           static_cast<double>(in[2]) / f.scale);
            break;
        default:
            continue;
        }
        c.type->properties[f.property].set(instance, v);
    }
}

bool ReplicationSchema::validLanes(std::size_t index, std::span<const std::int64_t> lanes) const
{
    const ReplicatedComponent& c = m_components.at(index);
    if (lanes.size() < c.lanes) {
        return false;
    }
    for (const ReplicatedField& f : c.fields) {
        for (unsigned i = 0; i < f.lanes; ++i) {
            const std::int64_t lane = lanes[f.firstLane + i];
            if (lane < f.minLane || lane > f.maxLane) {
                return false;
            }
            if (f.codec == FieldCodec::Exact32 && isFloatType(f.type) &&
                !std::isfinite(std::bit_cast<float>(static_cast<std::uint32_t>(lane)))) {
                return false;
            }
        }
    }
    return true;
}

// --- Filtering and priorities ---------------------------------------------------

WorldSnapshot filterForViewer(const ReplicationSchema& schema, const WorldSnapshot& world,
                              std::uint32_t viewer, std::uint8_t team, bool spectator,
                              const std::function<bool(const NetEntity&)>& relevant)
{
    WorldSnapshot out;
    out.sequence = world.sequence;
    out.tick = world.tick;
    out.inputAck = world.inputAck;
    out.inputQueue = world.inputQueue;
    const auto& components = schema.components();
    for (const auto& [id, e] : world.entities) {
        if (relevant && !relevant(e)) {
            continue;
        }
        NetEntity f = e;
        for (std::size_t i = 0; i < components.size(); ++i) {
            if (!f.has(i)) {
                continue;
            }
            const Audience a = components[i].audience;
            const bool strip = (a == Audience::Owner && (spectator || e.owner != viewer)) ||
                               (a == Audience::Team && !spectator && e.team != team);
            if (strip) {
                f.mask &= ~(1u << i);
                std::fill_n(f.lanes.begin() + components[i].firstLane, components[i].lanes, 0);
            }
        }
        out.entities.emplace(id, std::move(f));
    }
    return out;
}

void PriorityAccumulator::add(std::uint32_t id, float priority)
{
    if (std::isfinite(priority) && priority > 0.0f) {
        float& v = m_values[id];
        v = std::min(v + priority, 1.0e6f);
    }
}

void PriorityAccumulator::sent(std::uint32_t id)
{
    m_values.erase(id);
}

void PriorityAccumulator::forget(std::uint32_t id)
{
    m_values.erase(id);
}

float PriorityAccumulator::value(std::uint32_t id) const
{
    const auto it = m_values.find(id);
    return it == m_values.end() ? 0.0f : it->second;
}

// --- Encoding ------------------------------------------------------------------

SnapshotEncodeResult encodeSnapshot(const ReplicationSchema& schema, const WorldSnapshot& current,
                                    const WorldSnapshot* baseline, PriorityAccumulator& priorities,
                                    const SnapshotEncodeOptions& options)
{
    if (current.sequence == 0 || current.entities.size() > kMaxNetEntities ||
        (baseline != nullptr && baseline->sequence >= current.sequence)) {
        throw std::invalid_argument("invalid snapshot");
    }
    const auto& components = schema.components();
    const std::map<std::uint32_t, NetEntity> empty;
    const auto& base = baseline != nullptr ? baseline->entities : empty;

    struct Candidate {
        std::uint32_t id = 0;
        bool removal = false;
        bool critical = false;
        float priority = 0.0f;
        wire::BitWriter record;
    };
    std::vector<Candidate> candidates;
    std::set<std::uint32_t> ids;
    for (const auto& [id, e] : base) {
        (void)e;
        ids.insert(id);
    }
    for (const auto& [id, e] : current.entities) {
        if (id == 0 || id >= kMaxNetEntityId || e.lanes.size() != schema.totalLanes() ||
            e.team > 2 || e.owner >= kMaxNetEntityId) {
            throw std::invalid_argument("invalid replicated entity");
        }
        ids.insert(id);
    }

    for (std::uint32_t id : ids) {
        const auto cur = current.entities.find(id);
        const auto old = base.find(id);
        Candidate c;
        c.id = id;
        if (cur == current.entities.end()) {
            c.removal = true;
            c.critical = true;
            c.record.put(2, 2);
            candidates.push_back(std::move(c));
            continue;
        }
        const NetEntity& now = cur->second;
        const bool fresh =
            old == base.end() || old->second.owner != now.owner || old->second.team != now.team;
        if (!fresh && old->second == now) {
            continue;
        }
        if (fresh) {
            c.record.put(1, 2);
            c.record.varint(now.owner);
            c.record.put(now.team, 2);
            c.record.put(now.mask, bitsFor(components.size()));
            for (std::size_t i = 0; i < components.size(); ++i) {
                if (!now.has(i)) {
                    continue;
                }
                for (const ReplicatedField& f : components[i].fields) {
                    for (unsigned l = 0; l < f.lanes; ++l) {
                        writeFull(c.record, f,
                                  now.lanes[components[i].firstLane + f.firstLane + l]);
                    }
                }
            }
        } else {
            const NetEntity& was = old->second;
            c.record.put(0, 2);
            const bool maskChanged = was.mask != now.mask;
            c.record.flag(maskChanged);
            if (maskChanged) {
                c.record.put(now.mask, bitsFor(components.size()));
            }
            for (std::size_t i = 0; i < components.size(); ++i) {
                if (!now.has(i)) {
                    continue;
                }
                const ReplicatedComponent& rc = components[i];
                if (!was.has(i)) {
                    for (const ReplicatedField& f : rc.fields) {
                        for (unsigned l = 0; l < f.lanes; ++l) {
                            writeFull(c.record, f, now.lanes[rc.firstLane + f.firstLane + l]);
                        }
                    }
                    continue;
                }
                std::uint64_t fieldMask = 0;
                for (std::size_t fi = 0; fi < rc.fields.size(); ++fi) {
                    const ReplicatedField& f = rc.fields[fi];
                    for (unsigned l = 0; l < f.lanes; ++l) {
                        const std::size_t at = rc.firstLane + f.firstLane + l;
                        if (now.lanes[at] != was.lanes[at]) {
                            fieldMask |= 1ull << fi;
                        }
                    }
                }
                c.record.flag(fieldMask != 0);
                if (fieldMask == 0) {
                    continue;
                }
                c.record.put(fieldMask, bitsFor(rc.fields.size()));
                for (std::size_t fi = 0; fi < rc.fields.size(); ++fi) {
                    if (((fieldMask >> fi) & 1u) == 0) {
                        continue;
                    }
                    const ReplicatedField& f = rc.fields[fi];
                    for (unsigned l = 0; l < f.lanes; ++l) {
                        const std::size_t at = rc.firstLane + f.firstLane + l;
                        writeDelta(c.record, f, now.lanes[at], was.lanes[at]);
                    }
                }
            }
        }
        c.critical = options.critical && options.critical(now);
        c.priority = (options.priority ? options.priority(now) : 1.0f) + priorities.value(id);
        candidates.push_back(std::move(c));
    }

    std::vector<std::size_t> order(candidates.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const Candidate& x = candidates[a];
        const Candidate& y = candidates[b];
        if (x.critical != y.critical) {
            return x.critical;
        }
        if (x.priority != y.priority) {
            return x.priority > y.priority;
        }
        return x.id < y.id;
    });
    // The sealed record must fit one datagram: the AEAD adds 25 bytes and the
    // header is fixed, so no budget may exceed what is left.
    constexpr std::size_t kHardPayload = maxPacketBytes - 25u - kSnapshotHeaderBytes;
    const std::size_t budgetBits = std::min(options.payloadBudget, kHardPayload) * 8u;
    std::size_t usedBits = 16; // the entity count
    std::vector<bool> include(candidates.size(), false);
    bool progressed = false; // at least one non-critical entity per snapshot
    for (std::size_t i : order) {
        const Candidate& c = candidates[i];
        const std::size_t cost = c.record.bits + varintBits(c.id);
        // The top-priority entity goes out even when it alone exceeds the
        // budget (a large owner record, a burst of fresh state); otherwise an
        // entity bigger than the budget would starve however long it waited.
        const bool fits = usedBits + cost <= budgetBits;
        const bool force = !c.critical && !progressed && usedBits + cost <= kHardPayload * 8u;
        if (c.critical || fits || force) {
            include[i] = true;
            usedBits += cost;
            progressed = progressed || !c.critical;
        }
    }

    SnapshotEncodeResult result;
    result.sent.sequence = current.sequence;
    result.sent.baseline = baseline != nullptr ? baseline->sequence : 0;
    result.sent.tick = current.tick;
    result.sent.inputAck = current.inputAck;
    result.sent.inputQueue = current.inputQueue;
    result.sent.entities = base;

    wire::BitWriter body;
    std::size_t count = 0;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        count += include[i] ? 1u : 0u;
    }
    body.varint(count);
    std::uint32_t previous = 0;
    bool first = true;
    // Candidates were generated in ascending id order.
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        const Candidate& c = candidates[i];
        if (!include[i]) {
            const auto cur = current.entities.find(c.id);
            priorities.add(c.id, options.priority && cur != current.entities.end()
                                     ? options.priority(cur->second)
                                     : 1.0f);
            ++result.deferred;
            continue;
        }
        body.varint(first ? c.id : c.id - previous - 1u);
        first = false;
        previous = c.id;
        append(body, c.record);
        ++result.included;
        if (c.removal) {
            result.sent.entities.erase(c.id);
            priorities.forget(c.id);
        } else {
            result.sent.entities[c.id] = current.entities.at(c.id);
            priorities.sent(c.id);
        }
    }

    wire::Writer header;
    header.u8(static_cast<std::uint8_t>(Message::Snapshot));
    header.u32(current.sequence);
    header.u32(result.sent.baseline);
    header.u32(current.tick);
    header.u32(current.inputAck);
    header.u8(current.inputQueue);
    result.bytes = std::move(header.bytes);
    result.bytes.insert(result.bytes.end(), body.bytes.begin(), body.bytes.end());
    if (result.bytes.size() > kSnapshotHeaderBytes + kHardPayload) {
        // Only critical entities can get here; they are small by design.
        throw std::length_error("critical replicated entities exceed one datagram");
    }
    return result;
}

std::optional<std::pair<std::uint32_t, std::uint32_t>>
peekSnapshotHeader(std::span<const std::uint8_t> bytes)
{
    if (bytes.size() < kSnapshotHeaderBytes ||
        bytes[0] != static_cast<std::uint8_t>(Message::Snapshot)) {
        return std::nullopt;
    }
    wire::Reader r{bytes};
    r.u8();
    const std::uint32_t seq = r.u32();
    const std::uint32_t base = r.u32();
    return std::make_pair(seq, base);
}

std::optional<WorldSnapshot> decodeSnapshot(const ReplicationSchema& schema,
                                            std::span<const std::uint8_t> bytes,
                                            const WorldSnapshot* baseline)
{
    if (bytes.size() > maxPacketBytes || bytes.size() < kSnapshotHeaderBytes) {
        return std::nullopt;
    }
    try {
        wire::Reader header{bytes.first(kSnapshotHeaderBytes)};
        if (header.u8() != static_cast<std::uint8_t>(Message::Snapshot)) {
            return std::nullopt;
        }
        WorldSnapshot s;
        s.sequence = header.u32();
        s.baseline = header.u32();
        s.tick = header.u32();
        s.inputAck = header.u32();
        s.inputQueue = header.u8();
        if (s.sequence == 0 ||
            (s.baseline != 0 && (baseline == nullptr || baseline->sequence != s.baseline ||
                                 s.baseline >= s.sequence))) {
            return std::nullopt;
        }
        if (s.baseline != 0) {
            s.entities = baseline->entities;
        }
        const auto& components = schema.components();
        wire::BitReader r{bytes.subspan(kSnapshotHeaderBytes)};
        const std::uint64_t count = r.varint();
        if (count > std::uint64_t{2} * kMaxNetEntities) {
            return std::nullopt;
        }
        std::uint64_t previous = 0;
        for (std::uint64_t n = 0; n < count; ++n) {
            const std::uint64_t step = r.varint();
            const std::uint64_t id = n == 0 ? step : previous + 1u + step;
            if (id == 0 || id >= kMaxNetEntityId) {
                return std::nullopt;
            }
            previous = id;
            const auto key = static_cast<std::uint32_t>(id);
            const std::uint64_t kind = r.get(2);
            if (kind == 2) {
                if (s.entities.erase(key) == 0) {
                    return std::nullopt;
                }
                continue;
            }
            if (kind == 1) {
                NetEntity e;
                e.id = key;
                const std::uint64_t owner = r.varint();
                const std::uint64_t team = r.get(2);
                if (owner >= kMaxNetEntityId || team > 2) {
                    return std::nullopt;
                }
                e.owner = static_cast<std::uint32_t>(owner);
                e.team = static_cast<std::uint8_t>(team);
                e.mask = static_cast<std::uint32_t>(r.get(bitsFor(components.size())));
                e.lanes.assign(schema.totalLanes(), 0);
                for (std::size_t i = 0; i < components.size(); ++i) {
                    if (!e.has(i)) {
                        continue;
                    }
                    for (const ReplicatedField& f : components[i].fields) {
                        for (unsigned l = 0; l < f.lanes; ++l) {
                            e.lanes[components[i].firstLane + f.firstLane + l] = readFull(r, f);
                        }
                    }
                    if (!schema.validLanes(i, std::span<const std::int64_t>(e.lanes).subspan(
                                                  components[i].firstLane, components[i].lanes))) {
                        return std::nullopt;
                    }
                }
                s.entities.insert_or_assign(key, std::move(e));
                continue;
            }
            if (kind != 0) {
                return std::nullopt;
            }
            const auto it = s.entities.find(key);
            if (it == s.entities.end()) {
                return std::nullopt;
            }
            NetEntity e = it->second;
            const std::uint32_t oldMask = e.mask;
            if (r.flag()) {
                e.mask = static_cast<std::uint32_t>(r.get(bitsFor(components.size())));
            }
            for (std::size_t i = 0; i < components.size(); ++i) {
                const ReplicatedComponent& rc = components[i];
                if (!e.has(i)) {
                    std::fill_n(e.lanes.begin() + rc.firstLane, rc.lanes, 0);
                    continue;
                }
                if (((oldMask >> i) & 1u) == 0) {
                    for (const ReplicatedField& f : rc.fields) {
                        for (unsigned l = 0; l < f.lanes; ++l) {
                            e.lanes[rc.firstLane + f.firstLane + l] = readFull(r, f);
                        }
                    }
                } else if (r.flag()) {
                    const std::uint64_t fieldMask = r.get(bitsFor(rc.fields.size()));
                    if (fieldMask == 0) {
                        return std::nullopt;
                    }
                    for (std::size_t fi = 0; fi < rc.fields.size(); ++fi) {
                        if (((fieldMask >> fi) & 1u) == 0) {
                            continue;
                        }
                        const ReplicatedField& f = rc.fields[fi];
                        for (unsigned l = 0; l < f.lanes; ++l) {
                            const std::size_t at = rc.firstLane + f.firstLane + l;
                            e.lanes[at] = readDelta(r, f, e.lanes[at]);
                        }
                    }
                }
                if (!schema.validLanes(i, std::span<const std::int64_t>(e.lanes).subspan(
                                              rc.firstLane, rc.lanes))) {
                    return std::nullopt;
                }
            }
            it->second = std::move(e);
        }
        if (!r.doneAligned() || s.entities.size() > kMaxNetEntities) {
            return std::nullopt;
        }
        return s;
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

// --- History -----------------------------------------------------------------

void SnapshotHistory::remember(WorldSnapshot snapshot)
{
    const std::uint32_t seq = snapshot.sequence;
    m_snapshots.insert_or_assign(seq, std::move(snapshot));
    while (m_snapshots.size() > 64) {
        m_snapshots.erase(m_snapshots.begin());
    }
}

bool SnapshotHistory::acknowledge(std::uint32_t sequence)
{
    if (sequence <= m_ack || !m_snapshots.contains(sequence)) {
        return false;
    }
    m_ack = sequence;
    return true;
}

const WorldSnapshot* SnapshotHistory::acknowledged() const
{
    return find(m_ack);
}

const WorldSnapshot* SnapshotHistory::find(std::uint32_t sequence) const
{
    const auto it = m_snapshots.find(sequence);
    return it == m_snapshots.end() ? nullptr : &it->second;
}

void SnapshotHistory::clear()
{
    m_snapshots.clear();
    m_ack = 0;
}

} // namespace ge::net
