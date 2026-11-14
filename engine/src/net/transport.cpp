#include "net/transport.h"
#include <algorithm>
#include <cmath>
#include <enet/enet.h>
#include <map>
#include <stdexcept>
#include <string>

namespace ge::net
{
namespace
{
struct EnetRuntime {
    EnetRuntime(const EnetRuntime&) = delete;
    EnetRuntime& operator=(const EnetRuntime&) = delete;
    EnetRuntime(EnetRuntime&&) = delete;
    EnetRuntime& operator=(EnetRuntime&&) = delete;
    EnetRuntime()
    {
        if (enet_initialize() != 0)
            throw std::runtime_error("ENet initialization failed");
    }
    ~EnetRuntime()
    {
        enet_deinitialize();
    }
};
class EnetTransport final : public INetTransport
{
public:
    EnetTransport(const EnetTransport&) = delete;
    EnetTransport& operator=(const EnetTransport&) = delete;
    EnetTransport(EnetTransport&&) = delete;
    EnetTransport& operator=(EnetTransport&&) = delete;
    EnetTransport(std::string_view bind, std::uint16_t portNumber, std::size_t capacity)
    {
        static EnetRuntime runtime;
        (void)runtime;
        if (capacity == 0 || capacity > 128)
            throw std::invalid_argument("invalid ENet capacity");
        ENetAddress address{};
        address.port = portNumber;
        if (enet_address_set_host_ip(&address, std::string(bind).c_str()) != 0)
            throw std::invalid_argument("invalid ENet bind address");
        m_host = enet_host_create(&address, capacity, 2, 0, 0);
        if (!m_host)
            throw std::runtime_error("ENet bind failed");
        m_host->maximumPacketSize = maxPacketBytes;
        m_host->maximumWaitingData = std::size_t{256} * 1024u;
    }
    ~EnetTransport() override
    {
        enet_host_destroy(m_host);
    }
    PeerId connect(std::string_view hostname, std::uint16_t portNumber) override
    {
        ENetAddress address{};
        address.port = portNumber;
        if (enet_address_set_host(&address, std::string(hostname).c_str()) != 0)
            return 0;
        auto* peer = enet_host_connect(m_host, &address, 2, 0);
        if (!peer)
            return 0;
        const auto id = ++m_next;
        m_peers.emplace(id, peer);
        return id;
    }
    bool send(PeerId id, Channel channel, std::span<const std::uint8_t> bytes) override
    {
        auto it = m_peers.find(id);
        if (it == m_peers.end() || bytes.empty() || bytes.size() > maxPacketBytes ||
            channel >= Channel::Count)
            return false;
        auto* packet =
            enet_packet_create(bytes.data(), bytes.size(),
                               channel == Channel::Reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
        if (!packet)
            return false;
        if (enet_peer_send(it->second, static_cast<enet_uint8>(channel), packet) != 0) {
            enet_packet_destroy(packet);
            return false;
        }
        return true;
    }
    void disconnect(PeerId id) override
    {
        auto it = m_peers.find(id);
        if (it != m_peers.end())
            enet_peer_disconnect(it->second, 0);
    }
    std::vector<NetEvent> poll() override
    {
        std::vector<NetEvent> result;
        ENetEvent event{};
        for (unsigned budget = 0; budget < 256 && enet_host_service(m_host, &event, 0) > 0;
             ++budget) {
            auto it = std::find_if(m_peers.begin(), m_peers.end(),
                                   [&](const auto& entry) { return entry.second == event.peer; });
            if (it == m_peers.end() && event.type == ENET_EVENT_TYPE_CONNECT)
                it = m_peers.emplace(++m_next, event.peer).first;
            if (it == m_peers.end()) {
                if (event.type == ENET_EVENT_TYPE_RECEIVE)
                    enet_packet_destroy(event.packet);
                continue;
            }
            const auto id = it->first;
            if (event.type == ENET_EVENT_TYPE_CONNECT)
                result.push_back({EventKind::Connected, id, Channel::Reliable, {}});
            if (event.type == ENET_EVENT_TYPE_DISCONNECT) {
                result.push_back({EventKind::Disconnected, id, Channel::Reliable, {}});
                m_peers.erase(it);
            }
            if (event.type == ENET_EVENT_TYPE_RECEIVE) {
                if (event.packet->dataLength <= maxPacketBytes && event.channelID < 2)
                    result.push_back(
                        {EventKind::Packet, id, static_cast<Channel>(event.channelID),
                         Bytes(event.packet->data, event.packet->data + event.packet->dataLength)});
                enet_packet_destroy(event.packet);
            }
        }
        return result;
    }
    void flush() override
    {
        enet_host_flush(m_host);
    }
    std::uint16_t port() const override
    {
        return m_host->address.port;
    }

private:
    ENetHost* m_host = nullptr;
    PeerId m_next = 0;
    std::map<PeerId, ENetPeer*> m_peers;
};
} // namespace
std::unique_ptr<INetTransport> makeEnetTransport(std::string_view bind, std::uint16_t port,
                                                 std::size_t peers)
{
    return std::make_unique<EnetTransport>(bind, port, peers);
}
NetworkSimulator::NetworkSimulator(NetworkConditions c, std::uint64_t seed)
    : m_conditions(c), m_rng(seed ? seed : 1)
{
    if (!std::isfinite(c.latency) || !std::isfinite(c.jitter) || !std::isfinite(c.loss) ||
        !std::isfinite(c.reorder) || c.latency < 0 || c.jitter < 0 || c.loss < 0 || c.loss > 1 ||
        c.reorder < 0 || c.reorder > 1)
        throw std::invalid_argument("invalid network conditions");
}
double NetworkSimulator::random()
{
    m_rng ^= m_rng >> 12u;
    m_rng ^= m_rng << 25u;
    m_rng ^= m_rng >> 27u;
    return static_cast<double>((m_rng * 2685821657736338717ULL) >> 11u) * 0x1.0p-53;
}
bool NetworkSimulator::enqueue(double now, NetEvent event)
{
    if (!std::isfinite(now) || event.bytes.size() > maxPacketBytes || m_pending.size() >= 8192 ||
        random() < m_conditions.loss) {
        ++m_dropped;
        return false;
    }
    double delay = std::max(0.0, m_conditions.latency + (2 * random() - 1) * m_conditions.jitter);
    if (random() < m_conditions.reorder)
        delay += m_conditions.latency + random() * m_conditions.jitter;
    m_pending.push_back({now + delay, m_order++, std::move(event)});
    return true;
}
std::vector<NetEvent> NetworkSimulator::receive(double now)
{
    std::stable_sort(m_pending.begin(), m_pending.end(), [](const auto& a, const auto& b) {
        return a.due < b.due || (a.due == b.due && a.order < b.order);
    });
    std::vector<NetEvent> result;
    auto it = m_pending.begin();
    while (it != m_pending.end() && it->due <= now) {
        result.push_back(std::move(it->event));
        ++it;
    }
    m_pending.erase(m_pending.begin(), it);
    return result;
}
std::size_t NetworkSimulator::queued() const noexcept
{
    return m_pending.size();
}
std::uint64_t NetworkSimulator::dropped() const noexcept
{
    return m_dropped;
}
} // namespace ge::net
