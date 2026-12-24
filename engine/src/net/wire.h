// engine/src/net/wire.h
// Bounded little-endian byte and bit codecs shared by the net sources.
// Readers throw std::runtime_error on truncation; every caller catches it
// and rejects the packet.
#pragma once

#include "net/transport.h"

#include <bit>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace ge::net::wire
{

struct Writer {
    Bytes bytes;
    void u8(std::uint8_t x)
    {
        bytes.push_back(x);
    }
    void u16(std::uint16_t x)
    {
        u8(static_cast<std::uint8_t>(x));
        u8(static_cast<std::uint8_t>(x >> 8));
    }
    void u32(std::uint32_t x)
    {
        for (unsigned i = 0; i < 4; ++i) {
            u8(static_cast<std::uint8_t>(x >> (i * 8)));
        }
    }
    void u64(std::uint64_t x)
    {
        for (unsigned i = 0; i < 8; ++i) {
            u8(static_cast<std::uint8_t>(x >> (i * 8)));
        }
    }
    void i32(std::int32_t x)
    {
        u32(std::bit_cast<std::uint32_t>(x));
    }
};

struct Reader {
    std::span<const std::uint8_t> bytes;
    std::size_t offset = 0;
    std::uint8_t u8()
    {
        if (offset >= bytes.size()) {
            throw std::runtime_error("truncated packet");
        }
        return bytes[offset++];
    }
    std::uint16_t u16()
    {
        const auto x = u8();
        return static_cast<std::uint16_t>(x | (static_cast<unsigned>(u8()) << 8));
    }
    std::uint32_t u32()
    {
        std::uint32_t x = 0;
        for (unsigned i = 0; i < 4; ++i) {
            x |= static_cast<std::uint32_t>(u8()) << (i * 8);
        }
        return x;
    }
    std::uint64_t u64()
    {
        std::uint64_t x = 0;
        for (unsigned i = 0; i < 8; ++i) {
            x |= static_cast<std::uint64_t>(u8()) << (i * 8);
        }
        return x;
    }
    std::int32_t i32()
    {
        return std::bit_cast<std::int32_t>(u32());
    }
    bool done() const
    {
        return offset == bytes.size();
    }
};

// LSB-first bit stream. Writers track their length so a snapshot can stop
// adding entities at a byte budget.
struct BitWriter {
    Bytes bytes;
    std::size_t bits = 0;
    void put(std::uint64_t value, unsigned count)
    {
        for (unsigned i = 0; i < count; ++i) {
            if ((bits & 7u) == 0) {
                bytes.push_back(0);
            }
            if ((value >> i) & 1u) {
                bytes.back() = static_cast<std::uint8_t>(bytes.back() | (1u << (bits & 7u)));
            }
            ++bits;
        }
    }
    void flag(bool b)
    {
        put(b ? 1u : 0u, 1);
    }
    // Unsigned varint in 4-bit groups with a continuation bit (5 bits per
    // group): small numbers stay small, 64-bit values still fit.
    void varint(std::uint64_t v)
    {
        do {
            const std::uint64_t group = v & 0xFu;
            v >>= 4u;
            put(group | (v != 0 ? 0x10u : 0u), 5);
        } while (v != 0);
    }
    void zigzag(std::int64_t v)
    {
        varint((static_cast<std::uint64_t>(v) << 1u) ^ static_cast<std::uint64_t>(v >> 63));
    }
    std::size_t byteSize() const noexcept
    {
        return (bits + 7u) / 8u;
    }
};

struct BitReader {
    std::span<const std::uint8_t> bytes;
    std::size_t bits = 0;
    std::uint64_t get(unsigned count)
    {
        std::uint64_t v = 0;
        for (unsigned i = 0; i < count; ++i) {
            const std::size_t byte = bits >> 3u;
            if (byte >= bytes.size()) {
                throw std::runtime_error("truncated bit stream");
            }
            v |= static_cast<std::uint64_t>((bytes[byte] >> (bits & 7u)) & 1u) << i;
            ++bits;
        }
        return v;
    }
    bool flag()
    {
        return get(1) != 0;
    }
    std::uint64_t varint()
    {
        std::uint64_t v = 0;
        for (unsigned shift = 0; shift < 68; shift += 4) {
            const std::uint64_t group = get(5);
            if (shift == 64 && (group & 0xFu) != 0) {
                throw std::runtime_error("varint overflow");
            }
            if (shift < 64) {
                v |= (group & 0xFu) << shift;
            }
            if ((group & 0x10u) == 0) {
                return v;
            }
        }
        throw std::runtime_error("varint too long");
    }
    std::int64_t zigzag()
    {
        const std::uint64_t u = varint();
        return static_cast<std::int64_t>((u >> 1u) ^ (~(u & 1u) + 1u));
    }
    // True when only zero padding bits remain in the final byte.
    bool doneAligned() const
    {
        const std::size_t used = (bits + 7u) / 8u;
        if (used != bytes.size()) {
            return false;
        }
        if ((bits & 7u) != 0 && (bytes.back() >> (bits & 7u)) != 0) {
            return false;
        }
        return true;
    }
};

} // namespace ge::net::wire
