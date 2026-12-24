#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace ge::net
{
using Bytes = std::vector<std::uint8_t>;
using PeerId = std::uint32_t;
inline constexpr std::size_t maxPacketBytes = 1200;
enum class Channel : std::uint8_t { Snapshot, Reliable, Count };
enum class EventKind { Connected, Disconnected, Packet };
struct NetEvent {
    EventKind kind = EventKind::Packet;
    PeerId peer = 0;
    Channel channel = Channel::Snapshot;
    Bytes bytes;
};
class INetTransport
{
public:
    virtual ~INetTransport() = default;
    virtual PeerId connect(std::string_view host, std::uint16_t port) = 0;
    virtual bool send(PeerId peer, Channel channel, std::span<const std::uint8_t> bytes) = 0;
    virtual void disconnect(PeerId peer) = 0;
    virtual std::vector<NetEvent> poll() = 0;
    virtual void flush() = 0;
    virtual std::uint16_t port() const = 0;
    // Connection requests refused before any peer was allocated (M8-06).
    virtual std::uint64_t rejectedConnections() const noexcept
    {
        return 0;
    }
};

// M8-06: limits applied to connection requests below the handshake, before
// ENet allocates a peer. They bound what one source address can take; a
// flood from many spoofed addresses still needs a stateless cookie, which
// ENet's protocol does not have (docs/SECURITY_REVIEW.md).
struct ConnectLimits {
    double perAddressRate = 4.0;   // CONNECT datagrams per second per source address
    double perAddressBurst = 16.0; // a LAN of ten players joining together fits
    double globalRate = 32.0;      // across all sources
    double globalBurst = 64.0;
    std::size_t maxPeersPerAddress = 16; // ENet duplicatePeers
    // A limiter that never refuses: for tests demonstrating the attack.
    static ConnectLimits unlimited()
    {
        return {1.0e9, 1.0e9, 1.0e9, 1.0e9, 4095};
    }
};

// bindAddress is explicit: use 127.0.0.1 for local tests, 0.0.0.0 to host.
std::unique_ptr<INetTransport> makeEnetTransport(std::string_view bindAddress, std::uint16_t port,
                                                 std::size_t peers = 32,
                                                 const ConnectLimits& limits = {});

struct NetworkConditions {
    double latency = 0.0; // seconds, one way
    double jitter = 0.0;
    double loss = 0.0; // [0,1]
    double reorder = 0.0;
};
// Datagram simulator. It deliberately does not invent reliable delivery: put
// this below a reliability protocol when testing that protocol's retransmits.
class NetworkSimulator
{
public:
    explicit NetworkSimulator(NetworkConditions conditions = {}, std::uint64_t seed = 1);
    bool enqueue(double now, NetEvent packet);
    std::vector<NetEvent> receive(double now);
    std::size_t queued() const noexcept;
    std::uint64_t dropped() const noexcept;

private:
    struct Pending {
        double due;
        std::uint64_t order;
        NetEvent event;
    };
    double random();
    NetworkConditions m_conditions;
    std::uint64_t m_rng;
    std::uint64_t m_order = 0;
    std::uint64_t m_dropped = 0;
    std::vector<Pending> m_pending;
};
} // namespace ge::net
