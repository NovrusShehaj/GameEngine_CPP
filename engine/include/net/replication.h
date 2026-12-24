// engine/include/net/replication.h
// Schema-driven world replication (M6-03).
//
// Any component registered with the M4 reflection registry can be replicated:
// a ReplicationSchema names the component, who may see it (everyone, the
// owner's team, or only the owner), and how each reflected property is
// quantized. Values become integer "lanes"; a snapshot is a set of entities
// with lanes, and the wire form is a bit-packed delta against a baseline the
// client has acknowledged.
//
// Bandwidth is scheduled, not hoped for: every changed entity carries a
// priority that accumulates while it waits, and the encoder fills a byte
// budget in priority order. An entity that does not fit is deferred, not
// dropped: the record of what was sent keeps its baseline value, so the next
// snapshot sends the difference again, and its accumulated priority makes
// starvation impossible. Removals and entities marked critical are always sent.
#pragma once

#include "net/protocol.h"
#include "net/transport.h"
#include "scene/reflection.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace ge::net
{

enum class FieldCodec : std::uint8_t {
    Exact32 = 0, // raw 32-bit pattern (prediction state); delta is XOR
    Fixed,       // round(value * scale); delta is zigzag
    Angle16,     // radians as 1/65536 turns; delta is modular
    Integer,     // integers and enums; delta is zigzag
    Bool,        // one bit
};

enum class Audience : std::uint8_t { Everyone = 0, Team, Owner };

struct ReplicatedField {
    std::string name;
    std::size_t property = 0; // index into ComponentTypeInfo::properties
    scene::PropertyType type = scene::PropertyType::Bool;
    FieldCodec codec = FieldCodec::Integer;
    double scale = 1.0;
    std::int64_t minLane = std::numeric_limits<std::int32_t>::min();
    std::int64_t maxLane = std::numeric_limits<std::int32_t>::max();
    unsigned lanes = 1;
    unsigned firstLane = 0; // within the component
};

struct ReplicatedComponent {
    const scene::ComponentTypeInfo* type = nullptr;
    Audience audience = Audience::Everyone;
    std::vector<ReplicatedField> fields;
    unsigned lanes = 0;
    unsigned firstLane = 0; // within an entity's lane array
};

class ReplicationSchema
{
public:
    // Adds a reflected component. Fields are then added with field().
    ReplicationSchema& component(const scene::ComponentTypeInfo& type, Audience audience);
    // Adds a field of the last component. Throws for an unknown property, a
    // codec that does not fit the property type, or an unsupported type
    // (strings, assets and quaternions are not replicated).
    ReplicationSchema& field(std::string_view property, FieldCodec codec, double scale = 1.0,
                             std::int64_t minLane = std::numeric_limits<std::int32_t>::min(),
                             std::int64_t maxLane = std::numeric_limits<std::int32_t>::max());

    const std::vector<ReplicatedComponent>& components() const noexcept
    {
        return m_components;
    }
    unsigned totalLanes() const noexcept
    {
        return m_totalLanes;
    }
    // Hash of every name, codec and scale: both endpoints must agree.
    std::uint64_t hash() const;

    // Quantizes component `index` of `instance` into `lanes` (component-local).
    void capture(std::size_t index, const void* instance, std::span<std::int64_t> lanes) const;
    // Writes component-local `lanes` back into `instance`.
    void apply(std::size_t index, std::span<const std::int64_t> lanes, void* instance) const;
    // True when a component-local lane set decodes to valid values.
    bool validLanes(std::size_t index, std::span<const std::int64_t> lanes) const;

private:
    std::vector<ReplicatedComponent> m_components;
    unsigned m_totalLanes = 0;
};

struct NetEntity {
    std::uint32_t id = 0;
    std::uint32_t owner = 0;         // owning player (Audience::Owner), 0 for none
    std::uint8_t team = 0;           // Audience::Team
    std::uint32_t mask = 0;          // bit i: schema component i present
    std::vector<std::int64_t> lanes; // schema.totalLanes(), absent components zero

    bool operator==(const NetEntity&) const = default;
    bool has(std::size_t component) const noexcept
    {
        return (mask >> component) & 1u;
    }
};

struct WorldSnapshot {
    std::uint32_t sequence = 0;
    std::uint32_t baseline = 0;
    std::uint32_t tick = 0;
    std::uint32_t inputAck = 0;  // last command sequence the server applied for this client
    std::uint8_t inputQueue = 0; // commands waiting at the server (client pacing feedback)
    std::map<std::uint32_t, NetEntity> entities;
};

inline constexpr std::uint32_t kMaxNetEntities = 128;
inline constexpr std::uint32_t kMaxNetEntityId = 1u << 20u;
inline constexpr std::size_t kSnapshotHeaderBytes = 18;

// Removes what `viewer` (a player id, 0 for a spectator) on `team` may not
// receive: Owner components of other players' entities, Team components of
// the other team's, and whole entities `relevant` rejects.
WorldSnapshot filterForViewer(const ReplicationSchema& schema, const WorldSnapshot& world,
                              std::uint32_t viewer, std::uint8_t team, bool spectator,
                              const std::function<bool(const NetEntity&)>& relevant);

// Per-connection scheduling state.
class PriorityAccumulator
{
public:
    void add(std::uint32_t id, float priority);
    void sent(std::uint32_t id);
    void forget(std::uint32_t id);
    float value(std::uint32_t id) const;
    std::size_t size() const noexcept
    {
        return m_values.size();
    }

private:
    std::map<std::uint32_t, float> m_values;
};

struct SnapshotEncodeOptions {
    std::size_t payloadBudget = maxPacketBytes - 64; // bytes after the header
    // Priority of an entity this snapshot (distance, view direction...).
    std::function<float(const NetEntity&)> priority;
    // Entities sent regardless of budget (the viewer's own pawn, the match).
    std::function<bool(const NetEntity&)> critical;
};

struct SnapshotEncodeResult {
    Bytes bytes;
    // The world the client holds after decoding: the baseline with every
    // included change applied. Remember this, not the input, as the baseline
    // record, so deferred entities are re-sent.
    WorldSnapshot sent;
    std::size_t included = 0;
    std::size_t deferred = 0;
};

SnapshotEncodeResult encodeSnapshot(const ReplicationSchema& schema, const WorldSnapshot& current,
                                    const WorldSnapshot* baseline, PriorityAccumulator& priorities,
                                    const SnapshotEncodeOptions& options = {});

// Strict decode: unknown components, out-of-range lanes, duplicate or
// unordered ids, a missing or mismatched baseline and trailing bits fail.
std::optional<WorldSnapshot> decodeSnapshot(const ReplicationSchema& schema,
                                            std::span<const std::uint8_t> bytes,
                                            const WorldSnapshot* baseline);

// Reads only the sequence and baseline fields (for choosing the baseline).
std::optional<std::pair<std::uint32_t, std::uint32_t>>
peekSnapshotHeader(std::span<const std::uint8_t> bytes);

// Bounded store of sent (server) or received (client) snapshots. Only an ACK
// naming a stored snapshot selects a baseline, and ACKs never move backwards.
class SnapshotHistory
{
public:
    void remember(WorldSnapshot snapshot);
    bool acknowledge(std::uint32_t sequence);
    const WorldSnapshot* acknowledged() const;
    const WorldSnapshot* find(std::uint32_t sequence) const;
    std::size_t size() const noexcept
    {
        return m_snapshots.size();
    }
    void clear();

private:
    std::map<std::uint32_t, WorldSnapshot> m_snapshots;
    std::uint32_t m_ack = 0;
};

} // namespace ge::net
