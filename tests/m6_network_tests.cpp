// tests/m6_network_tests.cpp
// Capstone A: networking, replication, prediction, lag compensation, demos
// and the competitive match on the real cooked map (M6-01 .. M6-09).
#include "assets/pak_archive.h"
#include "gameplay/competitive_match.h"
#include "gameplay/fps_map.h"
#include "net/client_bot.h"
#include "net/demo.h"
#include "net/fps_replication.h"
#include "net/lag_compensation.h"
#include "net/session.h"
#include "physics/character_controller.h"
#include "physics/physics_world.h"
#include "testing_framework.h"

#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <random>
#include <thread>

#if defined(__linux__)
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace ge;
using namespace ge::net;
using gameplay::CompetitiveMatch;
using gameplay::MatchConfig;
using gameplay::MatchPhase;

#ifndef GE_CAPSTONE_PAK
#error "GE_CAPSTONE_PAK must name the cooked capstone content"
#endif

namespace
{
#if defined(__linux__)
// Files this process has open, for checking that an object released one.
std::size_t openFileCount()
{
    std::size_t count = 0;
    for ([[maybe_unused]] const auto& entry :
         std::filesystem::directory_iterator("/proc/self/fd")) {
        ++count;
    }
    return count;
}
#endif

// --- Content -------------------------------------------------------------------

std::shared_ptr<const gameplay::MapData> loadMap(std::string_view path)
{
    static assets::PakArchive pak;
    static std::map<std::string, std::shared_ptr<const gameplay::MapData>> cache;
    if (!pak.isOpen()) {
        std::string err;
        REQUIRE(pak.openFromFile(GE_CAPSTONE_PAK, &err));
    }
    const std::string key(path);
    if (const auto it = cache.find(key); it != cache.end()) {
        return it->second;
    }
    auto map = std::make_shared<gameplay::MapData>();
    std::string err;
    if (!gameplay::loadMapFromPak(pak, path, *map, &err)) {
        std::printf("  map load failed: %s\n", err.c_str());
        return nullptr;
    }
    gameplay::prepareMap(*map);
    cache.emplace(key, map);
    return map;
}

MapLoader loader()
{
    return [](std::string_view p) { return loadMap(p); };
}

std::shared_ptr<const gameplay::MapData> switchyard()
{
    auto m = loadMap("maps/switchyard.level");
    REQUIRE(m != nullptr);
    return m;
}

MatchConfig quick(unsigned rate = 64)
{
    MatchConfig c = MatchConfig::standard(rate);
    c.roundsToWin = 2;
    c.buyTicks = rate / 2;
    c.buyWindowTicks = rate;
    c.roundTicks = rate * 50;
    c.bombTicks = rate * 20;
    c.roundEndTicks = rate / 2;
    c.plantTicks = rate * 2;
    c.defuseTicks = rate * 3;
    return c;
}

AccountDirectory accounts(unsigned n, std::vector<Secret>* keys = nullptr)
{
    AccountDirectory d;
    for (unsigned i = 1; i <= n; ++i) {
        Secret k = randomSecret();
        d.add(i, k);
        if (keys != nullptr) {
            keys->push_back(k);
        }
    }
    return d;
}

void establish(SecureSession& client, SecureSession& server)
{
    const auto challenge = server.handshake(client.hello(), 0.1);
    REQUIRE(challenge);
    const auto proof = client.handshake(*challenge, 0.2);
    REQUIRE(proof);
    REQUIRE(server.handshake(*proof, 0.3));
    REQUIRE(client.established());
    REQUIRE(server.established());
}

// --- In-process network ----------------------------------------------------------
//
// The snapshot channel goes through NetworkSimulator (latency, jitter, loss,
// reorder). The reliable channel gets latency but never loss: reliability is
// ENet's job, and the real-UDP proxy run covers ENet's retransmission.

struct Hub;

class LoopTransport final : public INetTransport
{
public:
    LoopTransport(Hub& hub, std::uint16_t port);
    ~LoopTransport() override;
    LoopTransport(const LoopTransport&) = delete;
    LoopTransport& operator=(const LoopTransport&) = delete;
    LoopTransport(LoopTransport&&) = delete;
    LoopTransport& operator=(LoopTransport&&) = delete;

    PeerId connect(std::string_view host, std::uint16_t port) override;
    bool send(PeerId peer, Channel channel, std::span<const std::uint8_t> bytes) override;
    void disconnect(PeerId peer) override;
    std::vector<NetEvent> poll() override;
    void flush() override {}
    std::uint16_t port() const override
    {
        return m_port;
    }

    struct Link {
        LoopTransport* other = nullptr;
        PeerId remote = 0;
        std::unique_ptr<NetworkSimulator> lossy;
        std::deque<std::pair<double, NetEvent>> reliable;
        double lastReliable = 0.0;
    };
    PeerId attach(LoopTransport* other, PeerId remote);
    void pump(double now);
    void receive(NetEvent e)
    {
        m_inbox.push_back(std::move(e));
    }
    std::uint64_t downstreamBytes = 0;

    Hub& m_hub;
    std::uint16_t m_port;
    PeerId m_next = 0;
    std::map<PeerId, Link> m_links;
    std::vector<NetEvent> m_inbox;
};

struct Hub {
    double now = 0.0;
    // When set, snapshot-channel packets sent from this port are dropped.
    std::uint16_t blackoutPort = 0;
    NetworkConditions conditions{};
    double reliableLatency = 0.0;
    std::uint64_t seed = 7;
    std::map<std::uint16_t, LoopTransport*> ports;
    std::uint16_t nextPort = 40000;
};

LoopTransport::LoopTransport(Hub& hub, std::uint16_t port)
    : m_hub(hub), m_port(port != 0 ? port : hub.nextPort++)
{
    m_hub.ports[m_port] = this;
}

LoopTransport::~LoopTransport()
{
    // Like a dropped UDP peer: the other end sees a disconnect.
    for (auto& [id, l] : m_links) {
        (void)id;
        if (l.other != nullptr) {
            l.other->receive({EventKind::Disconnected, l.remote, Channel::Reliable, {}});
            l.other->m_links.erase(l.remote);
        }
    }
    m_hub.ports.erase(m_port);
}

PeerId LoopTransport::attach(LoopTransport* other, PeerId remote)
{
    const PeerId id = ++m_next;
    Link link;
    link.other = other;
    link.remote = remote;
    link.lossy = std::make_unique<NetworkSimulator>(m_hub.conditions, m_hub.seed++);
    m_links.emplace(id, std::move(link));
    return id;
}

PeerId LoopTransport::connect(std::string_view, std::uint16_t port)
{
    const auto it = m_hub.ports.find(port);
    if (it == m_hub.ports.end()) {
        return 0;
    }
    LoopTransport* server = it->second;
    const PeerId mine = attach(server, 0);
    const PeerId theirs = server->attach(this, mine);
    m_links[mine].remote = theirs;
    receive({EventKind::Connected, mine, Channel::Reliable, {}});
    server->receive({EventKind::Connected, theirs, Channel::Reliable, {}});
    return mine;
}

bool LoopTransport::send(PeerId peer, Channel channel, std::span<const std::uint8_t> bytes)
{
    const auto it = m_links.find(peer);
    if (it == m_links.end() || bytes.empty() || bytes.size() > maxPacketBytes) {
        return false;
    }
    Link& l = it->second;
    downstreamBytes += bytes.size();
    NetEvent e{EventKind::Packet, l.remote, channel, Bytes(bytes.begin(), bytes.end())};
    if (channel == Channel::Snapshot) {
        if (m_hub.blackoutPort == m_port) {
            return true; // sent, and lost on the way
        }
        l.lossy->enqueue(m_hub.now, std::move(e));
    } else {
        const double due = std::max(l.lastReliable, m_hub.now + m_hub.reliableLatency);
        l.lastReliable = due;
        l.reliable.emplace_back(due, std::move(e));
    }
    return true;
}

void LoopTransport::disconnect(PeerId peer)
{
    const auto it = m_links.find(peer);
    if (it == m_links.end()) {
        return;
    }
    if (it->second.other != nullptr) {
        it->second.other->receive(
            {EventKind::Disconnected, it->second.remote, Channel::Reliable, {}});
        it->second.other->m_links.erase(it->second.remote);
    }
    receive({EventKind::Disconnected, peer, Channel::Reliable, {}});
    m_links.erase(it);
}

void LoopTransport::pump(double now)
{
    for (auto& [id, l] : m_links) {
        (void)id;
        for (NetEvent& e : l.lossy->receive(now)) {
            l.other->receive(std::move(e));
        }
        while (!l.reliable.empty() && l.reliable.front().first <= now) {
            l.other->receive(std::move(l.reliable.front().second));
            l.reliable.pop_front();
        }
    }
}

std::vector<NetEvent> LoopTransport::poll()
{
    for (auto& [port, t] : m_hub.ports) {
        (void)port;
        t->pump(m_hub.now);
    }
    std::vector<NetEvent> out = std::move(m_inbox);
    m_inbox.clear();
    return out;
}

struct NetRun {
    Hub hub;
    std::vector<Secret> keys;
    LoopTransport* serverTransport = nullptr;
    std::unique_ptr<DedicatedServer> server;
    std::vector<std::unique_ptr<NetworkClient>> clients;
    std::vector<ClientBot> bots;
    std::vector<bool> joined;
    unsigned tickRate = 64;

    NetRun(ServerConfig config, unsigned clientCount, NetworkConditions conditions,
           double reliableLatency)
    {
        hub.conditions = conditions;
        hub.reliableLatency = reliableLatency;
        tickRate = config.match.tickRate;
        config.accounts = accounts(10, &keys);
        config.loadMap = loader();
        auto st = std::make_unique<LoopTransport>(hub, 7777);
        serverTransport = st.get();
        server = std::make_unique<DedicatedServer>(std::move(st), std::move(config));
        for (unsigned i = 0; i < clientCount; ++i) {
            ClientConfig cc;
            cc.credentials.account = i + 1;
            cc.credentials.key = keys[i];
            cc.credentials.serverKey = server->identity().publicKey;
            cc.loadMap = loader();
            clients.push_back(std::make_unique<NetworkClient>(
                std::make_unique<LoopTransport>(hub, 0), std::move(cc)));
            REQUIRE(clients.back()->connect("loop", 7777));
            bots.emplace_back(0xAB00u + i);
            joined.push_back(false);
        }
    }

    // Advances `seconds` of simulated time at 1 ms resolution.
    void run(double seconds, const std::function<bool()>& until = {})
    {
        const double step = 1.0 / 1000.0;
        const double tickInterval = 1.0 / tickRate;
        double nextTick = hub.now;
        const double end = hub.now + seconds;
        while (hub.now < end) {
            server->poll(hub.now);
            if (hub.now >= nextTick) {
                server->tick(hub.now);
                nextTick += tickInterval;
            }
            for (std::size_t i = 0; i < clients.size(); ++i) {
                clients[i]->poll(hub.now);
                if (clients[i]->ready() && !joined[i]) {
                    joined[i] = clients[i]->requestJoin();
                }
                bots[i].update(*clients[i], hub.now);
            }
            if (until && until()) {
                return;
            }
            hub.now += step;
        }
    }

    bool allFinished() const
    {
        return std::all_of(clients.begin(), clients.end(), [](const auto& c) {
            const auto m = c->match();
            return m && static_cast<MatchPhase>(m->phase) == MatchPhase::Finished;
        });
    }
};

physics::PhysicsWorldConfig staticWorld()
{
    physics::PhysicsWorldConfig c;
    c.workerThreads = 1;
    c.maxBodies = 4096;
    c.maxBodyPairs = 4096;
    c.maxContactConstraints = 1024;
    c.tempAllocatorBytes = 1u << 20u;
    return c;
}

} // namespace

// =============================================================================
// M6-01 Transport and authentication
// =============================================================================

TEST_CASE("M6-01: per-account handshake authenticates both ends and binds the account")
{
    std::vector<Secret> keys;
    const AccountDirectory dir = accounts(3, &keys);
    const ServerIdentity id = ServerIdentity::generate();
    SecureSession client(ClientCredentials{2, keys[1], id.publicKey}, 0.0);
    SecureSession server(dir, id, 0.0);
    establish(client, server);
    CHECK(server.account() == 2);
    CHECK(client.serverIdentity() == id.publicKey);
    const auto sealed = client.seal(Channel::Reliable, Bytes{1, 2, 3});
    const auto opened = server.open(Channel::Reliable, sealed);
    REQUIRE(opened);
    CHECK(*opened == Bytes({1, 2, 3}));
}

TEST_CASE("M6-01: another account's key cannot authenticate as that account")
{
    std::vector<Secret> keys;
    const AccountDirectory dir = accounts(3, &keys);
    const ServerIdentity id = ServerIdentity::generate();
    // Account 1's key claiming to be account 2.
    SecureSession impostor(ClientCredentials{2, keys[0], std::nullopt}, 0.0);
    SecureSession server(dir, id, 0.0);
    const auto challenge = server.handshake(impostor.hello(), 0.1);
    REQUIRE(challenge);
    CHECK(!impostor.handshake(*challenge, 0.2)); // the server's proof does not verify
    CHECK(!impostor.established());
}

TEST_CASE("M6-01: an unknown account gets a decoy challenge and is then refused")
{
    std::vector<Secret> keys;
    const AccountDirectory dir = accounts(2, &keys);
    const ServerIdentity id = ServerIdentity::generate();
    SecureSession stranger(ClientCredentials{77, randomSecret(), std::nullopt}, 0.0);
    SecureSession server(dir, id, 0.0);
    const auto challenge = server.handshake(stranger.hello(), 0.1);
    REQUIRE(challenge);
    // Indistinguishable in shape from a real challenge, so accounts are not
    // enumerable through the handshake.
    CHECK(challenge->size() == SecureSession::kChallengeBytes);
    CHECK(!stranger.handshake(*challenge, 0.2));
    CHECK(!server.established());
}

TEST_CASE("M6-01: a pinned client refuses a server with a different identity")
{
    std::vector<Secret> keys;
    const AccountDirectory dir = accounts(1, &keys);
    const ServerIdentity real = ServerIdentity::generate();
    const ServerIdentity fake = ServerIdentity::generate();
    // The impostor server holds the account database (the stolen-database
    // case) but not the real signing key.
    SecureSession pinned(ClientCredentials{1, keys[0], real.publicKey}, 0.0);
    SecureSession impostor(dir, fake, 0.0);
    const auto challenge = impostor.handshake(pinned.hello(), 0.1);
    REQUIRE(challenge);
    CHECK(!pinned.handshake(*challenge, 0.2));
    // A forged signature under the right identity also fails.
    SecureSession pinned2(ClientCredentials{1, keys[0], real.publicKey}, 0.0);
    SecureSession impostor2(dir, fake, 0.0);
    auto forged = impostor2.handshake(pinned2.hello(), 0.1);
    REQUIRE(forged);
    std::copy(real.publicKey.begin(), real.publicKey.end(), forged->begin() + 33);
    CHECK(!pinned2.handshake(*forged, 0.2));
}

TEST_CASE("M6-01: handshakes expire and corrupted, replayed or misdirected records fail")
{
    std::vector<Secret> keys;
    const AccountDirectory dir = accounts(1, &keys);
    const ServerIdentity id = ServerIdentity::generate();
    SecureSession late(ClientCredentials{1, keys[0], std::nullopt}, 0.0);
    SecureSession expired(dir, id, 0.0);
    CHECK(!expired.handshake(late.hello(), 5.1));

    SecureSession c(ClientCredentials{1, keys[0], id.publicKey}, 0.0);
    SecureSession s(dir, id, 0.0);
    establish(c, s);
    const auto packet = c.seal(Channel::Snapshot, Bytes{1, 2, 3});
    REQUIRE(packet.size() == 3 + SecureSession::kSealOverhead);
    auto bad = packet;
    bad[bad.size() - 1] = static_cast<std::uint8_t>(bad[bad.size() - 1] ^ 1u);
    CHECK(!s.open(Channel::Snapshot, bad));
    CHECK(!s.open(Channel::Reliable, packet));
    CHECK(!c.open(Channel::Snapshot, packet));
    CHECK(s.open(Channel::Snapshot, packet));
    CHECK(!s.open(Channel::Snapshot, packet)); // replay
    // Reordering inside the 64-packet window is accepted once each.
    const auto first = c.seal(Channel::Snapshot, Bytes{1});
    const auto second = c.seal(Channel::Snapshot, Bytes{2});
    CHECK(s.open(Channel::Snapshot, second));
    CHECK(s.open(Channel::Snapshot, first));
    CHECK(!s.open(Channel::Snapshot, first));
}

TEST_CASE("M6-01: a low-order X25519 key with a valid account proof is still rejected")
{
    std::vector<Secret> keys;
    const AccountDirectory dir = accounts(1, &keys);
    const ServerIdentity id = ServerIdentity::generate();
    SecureSession server(dir, id, 0.0);
    // The account holder builds a hello with the all-zero (low-order) point.
    Bytes hello{1, 1, 0, 0, 0};
    hello.insert(hello.end(), 32, 0);
    const auto challenge = server.handshake(hello, 0.0);
    REQUIRE(challenge);
    Bytes t{'G', 'E', '6', 2, 3, 1, 0, 0, 0};
    t.insert(t.end(), 32, 0);
    t.insert(t.end(), challenge->begin() + 1, challenge->begin() + 33);
    t.insert(t.end(), challenge->begin() + 33, challenge->begin() + 65);
    Secret proof{};
    unsigned length = 0;
    REQUIRE(HMAC(EVP_sha256(), keys[0].data(), 32, t.data(), t.size(), proof.data(), &length) !=
            nullptr);
    Bytes response{3};
    response.insert(response.end(), proof.begin(), proof.end());
    CHECK(!server.handshake(response, 0.0));
    CHECK(!server.established());
}

TEST_CASE("M6-01: account files parse strictly")
{
    const std::string key = secretToHex(randomSecret());
    const AccountDirectory d =
        AccountDirectory::parse("# players\n1 " + key + "\n\n  7\t" + key + "\r\n");
    CHECK(d.size() == 2);
    CHECK(d.find(7) != nullptr);
    bool threw = false;
    const std::vector<std::string> bads = {"0 " + key, "1 " + key + "\n1 " + key,
                                           "x " + key, "1 zz",
                                           "1",        "1 " + std::string(64, '0')};
    for (const std::string& bad : bads) {
        threw = false;
        try {
            (void)AccountDirectory::parse(bad);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
    }
}

TEST_CASE("M6-01: the seeded network simulator is reproducible and bounded")
{
    NetworkSimulator a({0.05, 0.01, 0.02, 0.05}, 17);
    NetworkSimulator b({0.05, 0.01, 0.02, 0.05}, 17);
    for (unsigned i = 0; i < 2000; ++i) {
        Bytes bytes{static_cast<std::uint8_t>(i)};
        a.enqueue(i * 0.001, {EventKind::Packet, i, Channel::Snapshot, bytes});
        b.enqueue(i * 0.001, {EventKind::Packet, i, Channel::Snapshot, bytes});
    }
    const auto ra = a.receive(10.0);
    const auto rb = b.receive(10.0);
    REQUIRE(ra.size() == rb.size());
    CHECK(ra.size() > 1900 && ra.size() < 1990);
    bool reordered = false;
    for (std::size_t i = 1; i < ra.size(); ++i) {
        reordered = reordered || ra[i].peer < ra[i - 1].peer;
        CHECK(ra[i].peer == rb[i].peer);
    }
    CHECK(reordered);
}

// =============================================================================
// M6-03 Replication
// =============================================================================

TEST_CASE("M6-03: the schema round-trips reflected components through quantized lanes")
{
    const ReplicationSchema& schema = fpsReplicationSchema();
    CHECK(schema.components().size() == 5);
    NetPawn p;
    p.feet = {12.3456f, 1.7f, -20.25f};
    p.yaw = 1.25f;
    p.pitch = -0.3f;
    p.speed = 0.5f;
    p.phase = 0.75f;
    p.weapon = 3;
    p.shots = 12345;
    p.alive = true;
    NetEntity e;
    e.id = 5;
    e.lanes.assign(schema.totalLanes(), 0);
    const auto& c = schema.components()[kNetPawn];
    e.mask = 1u << kNetPawn;
    schema.capture(kNetPawn, &p, std::span<std::int64_t>(e.lanes).subspan(c.firstLane, c.lanes));
    const auto back = netPawn(e);
    REQUIRE(back);
    CHECK(std::abs(back->feet.x - p.feet.x) <= 1.0f / 512.0f);
    CHECK(std::abs(back->feet.z - p.feet.z) <= 1.0f / 512.0f);
    CHECK(std::abs(back->pitch - p.pitch) < 2.0e-4f);
    CHECK(back->weapon == 3 && back->shots == 12345 && back->alive);

    // The owner component is exact: a full PawnState survives bit for bit.
    gameplay::PawnState pawn;
    pawn.motion.position = {1.0f / 3.0f, 0.9f, -7.125f};
    pawn.motion.velocity = {0.1f, -2.0f, 3.3f};
    pawn.aimPunch = 0.0123f;
    pawn.slots[0] = gameplay::makeWeaponSlot(gameplay::WeaponId::Rifle);
    pawn.slots[0].state.cooldownRemaining = 0.0731f;
    pawn.slots[1] = gameplay::makeWeaponSlot(gameplay::WeaponId::Pistol);
    pawn.activeSlot = 0;
    pawn.rng = 0xDEADBEEFu;
    pawn.alive = true;
    NetEntity o = e;
    const NetOwner owner = toNetOwner(pawn, 42);
    const auto& oc = schema.components()[kNetOwner];
    o.mask |= 1u << kNetOwner;
    schema.capture(kNetOwner, &owner,
                   std::span<std::int64_t>(o.lanes).subspan(oc.firstLane, oc.lanes));
    const auto decoded = netOwner(o);
    REQUIRE(decoded);
    CHECK(decoded->epoch == 42);
    CHECK(gameplay::bitwiseEqual(fromNetOwner(*decoded), pawn));

    bool threw = false;
    try {
        ReplicationSchema bad;
        bad.component(*schema.components()[0].type, Audience::Everyone)
            .field("yaw", FieldCodec::Bool);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(schema.hash() == fpsReplicationSchema().hash());
}

TEST_CASE("M6-03: deltas against acknowledged baselines reproduce the world exactly")
{
    auto match = std::make_unique<CompetitiveMatch>(switchyard(), quick());
    match->fillBots();
    match->start();
    PriorityAccumulator priorities;
    SnapshotHistory history;
    const WorldSnapshot* baseline = nullptr;
    std::size_t fullBytes = 0;
    std::size_t deltaBytes = 0;
    for (std::uint32_t seq = 1; seq <= 200; ++seq) {
        match->applyTick(match->collectBotInputs());
        WorldSnapshot world = viewerSnapshot(*match, captureMatch(*match), 1, false);
        world.sequence = seq;
        world.inputAck = seq * 3;
        world.inputQueue = 2;
        SnapshotEncodeOptions unlimited;
        unlimited.payloadBudget = maxPacketBytes;
        const SnapshotEncodeResult r =
            encodeSnapshot(fpsReplicationSchema(), world, baseline, priorities, unlimited);
        REQUIRE(r.deferred == 0);
        const auto decoded = decodeSnapshot(fpsReplicationSchema(), r.bytes, baseline);
        REQUIRE(decoded);
        CHECK(decoded->entities == world.entities);
        CHECK(decoded->inputAck == world.inputAck && decoded->inputQueue == 2);
        CHECK(worldHash(*decoded) == worldHash(r.sent));
        (seq == 1 ? fullBytes : deltaBytes) += r.bytes.size();
        history.remember(r.sent);
        // Acknowledge every other snapshot: deltas span a missing one.
        if (seq % 2 == 1) {
            history.acknowledge(seq);
        }
        baseline = history.acknowledged();
    }
    CHECK(deltaBytes / 199 < fullBytes / 2); // deltas are much smaller than the full world
    std::printf("  full world %zu bytes, mean delta %zu bytes\n", fullBytes, deltaBytes / 199);
    // A delta against a baseline the client does not hold is refused.
    WorldSnapshot w = viewerSnapshot(*match, captureMatch(*match), 1, false);
    w.sequence = 500;
    const auto r = encodeSnapshot(fpsReplicationSchema(), w, history.acknowledged(), priorities);
    CHECK(!decodeSnapshot(fpsReplicationSchema(), r.bytes, nullptr));
}

TEST_CASE("M6-03: the byte budget defers by priority without starving or losing an entity")
{
    auto match = std::make_unique<CompetitiveMatch>(switchyard(), quick());
    match->fillBots();
    match->start();
    for (int i = 0; i < 64; ++i) {
        match->applyTick(match->collectBotInputs());
    }
    PriorityAccumulator priorities;
    WorldSnapshot client; // what the client holds
    const WorldSnapshot* baseline = nullptr;
    WorldSnapshot sentRecord;
    std::map<std::uint32_t, unsigned> sentCount;
    std::map<std::uint32_t, unsigned> stale; // consecutive snapshots out of date
    unsigned worstStale = 0;
    std::size_t deferred = 0;
    std::size_t totalBytes = 0;
    for (std::uint32_t seq = 1; seq <= 240; ++seq) {
        match->applyTick(match->collectBotInputs());
        WorldSnapshot world = viewerSnapshot(*match, captureMatch(*match), 1, false);
        world.sequence = seq;
        SnapshotEncodeOptions tight;
        tight.payloadBudget = 64;
        tight.priority = [&](const NetEntity& e) { return fpsPriority(*match, 1, e); };
        tight.critical = [](const NetEntity& e) { return e.id == kMatchEntityId || e.id == 1; };
        const SnapshotEncodeResult r =
            encodeSnapshot(fpsReplicationSchema(), world, baseline, priorities, tight);
        // Critical entities and the single top-priority entity may exceed the
        // budget; nothing may exceed one sealed datagram.
        CHECK(r.bytes.size() <= maxPacketBytes - SecureSession::kSealOverhead);
        totalBytes += r.bytes.size();
        const auto decoded = decodeSnapshot(fpsReplicationSchema(), r.bytes, baseline);
        REQUIRE(decoded);
        CHECK(decoded->entities == r.sent.entities);
        for (const auto& [id, e] : r.sent.entities) {
            const auto before = sentRecord.entities.find(id);
            if (before == sentRecord.entities.end() || !(before->second == e)) {
                ++sentCount[id];
            }
        }
        sentRecord = r.sent;
        client = *decoded;
        baseline = &sentRecord; // an immediately acknowledging client
        deferred += r.deferred;
        for (const auto& [id, e] : world.entities) {
            const auto held = client.entities.find(id);
            const bool current = held != client.entities.end() && held->second == e;
            stale[id] = current ? 0u : stale[id] + 1u;
            if (seq > 30) {
                worstStale = std::max(worstStale, stale[id]);
            }
        }
    }
    // The budget really bound (entities waited), yet no entity starved: the
    // accumulated priority sends even the least important one within a few
    // snapshots, and every entity the viewer may see reached the client.
    CHECK(deferred > 100);
    CHECK(worstStale <= 12);
    CHECK(totalBytes / 240 <= kSnapshotHeaderBytes + 64 + 120);
    const WorldSnapshot finalView = viewerSnapshot(*match, captureMatch(*match), 1, false);
    for (const auto& [id, e] : finalView.entities) {
        (void)e;
        CHECK(client.entities.contains(id));
        CHECK(sentCount[id] >= 1);
    }
    std::printf("  deferred %zu entity updates over 240 snapshots; worst staleness %u\n", deferred,
                worstStale);
}

TEST_CASE("M6-03: relevance culls enemies behind walls and audiences strip private state")
{
    auto match = std::make_unique<CompetitiveMatch>(switchyard(), quick());
    REQUIRE(match->join(1, false, gameplay::kAttackers));
    REQUIRE(match->join(2, false, gameplay::kDefenders));
    REQUIRE(match->join(3, false, gameplay::kAttackers));
    match->start();
    match->applyTick({});
    // The spawns face each other across the warehouse and dividers.
    CHECK(!match->canSee(1, 2));
    CHECK(match->canSee(1, 3)); // teammates are always relevant
    const WorldSnapshot world = captureMatch(*match);
    const WorldSnapshot view = viewerSnapshot(*match, world, 1, false);
    CHECK(view.entities.contains(1));
    CHECK(view.entities.contains(3));
    CHECK(!view.entities.contains(2));
    CHECK(view.entities.contains(kScoreEntityBase + 2)); // the scoreboard row stays
    CHECK(view.entities.at(1).has(kNetOwner));
    CHECK(!view.entities.at(3).has(kNetOwner)); // a teammate's prediction state is private
    CHECK(view.entities.at(3).has(kNetVitals)); // ... but its health is team-visible
    const WorldSnapshot spectator = viewerSnapshot(*match, world, 0, true);
    CHECK(spectator.entities.contains(2));
    CHECK(!spectator.entities.at(2).has(kNetOwner));
}

// =============================================================================
// M6-04 Prediction
// =============================================================================

TEST_CASE("M6-04: restore-update-capture is bit-identical across independent worlds")
{
    const auto map = switchyard();
    physics::PhysicsWorld serverWorld(staticWorld());
    physics::PhysicsWorld clientWorld(staticWorld());
    gameplay::buildMapPhysics(*map, serverWorld);
    gameplay::buildMapPhysics(*map, clientWorld);
    physics::CharacterController serverCtl(serverWorld, gameplay::fpsCharacterConfig());
    physics::CharacterController clientCtl(clientWorld, gameplay::fpsCharacterConfig());
    // Different histories: the scratch controllers start in different places.
    REQUIRE(serverCtl.spawn(glm::dvec3(map->spawns[1][0].feet), 0.0f));
    REQUIRE(clientCtl.spawn(glm::dvec3(map->spawns[2][3].feet), 1.0f));
    gameplay::PawnState a;
    a.slots[1] = gameplay::makeWeaponSlot(gameplay::WeaponId::Pistol);
    a.slots[0] = gameplay::makeWeaponSlot(gameplay::WeaponId::Rifle);
    gameplay::spawnPawn(a, serverCtl, map->spawns[1][0].feet, map->spawns[1][0].yaw);
    gameplay::PawnState b = a;
    std::mt19937 rng(9); // NOLINT(bugprone-random-generator-seed): reproducible
    unsigned shots = 0;
    for (std::uint32_t i = 1; i <= 1500; ++i) {
        InputCommand c;
        c.sequence = i;
        c.forward = static_cast<std::int8_t>(static_cast<int>(rng() % 3) * 127 - 127);
        c.side = static_cast<std::int8_t>(static_cast<int>(rng() % 3) * 127 - 127);
        c.yaw = static_cast<std::uint16_t>(rng());
        c.pitch = static_cast<std::int16_t>(static_cast<int>(rng() % 8000) - 4000);
        c.buttons =
            static_cast<std::uint16_t>(rng() & (unsigned{button::fire} | button::jump |
                                                button::crouch | button::walk | button::use));
        if (rng() % 97 == 0) {
            c.buttons |= (rng() & 1u) != 0 ? button::primary : button::secondary;
        }
        if (rng() % 151 == 0) {
            c.buttons |= button::reload;
        }
        const auto ra = gameplay::stepPawn(a, c, serverCtl, 1.0f / 64.0f);
        const auto rb = gameplay::stepPawn(b, c, clientCtl, 1.0f / 64.0f);
        REQUIRE(gameplay::bitwiseEqual(a, b));
        REQUIRE(ra.shots.size() == rb.shots.size());
        for (std::size_t s = 0; s < ra.shots.size(); ++s) {
            CHECK(ra.shots[s].direction == rb.shots[s].direction);
        }
        shots += static_cast<unsigned>(ra.shots.size());
    }
    CHECK(shots > 20);
    // The pawn actually moved through the map and stayed in it.
    CHECK(glm::distance(gameplay::pawnFeet(a), map->spawns[1][0].feet) > 1.0f);
    CHECK(map->inBounds(gameplay::pawnFeet(a)));
}

TEST_CASE("M6-04: integer-turn trigonometry matches the C library closely")
{
    float worst = 0.0f;
    for (std::uint32_t u = 0; u < 65536; u += 7) {
        const float yaw = yawRadians(static_cast<std::uint16_t>(u));
        const glm::vec3 d = gameplay::aimDirection(yaw, 0.0f);
        worst = std::max(worst, std::abs(d.x + std::sin(yaw)));
        worst = std::max(worst, std::abs(d.z + std::cos(yaw)));
    }
    CHECK(worst < 2.0e-6f);
    CHECK(yawUnits(yawRadians(12345)) == 12345);
    CHECK(pitchUnits(pitchRadians(-16000)) == -16000);
    CHECK(pitchRadians(30000) == pitchRadians(kMaxPitchUnits));
}

TEST_CASE("M6-04: clock sync and adaptive interpolation behave under jitter")
{
    ClockSync clock;
    CHECK(clock.sample(1.0, 11.05, 1.1));
    CHECK(std::abs(clock.serverTime(2.0) - 12.0) < 1.0e-9);
    CHECK(!clock.sample(2.0, 0.0, 1.0));
    CHECK(!clock.sample(std::numeric_limits<double>::quiet_NaN(), 0.0, 1.0));

    AdaptiveDelay steady;
    AdaptiveDelay jittery;
    std::mt19937 rng(3); // NOLINT(bugprone-random-generator-seed): reproducible
    for (int i = 0; i < 200; ++i) {
        const double t = i / 32.0;
        steady.observe(t, t + 0.05);
        jittery.observe(t, t + 0.05 + static_cast<double>(rng() % 40) / 1000.0);
    }
    CHECK(steady.delay() < 0.07);
    CHECK(jittery.delay() > steady.delay() + 0.01);
    CHECK(jittery.delay() <= 0.25);

    InterpolationBuffer<NetPawn> buffer(lerpPawn);
    NetPawn a;
    a.yaw = 6.2f;
    NetPawn b;
    b.feet = {2.0f, 0.0f, 0.0f};
    b.yaw = 0.1f;
    CHECK(buffer.push(1.0, a));
    CHECK(buffer.push(2.0, b));
    CHECK(!buffer.push(1.5, a));
    const auto mid = buffer.sample(1.5);
    REQUIRE(mid);
    CHECK(std::abs(mid->feet.x - 1.0f) < 1.0e-5f);
    CHECK(mid->yaw > 6.2f || mid->yaw < 0.1f); // the short way round
    const auto late = buffer.sample(9.0);
    REQUIRE(late);
    CHECK(late->feet.x == 2.0f); // holds, never extrapolates
}

// =============================================================================
// M6-05 Lag compensation and hitboxes
// =============================================================================

TEST_CASE("M6-05: animated hitboxes follow stance, gait and aim")
{
    gameplay::HumanoidPoseInput in;
    const auto standing = gameplay::poseHumanoid(in);
    in.crouchAmount = 1.0f;
    const auto crouched = gameplay::poseHumanoid(in);
    CHECK(gameplay::humanoidHeadCenter(standing).y > 1.6f);
    CHECK(gameplay::humanoidHeadCenter(standing).y < 1.9f);
    CHECK(gameplay::humanoidHeadCenter(crouched).y <
          gameplay::humanoidHeadCenter(standing).y - 0.3f);
    in.crouchAmount = 0.0f;
    in.speedFraction = 1.0f;
    in.phase = 0.25f;
    const auto stride = gameplay::poseHumanoid(in);
    in.phase = 0.75f;
    const auto other = gameplay::poseHumanoid(in);
    // The left foot swings forward (-Z) in one half of the cycle and back in the other.
    CHECK(stride.hitboxes[8].b.z < other.hitboxes[8].b.z - 0.2f);
    for (const auto& c : stride.hitboxes) {
        CHECK(c.a.y > -0.05f && c.b.y > -0.05f);
    }
    in.yaw = std::numbers::pi_v<float> / 2.0f; // facing -X: the weapon hands point that way
    const auto turned = gameplay::poseHumanoid(in);
    CHECK(turned.hitboxes[6].b.x < -0.15f);
    in.pitch = 0.6f; // looking up tips the head back, towards +X
    const auto aiming = gameplay::poseHumanoid(in);
    CHECK(gameplay::humanoidHeadCenter(aiming).x > gameplay::humanoidHeadCenter(turned).x + 0.02f);

    const gameplay::HitCapsule capsule{
        {0.0f, 0.0f, -5.0f}, {0.0f, 1.0f, -5.0f}, 0.25f, gameplay::HitRegion::Chest};
    const auto hit = gameplay::rayCapsule({0, 0.5f, 0}, {0, 0, -1}, capsule, 100.0f);
    REQUIRE(hit);
    CHECK(std::abs(*hit - 4.75f) < 1.0e-4f);
    CHECK(!gameplay::rayCapsule({0, 0.5f, 0}, {0, 0, 1}, capsule, 100.0f));
    CHECK(!gameplay::rayCapsule({0, 0.5f, 0}, {0, 0, -1}, capsule, 4.0f));
    CHECK(gameplay::rayCapsule({0, 1.2f, 0}, {0, 0, -1}, capsule, 100.0f)); // the top cap
    CHECK(gameplay::hitRegionMultiplier(gameplay::HitRegion::Head) > 3.0f);
}

TEST_CASE(
    "M6-05: a rewound shot hits where the target was, walls occlude, and the window is bounded")
{
    LagCompensationHistory history(64, 0.2);
    CHECK(history.windowTicks() == 13);
    gameplay::HumanoidPoseInput in;
    for (std::uint32_t t = 0; t <= 20; ++t) {
        in.feet = {static_cast<float>(t) * 0.1f, 0.0f, -10.0f}; // walks +X
        history.record(t, {{2, gameplay::kDefenders, gameplay::poseHumanoid(in).hitboxes}});
    }
    const glm::vec3 eye(1.0f, 1.2f, 0.0f); // aims at where the target was at tick 10
    const glm::vec3 dir(0.0f, 0.0f, -1.0f);
    const auto noWall = [](const glm::vec3&, const glm::vec3&, float limit) { return limit; };
    const auto past = history.trace(10.0, 20, eye, dir, 100.0f, 1, {}, noWall);
    REQUIRE(past);
    CHECK(past->player == 2);
    CHECK(!history.trace(20.0, 20, eye, dir, 100.0f, 1, {}, noWall)); // it has moved on
    // Interpolation between ticks: a view of 10.5 sees the body 5 cm further on.
    const auto between = history.rewind(2, 10.5);
    REQUIRE(between);
    CHECK(std::abs(between->at(2).a.x - 1.05f) < 1.0e-4f);
    // A wall at 5 m occludes the 10 m target.
    const auto wall = [](const glm::vec3&, const glm::vec3&, float) { return 5.0f; };
    CHECK(!history.trace(10.0, 20, eye, dir, 100.0f, 1, {}, wall));
    // Teammates are skipped; views outside the window are refused.
    CHECK(!history.trace(
        10.0, 20, eye, dir, 100.0f, 1,
        [](const RecordedHitboxes& r) { return r.team == gameplay::kDefenders; }, noWall));
    CHECK(!history.accepts(5.0, 20));
    CHECK(!history.accepts(21.0, 20));
    CHECK(history.accepts(7.0, 20));
    bool threw = false;
    try {
        LagCompensationHistory tooLong(64, 0.3);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

// =============================================================================
// M6-06 Strict decoding and abuse resistance
// =============================================================================

TEST_CASE("M6-06: input, welcome and RPC decoders reject every malformed packet")
{
    InputBundle b;
    b.snapshotAck = 9;
    for (std::uint32_t s = 10; s < 14; ++s) {
        InputCommand c;
        c.sequence = s;
        c.forward = 127;
        c.side = -127;
        c.pitch = -100;
        c.buttons = button::fire | button::jump;
        b.commands.push_back(c);
    }
    const Bytes good = encodeInputBundle(b);
    REQUIRE(good.size() == 6 + 4 * kInputBytes);
    const auto back = decodeInputBundle(good);
    REQUIRE(back);
    CHECK(back->commands == b.commands);
    for (std::size_t n = 0; n < good.size(); ++n) {
        CHECK(!decodeInputBundle(std::span(good).first(n)));
    }
    Bytes trailing = good;
    trailing.push_back(0);
    CHECK(!decodeInputBundle(trailing));
    Bytes gap(good.begin(), good.end());
    gap.at(6 + kInputBytes) = static_cast<std::uint8_t>(gap.at(6 + kInputBytes) ^ 0x01u);
    CHECK(!decodeInputBundle(gap)); // the second command's sequence no longer follows
    Bytes flags(good.begin(), good.end());
    flags.at(6 + kInputBytes - 1) = 0xFF; // undefined button bits
    CHECK(!decodeInputBundle(flags));
    InputCommand pitch = b.commands[0];
    pitch.pitch = kMaxPitchUnits + 1;
    CHECK(!validInput(pitch));
    InputCommand forward = b.commands[0];
    forward.forward = -128;
    CHECK(!validInput(forward));

    Welcome w;
    w.playerId = 3;
    w.mapName = "maps/switchyard.level";
    const Bytes wb = encodeWelcome(w);
    CHECK(decodeWelcome(wb));
    for (std::size_t n = 0; n < wb.size(); ++n) {
        CHECK(!decodeWelcome(std::span(wb).first(n)));
    }
    Welcome inconsistent = w;
    inconsistent.spectator = true; // a spectator with a player id
    CHECK(!decodeWelcome(encodeWelcome(inconsistent)));
    Bytes rpc = encodeRpc({1, "buy rifle"});
    rpc.back() = 0x07;
    CHECK(!decodeRpc(rpc));
    bool threw = false;
    try {
        (void)encodeRpc({1, std::string(513, 'a')});
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

TEST_CASE("M6-06: random bytes never decode into an out-of-range world")
{
    std::mt19937 rng(77); // NOLINT(bugprone-random-generator-seed): reproducible
    const auto match = std::make_unique<CompetitiveMatch>(switchyard(), quick());
    match->fillBots();
    match->start();
    match->applyTick(match->collectBotInputs());
    WorldSnapshot world = captureMatch(*match);
    world.sequence = 1;
    PriorityAccumulator p;
    const Bytes valid = encodeSnapshot(fpsReplicationSchema(), world, nullptr, p).bytes;
    unsigned accepted = 0;
    for (int i = 0; i < 20000; ++i) {
        Bytes mutated = valid;
        const int flips = 1 + static_cast<int>(rng() % 8);
        for (int f = 0; f < flips; ++f) {
            mutated[rng() % mutated.size()] ^= static_cast<std::uint8_t>(1u << (rng() % 8));
        }
        if (rng() % 4 == 0) {
            mutated.resize(rng() % mutated.size());
        }
        const auto decoded = decodeSnapshot(fpsReplicationSchema(), mutated, nullptr);
        if (!decoded) {
            continue;
        }
        ++accepted;
        for (const auto& [id, e] : decoded->entities) {
            (void)id;
            for (std::size_t c = 0; c < fpsReplicationSchema().components().size(); ++c) {
                const auto& rc = fpsReplicationSchema().components()[c];
                if (e.has(c)) {
                    CHECK(fpsReplicationSchema().validLanes(
                        c, std::span<const std::int64_t>(e.lanes).subspan(rc.firstLane, rc.lanes)));
                }
            }
        }
    }
    CHECK(accepted < 20000);
}

TEST_CASE("M6-06: a flooding client cannot move faster than the tick rate")
{
    ServerConfig config;
    config.match = quick();
    config.expectedPlayers = 1;
    NetRun run(config, 1, {}, 0.0);
    run.run(3.0, [&] { return run.clients[0]->inGame() && run.server->started(); });
    REQUIRE(run.clients[0]->inGame());
    run.run(1.0);
    // Push 64 extra commands at once, far ahead of the clock.
    NetworkClient& c = *run.clients[0];
    const std::uint64_t before = run.server->stats().commandsApplied;
    const std::uint64_t rejectedBefore = run.server->stats().rejected;
    for (int i = 0; i < 64; ++i) {
        InputCommand cmd;
        cmd.forward = 127;
        c.sendCommand(cmd, run.hub.now);
    }
    const std::uint32_t tickBefore = run.server->match().tick();
    run.run(0.5);
    const std::uint64_t applied = run.server->stats().commandsApplied - before;
    const std::uint32_t ticks = run.server->match().tick() - tickBefore;
    // The burst drains, but never faster than the token bucket allows: one
    // command per tick plus a four-command burst. The queue cap refused the
    // rest of the flood.
    CHECK(ticks >= 30);
    CHECK(applied <= ticks + 4);
    CHECK(applied >= ticks);
    CHECK(run.server->stats().rejected > rejectedBefore);
}

// =============================================================================
// M6-07 Demos
// =============================================================================

TEST_CASE("M6-07: a recorded bot match replays bit-for-bit and seeks both ways")
{
    const auto path = std::filesystem::temp_directory_path() / "ge-m6-capstone.gedemo";
    std::uint64_t finalHash = 0;
    std::uint64_t midHash = 0;
    std::uint32_t midTick = 0;
    {
        CompetitiveMatch match(switchyard(), quick());
#if defined(__linux__)
        const std::size_t filesBeforeWriter = openFileCount();
#endif
        DemoWriter writer(path, match, "maps/switchyard.level");
        match.fillBots();
        for (const auto& [id, p] : match.state().players) {
            writer.join(id, p.bot, p.team);
        }
        match.start();
        writer.start();
        while (match.phase() != MatchPhase::Finished && match.tick() < 64 * 400) {
            gameplay::TickInputs in = match.collectBotInputs();
            match.applyTick(in);
            writer.tick(in, match.stateHash());
            if (match.tick() == 64 * 25) {
                midHash = match.stateHash();
                midTick = match.tick();
            }
        }
        REQUIRE(match.phase() == MatchPhase::Finished);
        writer.finish();
#if defined(__linux__)
        // A finished recording releases its file while the writer lives on, as
        // a server's does until its next match: Windows cannot delete or
        // replace a file that another handle still has open.
        CHECK(openFileCount() == filesBeforeWriter);
#endif
        finalHash = match.stateHash();
    }
    const PlaybackResult r = playDemo(path, loader());
    CHECK(r.finished);
    CHECK(r.finalHash == finalHash);
    CHECK(r.frames > std::uint64_t{64} * 20);

    {
        // Scoped: the player reads the file as it seeks, and it must be closed
        // before the file is rewritten and removed below (Windows).
        DemoPlayer player(path, loader());
        player.seek(midTick + 640);
        player.seek(midTick); // backwards through a checkpoint
        CHECK(player.tick() == midTick);
        CHECK(player.match().stateHash() == midHash);
        player.seek(0xFFFFFFFFu);
        CHECK(player.atEnd());
        CHECK(player.match().stateHash() == finalHash);
    }

    // Any single corrupted byte in the body fails playback.
    std::string bytes;
    {
        // An explicit size and read(): GCC's Release -Wnull-dereference flags
        // the istreambuf_iterator copy as a potential null dereference.
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        REQUIRE(in);
        bytes.resize(static_cast<std::size_t>(in.tellg()));
        in.seekg(0);
        in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        REQUIRE(in);
    }
    std::string corrupt = bytes;
    corrupt[corrupt.size() / 2] =
        static_cast<char>(static_cast<unsigned char>(corrupt[corrupt.size() / 2]) ^ 0x10u);
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << corrupt;
    }
    bool failed = false;
    try {
        (void)playDemo(path, loader());
    } catch (const std::runtime_error&) {
        failed = true;
    }
    CHECK(failed);
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << bytes.substr(0, bytes.size() - 5);
    }
    failed = false;
    try {
        (void)playDemo(path, loader());
    } catch (const std::runtime_error&) {
        failed = true;
    }
    CHECK(failed);
    std::filesystem::remove(path);
}

// =============================================================================
// M6-08 Map and match
// =============================================================================

TEST_CASE("M6-08: both cooked maps load, link and connect every spawn to the site")
{
    for (const char* name : {"maps/switchyard.level", "maps/depot.level"}) {
        const auto map = loadMap(name);
        REQUIRE(map != nullptr);
        CHECK(map->spawns[1].size() == 5);
        CHECK(map->spawns[2].size() == 5);
        CHECK(map->hasSite);
        CHECK(map->solids.size() > 10);
        physics::PhysicsWorld world(staticWorld());
        CHECK(gameplay::buildMapPhysics(*map, world) == map->solids.size());
        const int site = gameplay::nearestWaypoint(*map, map->siteCenter, &world);
        REQUIRE(site >= 0);
        for (int team = 1; team <= 2; ++team) {
            for (const auto& spawn : map->spawns[static_cast<std::size_t>(team)]) {
                // Nothing solid where a standing character spawns.
                const physics::ShapeDesc capsule = physics::ShapeDesc::capsule(0.35f, 0.55f);
                CHECK(!world.overlapsAny(capsule, glm::dvec3(spawn.feet) + glm::dvec3(0, 0.95, 0),
                                         glm::quat(1, 0, 0, 0)));
                const int start = gameplay::nearestWaypoint(*map, spawn.feet, &world);
                REQUIRE(start >= 0);
                CHECK(!gameplay::findPath(*map, static_cast<std::uint16_t>(start),
                                          static_cast<std::uint16_t>(site))
                           .empty());
            }
        }
    }
    CHECK(loadMap("maps/switchyard.level")->contentHash !=
          loadMap("maps/depot.level")->contentHash);
}

TEST_CASE("M6-08: ten bots finish a deterministic match at 64 and 128 Hz with an economy")
{
    for (unsigned rate : {64u, 128u}) {
        std::uint64_t hashes[2] = {0, 0};
        for (int run = 0; run < 2; ++run) {
            CompetitiveMatch match(switchyard(), quick(rate));
            match.fillBots();
            match.start();
            unsigned kills = 0;
            unsigned buys = 0;
            unsigned rounds = 0;
            std::uint32_t ticks = 0;
            while (match.phase() != MatchPhase::Finished && ticks < rate * 600) {
                match.applyTick(match.collectBotInputs());
                ++ticks;
                for (const auto& e : match.takeEvents()) {
                    kills += e.kind == gameplay::MatchEvent::Kind::Kill ? 1u : 0u;
                    buys += e.kind == gameplay::MatchEvent::Kind::Buy ? 1u : 0u;
                    rounds += e.kind == gameplay::MatchEvent::Kind::RoundEnd ? 1u : 0u;
                }
            }
            REQUIRE(match.phase() == MatchPhase::Finished);
            CHECK(rounds >= 2);
            CHECK(kills > 0);
            CHECK(buys > 0);
            const auto& s = match.state();
            CHECK(std::max(s.score[1], s.score[2]) == 2);
            for (const auto& [id, p] : s.players) {
                (void)id;
                CHECK(p.money >= 0 && p.money <= gameplay::kMaxMoney);
            }
            hashes[run] = match.stateHash();
        }
        CHECK(hashes[0] == hashes[1]);
    }
}

TEST_CASE("M6-08: planting needs the site and continuous use; defusing ends the round")
{
    auto map = switchyard();
    MatchConfig config = quick();
    config.plantTicks = 8;
    config.defuseTicks = 8;
    config.roundTicks = 64 * 120;
    CompetitiveMatch match(map, config);
    REQUIRE(match.join(1, false, gameplay::kAttackers));
    REQUIRE(match.join(2, false, gameplay::kDefenders));
    match.start();
    // Through buy time.
    std::uint32_t seq[3] = {0, 0, 0};
    const auto idle = [&](std::uint32_t id) {
        InputCommand c;
        c.sequence = ++seq[id];
        c.yaw = yawUnits(match.player(id)->pawn.yaw);
        return c;
    };
    while (match.phase() == MatchPhase::Buy) {
        match.applyTick({{}, {{1, idle(1)}, {2, idle(2)}}, {}});
    }
    REQUIRE(match.phase() == MatchPhase::Live);
    // Holding use outside the site does nothing.
    for (int i = 0; i < 20; ++i) {
        InputCommand c = idle(1);
        c.buttons = button::use;
        match.applyTick({{}, {{1, c}, {2, idle(2)}}, {}});
    }
    CHECK(!match.state().bomb.planted);
    // Walk the attacker to the site with the bot brain's path, then plant.
    gameplay::BotBrain brain(5);
    for (int i = 0; i < 64 * 60 && !map->inSite(gameplay::pawnFeet(match.player(1)->pawn)); ++i) {
        gameplay::BotPerception p = match.perceive(1);
        p.enemies.clear();
        InputCommand c = brain.think(p, *map, match.world(), ++seq[1]);
        c.buttons &= static_cast<std::uint16_t>(~button::use);
        match.applyTick({{}, {{1, c}, {2, idle(2)}}, {}});
    }
    REQUIRE(map->inSite(gameplay::pawnFeet(match.player(1)->pawn)));
    unsigned held = 0;
    while (!match.state().bomb.planted && held < 40) {
        InputCommand c = idle(1);
        c.buttons = button::use;
        // Releasing once restarts the plant.
        if (held == 4) {
            c.buttons = 0;
        }
        match.applyTick({{}, {{1, c}, {2, idle(2)}}, {}});
        ++held;
    }
    CHECK(match.state().bomb.planted);
    CHECK(held >= 4 + 8);
    CHECK(match.phase() == MatchPhase::Planted);
    CHECK(match.player(1)->money > config.startMoney);
}

TEST_CASE("M6-08: hits use the M5 damage rules, armour absorbs, and kills pay out")
{
    auto map = switchyard();
    MatchConfig config = quick();
    config.startMoney = 3000;
    CompetitiveMatch match(map, config);
    REQUIRE(match.join(1, false, gameplay::kAttackers));
    REQUIRE(match.join(2, false, gameplay::kDefenders));
    REQUIRE(match.join(3, false, gameplay::kDefenders));
    match.start();
    REQUIRE(match.buy(1, "rifle"));
    CHECK(!match.buy(1, "rifle")); // already holding one
    CHECK(!match.buy(1, "armor")); // 300 left: cannot afford it
    CHECK(match.player(1)->money == 300);
    CHECK(match.player(1)->pawn.weapon().id == gameplay::WeaponId::Rifle);
    REQUIRE(match.buy(2, "armor"));
    CHECK(match.player(2)->health.armor == 100.0f);
    CHECK(!match.buy(3, "rocket"));
    std::uint32_t seq[4] = {0, 0, 0, 0};
    std::vector<std::pair<std::uint32_t, InputCommand>> idle;
    const auto still = [&](std::uint32_t id) {
        InputCommand c;
        c.sequence = ++seq[id];
        c.yaw = yawUnits(match.player(id)->pawn.yaw);
        return c;
    };
    while (match.phase() == MatchPhase::Buy) {
        match.applyTick({{}, {{1, still(1)}, {2, still(2)}, {3, still(3)}}, {}});
    }
    // Stage the duel in the open west yard through a checkpoint (the spawns
    // are deliberately out of each other's sight).
    {
        gameplay::MatchCheckpoint cp = match.checkpoint();
        const auto place = [&](std::uint32_t id, glm::vec3 feet) {
            auto& m = cp.state.players.at(id).pawn.motion;
            m.position = feet + glm::vec3(0.0f, m.currentHeight * 0.5f, 0.0f);
            m.velocity = glm::vec3(0.0f);
            m.joltVelocity = glm::vec3(0.0f);
        };
        place(1, {-34.0f, 0.0f, 0.0f});
        place(2, {-26.0f, 0.0f, 0.0f});
        match.restore(cp);
    }
    for (int i = 0; i < 4; ++i) {
        match.applyTick({{}, {{1, still(1)}, {2, still(2)}, {3, still(3)}}, {}});
    }
    REQUIRE(match.canSee(1, 2));
    // Aim player 1's eye at player 2's chest and hold the trigger.
    unsigned hits = 0;
    unsigned kills = 0;
    float armorSeen = 100.0f;
    for (int t = 0; t < 64 * 30 && match.player(2)->pawn.alive; ++t) {
        const auto* shooter = match.player(1);
        const auto* target = match.player(2);
        const glm::vec3 eye = gameplay::pawnEye(shooter->pawn);
        const auto pose = match.pose(*target);
        const glm::vec3 chest = (pose.hitboxes[1].a + pose.hitboxes[1].b) * 0.5f;
        const glm::vec3 d = chest - eye;
        InputCommand c = still(1);
        c.yaw = yawUnits(std::atan2(-d.x, -d.z));
        c.pitch = pitchUnits(std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z)));
        c.viewTick = match.tick();
        c.buttons = (t % 2 == 0) ? button::fire : 0; // tap: fewer recoil misses
        match.applyTick({{}, {{1, c}, {2, still(2)}, {3, still(3)}}, {}});
        for (const auto& e : match.takeEvents()) {
            if (e.kind == gameplay::MatchEvent::Kind::Hit && e.b == 2) {
                ++hits;
                armorSeen = std::min(armorSeen, match.player(2)->health.armor);
            }
            kills += e.kind == gameplay::MatchEvent::Kind::Kill ? 1u : 0u;
        }
    }
    CHECK(hits > 0);
    CHECK(armorSeen < 100.0f); // armour absorbed part of the damage
    CHECK(kills == 1);
    CHECK(!match.player(2)->pawn.alive);
    CHECK(match.player(1)->kills == 1);
    CHECK(match.player(2)->deaths == 1);
}

// =============================================================================
// M6-02 / M6-09 Server and clients
// =============================================================================

TEST_CASE("M6-09: ten clients finish an impaired match with no prediction errors and converge")
{
    ServerConfig config;
    config.match = quick();
    config.match.roundsToWin = 1;
    config.recordingPrefix = std::filesystem::temp_directory_path() / "ge-m6-netrun";
    // 100 ms round trip, +-10 ms jitter, 2% loss and 5% reordering on the
    // snapshot channel in both directions.
    NetRun run(config, 10, {0.05, 0.01, 0.02, 0.05}, 0.05);
    run.run(300.0, [&] { return run.allFinished(); });
    if (!run.allFinished()) {
        std::printf("  server: %s\n", run.server->console("status").c_str());
        std::printf("  players: %s\n", run.server->console("players").c_str());
        for (const auto& c : run.clients) {
            const auto m = c->match();
            std::printf("  client %u inGame=%d phase=%d seq=%u\n", c->playerId(),
                        c->inGame() ? 1 : 0, m ? m->phase : -1, c->world().sequence);
        }
    }
    REQUIRE(run.allFinished());
    // After the match the server keeps its normal snapshot rate (32/s at
    // 64 Hz): pacing by the frozen match tick sent none or one every tick.
    std::vector<std::uint64_t> before;
    before.reserve(run.clients.size());
    for (const auto& c : run.clients) {
        before.push_back(c->stats().snapshots);
    }
    run.run(1.0);
    for (std::size_t i = 0; i < run.clients.size(); ++i) {
        const std::uint64_t got = run.clients[i]->stats().snapshots - before[i];
        CHECK(got >= 24 && got <= 40); // 32 sent, 2% lost, jitter at the edges
    }
    for (auto& c : run.clients) {
        CHECK(c->reportWorld());
    }
    run.run(1.0);
    const ServerStats& s = run.server->stats();
    CHECK(s.reportsMatched == 10);
    CHECK(s.reportsMismatched == 0);
    std::uint64_t errors = 0;
    std::uint64_t explained = 0;
    for (const auto& c : run.clients) {
        errors += c->stats().predictionErrors;
        explained += c->stats().explainedCorrections;
        CHECK(c->stats().decodeFailures < c->stats().snapshots / 10 + 5);
    }
    CHECK(errors == 0);
    CHECK(explained > 0);
    CHECK(s.inputGaps == 0);
    CHECK(s.duplicateInputs > s.inputs);                       // the redundancy was used
    CHECK(run.server->console("shutdown") == "shutting down"); // closes the recording
    const std::string demo = config.recordingPrefix.string() + ".0.gedemo";
    const PlaybackResult r = playDemo(demo, loader());
    CHECK(r.finished);
    CHECK(r.finalHash == run.server->match().stateHash());
    std::filesystem::remove(demo);
}

TEST_CASE("M6-04: a command the server never receives is skipped and announced, not a desync")
{
    ServerConfig config;
    config.match = quick();
    config.fillBots = true;
    NetRun run(config, 1, {}, 0.02);
    run.run(10.0, [&] {
        const auto m = run.clients[0]->match();
        return m && static_cast<MatchPhase>(m->phase) == MatchPhase::Live;
    });
    REQUIRE(run.clients[0]->inGame());
    run.run(1.0);
    const std::uint64_t explainedBefore = run.clients[0]->stats().explainedCorrections;
    // 300 ms with no upstream: every redundant copy of ~19 commands is lost.
    // The only client transport has the highest port; the server's is 7777.
    REQUIRE(run.hub.ports.rbegin()->first != 7777);
    run.hub.blackoutPort = run.hub.ports.rbegin()->first;
    run.run(0.3);
    run.hub.blackoutPort = 0;
    run.run(2.0);
    CHECK(run.server->stats().inputGaps >= 1);
    CHECK(run.clients[0]->stats().predictionErrors == 0);
    CHECK(run.clients[0]->stats().explainedCorrections > explainedBefore);
}

TEST_CASE("M6-02: late join, reconnect with the same account, RCON and console commands")
{
    ServerConfig config;
    config.match = quick();
    config.fillBots = true;
    config.rconKey = randomSecret();
    config.rotation = {"maps/switchyard.level", "maps/depot.level"};
    NetRun run(config, 2, {}, 0.0);
    run.run(5.0, [&] { return run.clients[0]->inGame() && run.clients[1]->inGame(); });
    REQUIRE(run.clients[0]->inGame());
    REQUIRE(run.clients[1]->inGame());
    CHECK(run.server->match().state().players.size() == 10); // two humans replaced two bots
    const std::uint32_t first = run.clients[0]->playerId();
    run.run(2.0);
    // Reconnect client 0 with the same account.
    ClientConfig cc;
    cc.credentials.account = 1;
    cc.credentials.key = run.keys[0];
    cc.loadMap = loader();
    run.clients[0] =
        std::make_unique<NetworkClient>(std::make_unique<LoopTransport>(run.hub, 0), cc);
    run.joined[0] = false;
    REQUIRE(run.clients[0]->connect("loop", 7777));
    run.run(3.0, [&] { return run.clients[0]->inGame(); });
    REQUIRE(run.clients[0]->inGame());
    CHECK(run.clients[0]->playerId() == first);
    CHECK(run.server->match().state().players.size() == 10);

    // RCON with the wrong key is denied; with the right key it runs.
    CHECK(run.clients[1]->rpc("rcon " + secretToHex(randomSecret()) + " status"));
    CHECK(run.clients[1]->rpc("rcon " + secretToHex(config.rconKey) + " status"));
    run.run(0.5);
    const auto events = run.clients[1]->takeEvents();
    CHECK(std::find(events.begin(), events.end(), "rcon denied") != events.end());
    CHECK(std::any_of(events.begin(), events.end(), [](const std::string& e) {
        return e.starts_with("map=maps/switchyard.level");
    }));
    // Rotation moves everyone to the next map and keeps their player ids.
    CHECK(run.server->console("nextmap") == "map maps/depot.level");
    run.run(2.0);
    if (!run.clients[0]->failure().empty()) {
        std::printf("  client 0 failure: %s\n", run.clients[0]->failure().c_str());
    }
    CHECK(run.clients[0]->welcome().mapName == "maps/depot.level");
    CHECK(run.clients[0]->playerId() == first);
    CHECK(run.clients[0]->stats().mapChanges == 2);
    CHECK(run.server->console("map maps/nowhere.level") == "map not in rotation");
    CHECK(run.server->console("bogus") == "unknown command");
    CHECK(run.server->console("shutdown") == "shutting down");
    run.run(0.2);
    CHECK(run.clients[1]->disconnected());
}

TEST_CASE("M6-04: a loss burst longer than the input window resynchronizes, not freezes")
{
    ServerConfig config;
    config.match = quick();
    config.fillBots = true;
    NetRun run(config, 1, {}, 0.02);
    run.run(10.0, [&] {
        const auto m = run.clients[0]->match();
        return m && static_cast<MatchPhase>(m->phase) == MatchPhase::Live;
    });
    REQUIRE(run.clients[0]->inGame());
    run.run(1.0);
    // 3 s with no upstream at 64 Hz: about 192 commands, past the server's
    // 128-command window. The client only ever resends its newest few.
    REQUIRE(run.hub.ports.rbegin()->first != 7777);
    run.hub.blackoutPort = run.hub.ports.rbegin()->first;
    run.run(3.0);
    run.hub.blackoutPort = 0;
    const std::uint64_t appliedBefore = run.server->stats().commandsApplied;
    run.run(2.0);
    // The server applies the player's commands again (about 128 in 2 s), and
    // the skipped range was announced, so the client saw no unexplained error.
    CHECK(run.server->stats().commandsApplied - appliedBefore > 64);
    CHECK(run.server->stats().inputGaps >= 1);
    CHECK(run.clients[0]->stats().predictionErrors == 0);
}

TEST_CASE("M6-02: player ids stay clear of bot and replication ids across many joins")
{
    ServerConfig config;
    config.match = quick();
    config.reconnectGraceSeconds = 0.0; // every leave frees the player at once
    NetRun run(config, 0, {}, 0.0);
    const auto step = [&](int ms, NetworkClient* client, bool* asked) {
        for (int i = 0; i < ms; ++i) {
            run.server->poll(run.hub.now);
            if (i % 16 == 0) {
                run.server->tick(run.hub.now);
            }
            if (client != nullptr) {
                client->poll(run.hub.now);
                if (client->ready() && !*asked) {
                    *asked = client->requestJoin();
                }
                if (client->inGame()) {
                    return;
                }
            }
            run.hub.now += 0.001;
        }
    };
    std::uint32_t highest = 0;
    for (int cycle = 0; cycle < 130; ++cycle) {
        ClientConfig cc;
        cc.credentials.account = static_cast<std::uint32_t>(cycle % 10) + 1;
        cc.credentials.key = run.keys[static_cast<std::size_t>(cycle % 10)];
        cc.credentials.serverKey = run.server->identity().publicKey;
        cc.loadMap = loader();
        {
            NetworkClient client(std::make_unique<LoopTransport>(run.hub, 0), cc);
            REQUIRE(client.connect("loop", 7777));
            bool asked = false;
            step(3000, &client, &asked);
            REQUIRE(client.inGame());
            highest = std::max(highest, client.welcome().playerId);
        }
        step(5, nullptr, nullptr); // the server sees the disconnect and frees the id
    }
    // 130 joins: an unbounded counter reached 130, into the bots' 101-199 and
    // on towards the scoreboard (1000 + id) and match (4000) entities.
    CHECK(highest >= 1);
    CHECK(highest <= 100);
}

TEST_CASE("M6-07: a spectator in a warmup lobby gets the delayed world")
{
    ServerConfig config;
    config.match = quick();
    config.allowSpectators = true;
    config.spectatorDelaySeconds = 1.0;
    // No players and no bots: the match stays in warmup and its clock stands
    // still, which held every delayed snapshot forever.
    NetRun run(config, 0, {}, 0.0);
    ClientConfig cc;
    cc.credentials.account = 5;
    cc.credentials.key = run.keys[4];
    cc.credentials.serverKey = run.server->identity().publicKey;
    cc.loadMap = loader();
    NetworkClient spectator(std::make_unique<LoopTransport>(run.hub, 0), cc);
    REQUIRE(spectator.connect("loop", 7777));
    bool asked = false;
    for (int i = 0; i < 4000 && spectator.world().sequence == 0; ++i) {
        run.server->poll(run.hub.now);
        if (i % 16 == 0) {
            run.server->tick(run.hub.now);
        }
        spectator.poll(run.hub.now);
        if (spectator.ready() && !asked) {
            asked = spectator.requestSpectate();
        }
        run.hub.now += 0.001;
    }
    REQUIRE(spectator.spectator());
    CHECK(run.server->match().phase() == MatchPhase::Warmup);
    CHECK(spectator.world().sequence != 0);
}

TEST_CASE("M6-08: a teammate holding use does not restart the planter's progress")
{
    auto map = switchyard();
    MatchConfig config = quick();
    config.plantTicks = 8;
    config.roundTicks = 64 * 120;
    CompetitiveMatch match(map, config);
    REQUIRE(match.join(1, false, gameplay::kAttackers));
    REQUIRE(match.join(2, false, gameplay::kAttackers));
    REQUIRE(match.join(3, false, gameplay::kDefenders));
    match.start();
    std::uint32_t seq[4] = {0, 0, 0, 0};
    const auto idle = [&](std::uint32_t id) {
        InputCommand c;
        c.sequence = ++seq[id];
        c.yaw = yawUnits(match.player(id)->pawn.yaw);
        return c;
    };
    while (match.phase() == MatchPhase::Buy) {
        match.applyTick({{}, {{1, idle(1)}, {2, idle(2)}, {3, idle(3)}}, {}});
    }
    REQUIRE(match.phase() == MatchPhase::Live);
    // Walk both attackers into the site.
    gameplay::BotBrain brain1(5);
    gameplay::BotBrain brain2(6);
    const auto inSite = [&](std::uint32_t id) {
        return map->inSite(gameplay::pawnFeet(match.player(id)->pawn));
    };
    for (int i = 0; i < 64 * 60 && !(inSite(1) && inSite(2)); ++i) {
        const auto walk = [&](std::uint32_t id, gameplay::BotBrain& brain) {
            if (inSite(id)) {
                return idle(id);
            }
            gameplay::BotPerception p = match.perceive(id);
            p.enemies.clear();
            InputCommand c = brain.think(p, *map, match.world(), ++seq[id]);
            c.buttons &= static_cast<std::uint16_t>(~button::use);
            return c;
        };
        match.applyTick({{}, {{1, walk(1, brain1)}, {2, walk(2, brain2)}, {3, idle(3)}}, {}});
    }
    REQUIRE(inSite(1));
    REQUIRE(inSite(2));
    // Both hold use. One of them plants after plantTicks; before the fix each
    // reset the other's progress every tick and neither ever finished.
    unsigned held = 0;
    while (!match.state().bomb.planted && held < 40) {
        InputCommand a = idle(1);
        a.buttons = button::use;
        InputCommand b = idle(2);
        b.buttons = button::use;
        match.applyTick({{}, {{1, a}, {2, b}, {3, idle(3)}}, {}});
        ++held;
    }
    CHECK(match.state().bomb.planted);
    CHECK(held <= config.plantTicks + 2);
}

TEST_CASE("M6-07: spectators see the whole world, delayed, and cannot play")
{
    ServerConfig config;
    config.match = quick();
    config.fillBots = true;
    config.allowSpectators = true;
    config.spectatorDelaySeconds = 2.0;
    NetRun run(config, 0, {}, 0.0);
    ClientConfig cc;
    cc.credentials.account = 5;
    cc.credentials.key = run.keys[4];
    cc.loadMap = loader();
    NetworkClient spectator(std::make_unique<LoopTransport>(run.hub, 0), cc);
    REQUIRE(spectator.connect("loop", 7777));
    bool asked = false;
    for (int i = 0; i < 6000 && spectator.world().sequence == 0; ++i) {
        run.server->poll(run.hub.now);
        if (i % 16 == 0) {
            run.server->tick(run.hub.now);
        }
        spectator.poll(run.hub.now);
        if (spectator.ready() && !asked) {
            asked = spectator.requestSpectate();
        }
        run.hub.now += 0.001;
    }
    REQUIRE(spectator.inGame());
    REQUIRE(spectator.spectator());
    // The first spectator frame arrives only after the delay, and lags the
    // live match by it from then on.
    CHECK(run.server->match().tick() >= 2 * 64);
    for (int i = 0; i < 2000; ++i) {
        run.server->poll(run.hub.now);
        if (i % 16 == 0) {
            run.server->tick(run.hub.now);
        }
        spectator.poll(run.hub.now);
        run.hub.now += 0.001;
    }
    const std::uint32_t lag = run.server->match().tick() - spectator.world().tick;
    CHECK(lag >= 2 * 64);
    CHECK(lag <= 2 * 64 + 8);
    CHECK(spectator.pawnIds().size() == 10); // every pawn, no line-of-sight culling
    CHECK(spectator.commandsDue(run.hub.now) == 0);
    InputCommand c;
    CHECK(!spectator.sendCommand(c, run.hub.now));
}

TEST_CASE("M6-02: real ENet carries an authenticated session and a welcome")
{
    ServerConfig config;
    config.match = quick();
    std::vector<Secret> keys;
    config.accounts = accounts(1, &keys);
    config.loadMap = loader();
    config.expectedPlayers = 1;
    DedicatedServer server(makeEnetTransport("127.0.0.1", 0), config);
    ClientConfig cc;
    cc.credentials = {1, keys[0], server.identity().publicKey};
    cc.loadMap = loader();
    NetworkClient client(makeEnetTransport("127.0.0.1", 0), cc);
    REQUIRE(client.connect("127.0.0.1", server.port()));
    const auto start = std::chrono::steady_clock::now();
    bool asked = false;
    double now = 0.0;
    while (now < 10.0 && client.world().sequence == 0) {
        now = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        server.poll(now);
        server.tick(now);
        client.poll(now);
        if (client.ready() && !asked) {
            asked = client.requestJoin();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    CHECK(client.inGame());
    CHECK(client.playerId() == 1);
    CHECK(client.world().sequence > 0);
    CHECK(server.started());
}

#if defined(__linux__)
namespace
{
// A well-formed ENet CONNECT datagram: protocol header (unassigned peer 0xFFF,
// sent-time flag) and a CONNECT command that ENet would allocate a peer for.
std::vector<std::uint8_t> forgedConnect(std::uint32_t connectId)
{
    std::vector<std::uint8_t> d;
    const auto u8 = [&](unsigned v) { d.push_back(static_cast<std::uint8_t>(v & 0xFFu)); };
    const auto u16 = [&](unsigned v) {
        u8(v >> 8u);
        u8(v);
    };
    const auto u32 = [&](std::uint32_t v) {
        u16(v >> 16u);
        u16(v & 0xFFFFu);
    };
    u16(0x8FFF);
    u16(0); // peer 0xFFF + sent-time flag, sent time
    u8(0x82);
    u8(0xFF);
    u16(1); // CONNECT | ACKNOWLEDGE, channel 0xFF, sequence 1
    u16(0);
    u8(0xFF);
    u8(0xFF); // outgoing peer, session ids
    u32(1392);
    u32(32768);
    u32(2); // MTU, window, channels
    u32(0);
    u32(0); // bandwidth
    u32(5000);
    u32(2);
    u32(2); // throttle
    u32(connectId);
    u32(0);
    return d;
}

// Sends `count` forged CONNECTs to 127.0.0.1:port, each from its own socket.
void floodConnects(std::uint16_t port, int count)
{
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(port);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int i = 0; i < count; ++i) {
        const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        REQUIRE(fd >= 0);
        const auto bytes = forgedConnect(0x1000u + static_cast<std::uint32_t>(i));
        ::sendto(fd, bytes.data(), bytes.size(), 0, reinterpret_cast<const sockaddr*>(&to),
                 sizeof to);
        ::close(fd);
    }
}

void pump(INetTransport& server, double seconds)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (std::chrono::steady_clock::now() < end) {
        (void)server.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

// A real ENet client from another address (127.0.0.2) tries to connect.
bool legitimateClientConnects(INetTransport& server, double seconds)
{
    auto client = makeEnetTransport("127.0.0.2", 0, 1);
    if (client->connect("127.0.0.1", server.port()) == 0) {
        return false;
    }
    const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (std::chrono::steady_clock::now() < end) {
        (void)server.poll();
        for (const NetEvent& e : client->poll()) {
            if (e.kind == EventKind::Connected) {
                return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}
} // namespace

TEST_CASE("M8-06: a connection flood from one address cannot take every server slot")
{
    // The attack, shown with the limits off: twelve forged CONNECTs from one
    // address take all eight slots and lock a real player out.
    {
        auto server = makeEnetTransport("127.0.0.1", 0, 8, ConnectLimits::unlimited());
        floodConnects(server->port(), 12);
        pump(*server, 0.2);
        CHECK(!legitimateClientConnects(*server, 1.5));
        CHECK(server->rejectedConnections() == 0);
    }
    // With limits, that address gets at most four slots and the rest of its
    // requests are dropped before ENet allocates anything.
    {
        ConnectLimits limits;
        limits.perAddressRate = 1.0;
        limits.perAddressBurst = 4.0;
        limits.maxPeersPerAddress = 4;
        auto server = makeEnetTransport("127.0.0.1", 0, 8, limits);
        floodConnects(server->port(), 12);
        pump(*server, 0.2);
        CHECK(server->rejectedConnections() == 8);
        CHECK(legitimateClientConnects(*server, 3.0));
    }
}
#endif
