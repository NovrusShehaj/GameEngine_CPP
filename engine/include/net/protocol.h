// engine/include/net/protocol.h
// Capstone A wire protocol, version 2 (M6-01, M6-03, M6-04, M6-06).
//
// Every message is a fixed little-endian layout or a bounded bit stream; no
// native struct is ever copied to the wire. Decoders consume the whole packet,
// reject trailing bytes and out-of-range fields, and publish nothing on
// failure. Snapshot payloads are produced by the replication schema
// (net/replication.h); this header owns the other messages.
#pragma once

#include "net/transport.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ge::net
{

inline constexpr std::uint32_t protocolVersion = 2;

enum class Message : std::uint8_t {
    Input = 1,    // client -> server, snapshot channel: redundant command bundle
    Snapshot = 2, // server -> client, snapshot channel: schema delta
    Welcome = 3,  // server -> client, reliable: session parameters
    Rpc = 4,      // both, reliable: bounded printable text
    Clock = 5,    // both, reliable: clock synchronization sample
    Goodbye = 6,  // server -> client, reliable: orderly shutdown
    Ack = 7,      // client -> server, snapshot channel: newest decoded snapshot
};

// Buttons are levels; edges (a trigger press, a jump) are derived by the
// simulation from consecutive commands, so a lost packet can never invent or
// swallow an edge once the redundant copy arrives.
namespace button
{
inline constexpr std::uint16_t fire = 1u << 0;
inline constexpr std::uint16_t jump = 1u << 1;
inline constexpr std::uint16_t crouch = 1u << 2;
inline constexpr std::uint16_t walk = 1u << 3;
inline constexpr std::uint16_t reload = 1u << 4;
inline constexpr std::uint16_t use = 1u << 5;
inline constexpr std::uint16_t primary = 1u << 6;
inline constexpr std::uint16_t secondary = 1u << 7;
inline constexpr std::uint16_t all = (1u << 8) - 1u;
} // namespace button

// One fixed simulation step of player intent. Only intent: the server never
// accepts a position, velocity, delta time, damage or inventory change from a
// client.
struct InputCommand {
    std::uint32_t sequence = 0;    // strictly increasing per connection, from 1
    std::uint32_t viewTick = 0;    // server tick the client was rendering others at
    std::uint8_t viewFraction = 0; // ... plus this many 1/256ths of a tick
    std::int8_t forward = 0;       // [-127, 127], + is forward
    std::int8_t side = 0;          // [-127, 127], + is right
    std::uint16_t yaw = 0;         // 1/65536 turn; 0 faces -Z
    std::int16_t pitch = 0;        // 1/65536 turn, clamped to +-89 degrees
    std::uint16_t buttons = 0;     // button:: bits

    bool operator==(const InputCommand&) const = default;
};

inline constexpr std::int16_t kMaxPitchUnits = 16201; // 89 degrees in 1/65536 turns
inline constexpr std::size_t kInputBytes = 17;
inline constexpr std::size_t kMaxBundledCommands = 4;

float yawRadians(std::uint16_t yaw) noexcept;
float pitchRadians(std::int16_t pitch) noexcept;
std::uint16_t yawUnits(float radians) noexcept;
std::int16_t pitchUnits(float radians) noexcept;

// Client -> server. The newest command plus up to three predecessors, so a
// 2% loss rate almost never loses a command: losing one needs four
// consecutive packets to vanish.
struct InputBundle {
    std::uint32_t snapshotAck = 0;      // newest snapshot sequence the client decoded
    std::vector<InputCommand> commands; // oldest first, consecutive sequences
};
Bytes encodeInputBundle(const InputBundle& bundle);
std::optional<InputBundle> decodeInputBundle(std::span<const std::uint8_t> bytes);
// Single-command codec, also used by demo recordings.
void appendInput(Bytes& out, const InputCommand& command);
std::optional<InputCommand> decodeInput(std::span<const std::uint8_t> bytes);
bool validInput(const InputCommand& command) noexcept;

// A client that is not sending commands (a spectator, a paused client) still
// acknowledges snapshots, or the server would never have a delta baseline.
Bytes encodeAck(std::uint32_t snapshotSequence);
std::optional<std::uint32_t> decodeAck(std::span<const std::uint8_t> bytes);

// Server -> client after authentication.
struct Welcome {
    std::uint32_t protocol = protocolVersion;
    std::uint32_t playerId = 0; // 0 for a spectator
    std::uint32_t tickRate = 64;
    std::uint32_t snapshotInterval = 2; // ticks between snapshots
    std::uint64_t mapHash = 0;
    std::uint64_t schemaHash = 0;
    std::string mapName; // logical path in the content pak
    bool spectator = false;
};
Bytes encodeWelcome(const Welcome& welcome);
std::optional<Welcome> decodeWelcome(std::span<const std::uint8_t> bytes);

struct Rpc {
    std::uint32_t id = 0;
    std::string text; // printable ASCII, at most 512 bytes
};
Bytes encodeRpc(const Rpc& rpc);
std::optional<Rpc> decodeRpc(std::span<const std::uint8_t> bytes);

struct ClockSample {
    std::uint64_t clientMicros = 0, serverMicros = 0;
};
Bytes encodeClock(ClockSample sample);
std::optional<ClockSample> decodeClock(std::span<const std::uint8_t> bytes);

} // namespace ge::net
