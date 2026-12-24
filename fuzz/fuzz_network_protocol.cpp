// fuzz/fuzz_network_protocol.cpp
// M6-06: the whole Capstone A protocol under libFuzzer.
//
// Each input is used five ways:
//   1. as a raw UDP datagram to the pinned ENet parser (fuzz_enet_driver.c);
//   2. against every decoder directly (input bundles, snapshots with and
//      without a real baseline, welcome, RPC, clock, account files);
//   3. as an unauthenticated packet to a fresh dedicated server;
//   4. sealed with a valid session key, so mutations get past the AEAD and
//      reach the authenticated server dispatcher (then replayed and
//      corrupted);
//   5. sealed by the server's key into a joined NetworkClient, so the client's
//      welcome, snapshot and reconciliation paths see hostile servers too.
// Afterwards the authoritative state must still be inside the map and every
// counter in range; a violation aborts.
#include "gameplay/fps_map.h"
#include "net/session.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

extern "C" void ge_fuzz_enet_datagram(const unsigned char*, std::size_t);

namespace
{
using namespace ge;
using namespace ge::net;

class HarnessTransport final : public INetTransport
{
public:
    std::vector<NetEvent> incoming, outgoing;
    PeerId connect(std::string_view, std::uint16_t) override
    {
        incoming.push_back({EventKind::Connected, 1, Channel::Reliable, {}});
        return 1;
    }
    bool send(PeerId id, Channel channel, std::span<const std::uint8_t> bytes) override
    {
        outgoing.push_back({EventKind::Packet, id, channel, Bytes(bytes.begin(), bytes.end())});
        return true;
    }
    void disconnect(PeerId) override {}
    std::vector<NetEvent> poll() override
    {
        auto r = std::move(incoming);
        incoming.clear();
        return r;
    }
    void flush() override {}
    std::uint16_t port() const override
    {
        return 0;
    }
};

// A small flat arena: the fuzzer must not depend on cooked content.
std::shared_ptr<const gameplay::MapData> testMap()
{
    static const auto map = [] {
        auto m = std::make_shared<gameplay::MapData>();
        m->name = "fuzz";
        m->solids.push_back({"floor", {0.0f, -0.25f, 0.0f}, {20.0f, 0.25f, 20.0f}, {1, 0, 0, 0}});
        m->solids.push_back({"wall", {0.0f, 1.5f, 0.0f}, {1.0f, 1.5f, 4.0f}, {1, 0, 0, 0}});
        for (float z : {-4.0f, -2.0f, 0.0f, 2.0f, 4.0f}) {
            m->spawns[1].push_back({{-15.0f, 0.0f, z}, -1.5708f});
            m->spawns[2].push_back({{15.0f, 0.0f, z}, 1.5708f});
        }
        m->hasSite = true;
        m->siteCenter = {8.0f, 1.0f, -10.0f};
        m->siteHalfExtents = {3.0f, 1.0f, 3.0f};
        for (const glm::vec3 p : {glm::vec3(-14, 0, 0), glm::vec3(-5, 0, -8), glm::vec3(5, 0, -8),
                                  glm::vec3(8, 0, -10), glm::vec3(14, 0, 0)}) {
            m->waypoints.push_back({p, {}});
        }
        m->boundsMin = {-20.0f, -0.5f, -20.0f};
        m->boundsMax = {20.0f, 3.0f, 20.0f};
        gameplay::prepareMap(*m);
        return m;
    }();
    return map;
}

const Secret& accountKey()
{
    static const Secret key = [] {
        Secret k{};
        for (std::size_t i = 0; i < k.size(); ++i) {
            k[i] = static_cast<std::uint8_t>(i * 7 + 3);
        }
        return k;
    }();
    return key;
}

const ServerIdentity& identity()
{
    static const ServerIdentity id = [] {
        Secret seed{};
        seed[0] = 41;
        return ServerIdentity::fromSeed(seed);
    }();
    return id;
}

ServerConfig serverConfig()
{
    ServerConfig c;
    c.match = gameplay::MatchConfig::standard(64);
    c.match.buyTicks = 2;
    c.rotation = {"fuzz"};
    c.loadMap = [](std::string_view) { return testMap(); };
    c.accounts.add(1, accountKey());
    c.identity = identity();
    c.expectedPlayers = 1;
    c.allowSpectators = true;
    c.rconKey[0] = 23;
    return c;
}

void checkInvariants(const gameplay::CompetitiveMatch& match)
{
    for (const auto& [id, p] : match.state().players) {
        (void)id;
        const glm::vec3 feet = gameplay::pawnFeet(p.pawn);
        if ((p.pawn.alive && !match.map().inBounds(feet)) || p.health.health < 0.0f ||
            p.health.health > 100.0f || p.money < 0 || p.money > gameplay::kMaxMoney ||
            p.pawn.weapon().state.ammoInMagazine < 0) {
            std::abort();
        }
    }
}

const WorldSnapshot& baselineWorld()
{
    static const WorldSnapshot world = [] {
        gameplay::CompetitiveMatch m(testMap(), gameplay::MatchConfig::standard(64));
        m.fillBots();
        m.start();
        m.applyTick(m.collectBotInputs());
        WorldSnapshot w = captureMatch(m);
        w.sequence = 1;
        return w;
    }();
    return world;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if (size > maxPacketBytes) {
        return 0;
    }
    ge_fuzz_enet_datagram(data, size);
    const std::span<const std::uint8_t> bytes(data, size);

    // 2. Decoders.
    (void)decodeInputBundle(bytes);
    (void)decodeInput(bytes);
    (void)decodeWelcome(bytes);
    (void)decodeRpc(bytes);
    (void)decodeClock(bytes);
    (void)peekSnapshotHeader(bytes);
    (void)decodeSnapshot(fpsReplicationSchema(), bytes, nullptr);
    if (const auto s = decodeSnapshot(fpsReplicationSchema(), bytes, &baselineWorld())) {
        for (const auto& [id, e] : s->entities) {
            if (id == 0 || id >= kMaxNetEntityId ||
                e.lanes.size() != fpsReplicationSchema().totalLanes()) {
                std::abort();
            }
            (void)netPawn(e);
            (void)netOwner(e);
        }
    }
    try {
        (void)AccountDirectory::parse(std::string_view(reinterpret_cast<const char*>(data), size));
    } catch (const std::invalid_argument&) {
    }

    // 3. Unauthenticated server.
    auto transport = std::make_unique<HarnessTransport>();
    HarnessTransport* link = transport.get();
    DedicatedServer server(std::move(transport), serverConfig());
    link->incoming.push_back({EventKind::Connected, 1, Channel::Reliable, {}});
    link->incoming.push_back(
        {EventKind::Packet, 1, Channel::Reliable, Bytes(bytes.begin(), bytes.end())});
    link->incoming.push_back(
        {EventKind::Packet, 1, Channel::Snapshot, Bytes(bytes.begin(), bytes.end())});
    server.poll(0.0);
    link->incoming.push_back({EventKind::Disconnected, 1, Channel::Reliable, {}});

    // 4. Authenticated server.
    SecureSession client(ClientCredentials{1, accountKey(), identity().publicKey}, 0.0);
    link->incoming.push_back({EventKind::Connected, 2, Channel::Reliable, {}});
    server.poll(0.0);
    link->outgoing.clear();
    link->incoming.push_back({EventKind::Packet, 2, Channel::Reliable, client.hello()});
    server.poll(0.0);
    if (link->outgoing.empty()) {
        std::abort();
    }
    const auto proof = client.handshake(link->outgoing.back().bytes, 0.0);
    if (!proof) {
        std::abort();
    }
    link->incoming.push_back({EventKind::Packet, 2, Channel::Reliable, *proof});
    server.poll(0.0);
    link->incoming.push_back({EventKind::Packet, 2, Channel::Reliable,
                              client.seal(Channel::Reliable, encodeRpc({1, "join"}))});
    server.poll(0.01);
    if (size != 0) {
        const Channel channel = (data[0] == static_cast<std::uint8_t>(Message::Input))
                                    ? Channel::Snapshot
                                    : Channel::Reliable;
        Bytes sealed = client.seal(channel, bytes);
        if (!sealed.empty()) {
            link->incoming.push_back({EventKind::Packet, 2, channel, sealed});
            link->incoming.push_back({EventKind::Packet, 2, channel, sealed}); // replay
            sealed.back() ^= 1u;
            link->incoming.push_back({EventKind::Packet, 2, channel, sealed}); // forgery
        }
        server.poll(0.02);
    }
    for (unsigned i = 0; i < 6; ++i) {
        server.tick(0.03 + i / 64.0);
        checkInvariants(server.match());
    }

    // 5. A joined client facing a hostile, authenticated server.
    auto clientTransport = std::make_unique<HarnessTransport>();
    HarnessTransport* clientLink = clientTransport.get();
    ClientConfig cc;
    cc.credentials = {1, accountKey(), identity().publicKey};
    cc.loadMap = [](std::string_view) { return testMap(); };
    NetworkClient victim(std::move(clientTransport), cc);
    victim.connect("fuzz", 1);
    victim.poll(0.0); // connected: sends the hello
    AccountDirectory dir;
    dir.add(1, accountKey());
    SecureSession hostile(dir, identity(), 0.0);
    if (clientLink->outgoing.empty()) {
        std::abort();
    }
    const auto challenge = hostile.handshake(clientLink->outgoing.back().bytes, 0.0);
    if (!challenge) {
        std::abort();
    }
    clientLink->outgoing.clear();
    clientLink->incoming.push_back({EventKind::Packet, 1, Channel::Reliable, *challenge});
    victim.poll(0.0);
    // The client follows its proof with a sealed clock sample in the same
    // poll; the proof is the unsealed 33-byte type-3 message.
    const auto proofPacket = std::find_if(
        clientLink->outgoing.begin(), clientLink->outgoing.end(), [](const NetEvent& e) {
            return e.bytes.size() == SecureSession::kProofBytes && e.bytes[0] == 3;
        });
    if (proofPacket == clientLink->outgoing.end() || !hostile.handshake(proofPacket->bytes, 0.0)) {
        std::abort();
    }
    Welcome w;
    w.playerId = 1;
    w.mapHash = testMap()->contentHash;
    w.schemaHash = fpsReplicationSchema().hash();
    w.mapName = "fuzz";
    clientLink->incoming.push_back({EventKind::Packet, 1, Channel::Reliable,
                                    hostile.seal(Channel::Reliable, encodeWelcome(w))});
    victim.poll(0.01);
    if (size != 0) {
        clientLink->incoming.push_back(
            {EventKind::Packet, 1, Channel::Snapshot, hostile.seal(Channel::Snapshot, bytes)});
        clientLink->incoming.push_back(
            {EventKind::Packet, 1, Channel::Reliable, hostile.seal(Channel::Reliable, bytes)});
        victim.poll(0.02);
        InputCommand c;
        c.forward = 127;
        victim.sendCommand(c, 0.03);
        (void)victim.remotePawn(2, 0.03);
    }
    return 0;
}
