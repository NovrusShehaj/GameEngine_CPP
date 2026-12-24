// engine/src/net/protocol.cpp
// Capstone A message codecs, protocol version 2.
#include "net/protocol.h"

#include "wire.h"

#include <bit>
#include <stdexcept>

namespace ge::net
{

bool validInput(const InputCommand& c) noexcept
{
    return c.sequence != 0 && c.forward >= -127 && c.side >= -127 && c.pitch >= -kMaxPitchUnits &&
           c.pitch <= kMaxPitchUnits &&
           (static_cast<unsigned>(c.buttons) & ~static_cast<unsigned>(button::all)) == 0u;
}

void appendInput(Bytes& out, const InputCommand& c)
{
    wire::Writer w;
    w.u32(c.sequence);
    w.u32(c.viewTick);
    w.u8(c.viewFraction);
    w.u8(std::bit_cast<std::uint8_t>(c.forward));
    w.u8(std::bit_cast<std::uint8_t>(c.side));
    w.u16(c.yaw);
    w.u16(std::bit_cast<std::uint16_t>(c.pitch));
    w.u16(c.buttons);
    out.insert(out.end(), w.bytes.begin(), w.bytes.end());
}

namespace
{

InputCommand readInput(wire::Reader& r)
{
    InputCommand c;
    c.sequence = r.u32();
    c.viewTick = r.u32();
    c.viewFraction = r.u8();
    c.forward = std::bit_cast<std::int8_t>(r.u8());
    c.side = std::bit_cast<std::int8_t>(r.u8());
    c.yaw = r.u16();
    c.pitch = std::bit_cast<std::int16_t>(r.u16());
    c.buttons = r.u16();
    return c;
}

} // namespace

std::optional<InputCommand> decodeInput(std::span<const std::uint8_t> bytes)
{
    try {
        wire::Reader r{bytes};
        InputCommand c = readInput(r);
        if (!r.done() || !validInput(c)) {
            return std::nullopt;
        }
        return c;
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

Bytes encodeInputBundle(const InputBundle& bundle)
{
    if (bundle.commands.empty() || bundle.commands.size() > kMaxBundledCommands) {
        throw std::invalid_argument("input bundle needs 1-4 commands");
    }
    for (std::size_t i = 1; i < bundle.commands.size(); ++i) {
        if (bundle.commands[i].sequence != bundle.commands[i - 1].sequence + 1) {
            throw std::invalid_argument("bundled commands must be consecutive");
        }
    }
    Bytes out;
    out.push_back(static_cast<std::uint8_t>(Message::Input));
    wire::Writer w;
    w.u32(bundle.snapshotAck);
    w.u8(static_cast<std::uint8_t>(bundle.commands.size()));
    out.insert(out.end(), w.bytes.begin(), w.bytes.end());
    for (const InputCommand& c : bundle.commands) {
        appendInput(out, c);
    }
    return out;
}

std::optional<InputBundle> decodeInputBundle(std::span<const std::uint8_t> bytes)
{
    try {
        wire::Reader r{bytes};
        if (r.u8() != static_cast<std::uint8_t>(Message::Input)) {
            return std::nullopt;
        }
        InputBundle b;
        b.snapshotAck = r.u32();
        const std::uint8_t n = r.u8();
        if (n == 0 || n > kMaxBundledCommands) {
            return std::nullopt;
        }
        for (unsigned i = 0; i < n; ++i) {
            InputCommand c = readInput(r);
            if (!validInput(c) ||
                (!b.commands.empty() && c.sequence != b.commands.back().sequence + 1)) {
                return std::nullopt;
            }
            b.commands.push_back(c);
        }
        if (!r.done()) {
            return std::nullopt;
        }
        return b;
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

namespace
{

bool printable(std::string_view s, std::size_t limit)
{
    if (s.size() > limit) {
        return false;
    }
    for (char ch : s) {
        const auto u = static_cast<unsigned char>(ch);
        if (u < 32 || u > 126) {
            return false;
        }
    }
    return true;
}

} // namespace

Bytes encodeWelcome(const Welcome& w)
{
    if (!printable(w.mapName, 128)) {
        throw std::invalid_argument("welcome map name");
    }
    wire::Writer out;
    out.u8(static_cast<std::uint8_t>(Message::Welcome));
    out.u32(w.protocol);
    out.u32(w.playerId);
    out.u32(w.tickRate);
    out.u32(w.snapshotInterval);
    out.u64(w.mapHash);
    out.u64(w.schemaHash);
    out.u8(w.spectator ? 1 : 0);
    out.u8(static_cast<std::uint8_t>(w.mapName.size()));
    out.bytes.insert(out.bytes.end(), w.mapName.begin(), w.mapName.end());
    return out.bytes;
}

std::optional<Welcome> decodeWelcome(std::span<const std::uint8_t> bytes)
{
    try {
        wire::Reader r{bytes};
        if (r.u8() != static_cast<std::uint8_t>(Message::Welcome)) {
            return std::nullopt;
        }
        Welcome w;
        w.protocol = r.u32();
        w.playerId = r.u32();
        w.tickRate = r.u32();
        w.snapshotInterval = r.u32();
        w.mapHash = r.u64();
        w.schemaHash = r.u64();
        const std::uint8_t spectator = r.u8();
        const std::uint8_t n = r.u8();
        if (spectator > 1 || n > 128) {
            return std::nullopt;
        }
        w.spectator = spectator == 1;
        for (unsigned i = 0; i < n; ++i) {
            w.mapName.push_back(static_cast<char>(r.u8()));
        }
        if (!r.done() || !printable(w.mapName, 128) || (w.tickRate != 64 && w.tickRate != 128) ||
            w.snapshotInterval == 0 || w.snapshotInterval > 16 ||
            (w.spectator != (w.playerId == 0))) {
            return std::nullopt;
        }
        return w;
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

Bytes encodeRpc(const Rpc& rpc)
{
    if (!printable(rpc.text, 512)) {
        throw std::invalid_argument("RPC text must be printable ASCII, at most 512 bytes");
    }
    wire::Writer w;
    w.u8(static_cast<std::uint8_t>(Message::Rpc));
    w.u32(rpc.id);
    w.u16(static_cast<std::uint16_t>(rpc.text.size()));
    w.bytes.insert(w.bytes.end(), rpc.text.begin(), rpc.text.end());
    return w.bytes;
}

std::optional<Rpc> decodeRpc(std::span<const std::uint8_t> bytes)
{
    try {
        wire::Reader r{bytes};
        if (r.u8() != static_cast<std::uint8_t>(Message::Rpc)) {
            return std::nullopt;
        }
        Rpc rpc;
        rpc.id = r.u32();
        const std::uint16_t n = r.u16();
        if (n > 512) {
            return std::nullopt;
        }
        for (unsigned i = 0; i < n; ++i) {
            const std::uint8_t ch = r.u8();
            if (ch < 32 || ch > 126) {
                return std::nullopt;
            }
            rpc.text.push_back(static_cast<char>(ch));
        }
        if (!r.done()) {
            return std::nullopt;
        }
        return rpc;
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

Bytes encodeAck(std::uint32_t sequence)
{
    wire::Writer w;
    w.u8(static_cast<std::uint8_t>(Message::Ack));
    w.u32(sequence);
    return w.bytes;
}

std::optional<std::uint32_t> decodeAck(std::span<const std::uint8_t> bytes)
{
    try {
        wire::Reader r{bytes};
        if (r.u8() != static_cast<std::uint8_t>(Message::Ack)) {
            return std::nullopt;
        }
        const std::uint32_t seq = r.u32();
        if (!r.done() || seq == 0) {
            return std::nullopt;
        }
        return seq;
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

Bytes encodeClock(ClockSample c)
{
    wire::Writer w;
    w.u8(static_cast<std::uint8_t>(Message::Clock));
    w.u64(c.clientMicros);
    w.u64(c.serverMicros);
    return w.bytes;
}

std::optional<ClockSample> decodeClock(std::span<const std::uint8_t> bytes)
{
    try {
        wire::Reader r{bytes};
        if (r.u8() != static_cast<std::uint8_t>(Message::Clock)) {
            return std::nullopt;
        }
        ClockSample c{r.u64(), r.u64()};
        if (!r.done()) {
            return std::nullopt;
        }
        return c;
    } catch (const std::runtime_error&) {
        return std::nullopt;
    }
}

} // namespace ge::net
