// engine/src/net/session.cpp
// Capstone A dedicated server and network client (M6-02 .. M6-07).
#include "net/session.h"

#include "physics/character_controller.h"
#include "physics/physics_world.h"

#include <openssl/crypto.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <sstream>
#include <stdexcept>
#include <time.h>

namespace ge::net
{
namespace
{

// Commands more than this far ahead of the last applied one mean a loss burst
// outlasted every redundant copy (see handleInput).
constexpr std::uint32_t kInputWindow = 128;

// Human player ids are 1..kMaxHumanPlayerId. Server bots take 101-199
// (balanceBots), and replication derives scoreboard entity ids from player
// ids, so every id must keep its scoreboard entity below the match entity.
constexpr std::uint32_t kMaxHumanPlayerId = 100;
constexpr std::uint32_t kFirstServerBotId = 101;
constexpr std::uint32_t kLastServerBotId = 199;
static_assert(kMaxHumanPlayerId < kFirstServerBotId);
static_assert(kScoreEntityBase > kLastServerBotId);
static_assert(kScoreEntityBase + kLastServerBotId < kMatchEntityId);

bool validItem(std::string_view item)
{
    return item == "armor" || gameplay::weaponFromName(item) != gameplay::WeaponId::None;
}

std::vector<std::string_view> words(std::string_view s)
{
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && s[i] == ' ') {
            ++i;
        }
        const std::size_t start = i;
        while (i < s.size() && s[i] != ' ') {
            ++i;
        }
        if (i > start) {
            out.push_back(s.substr(start, i - start));
        }
    }
    return out;
}

std::optional<std::uint32_t> parseU32(std::string_view s)
{
    std::uint32_t v = 0;
    const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size()) {
        return std::nullopt;
    }
    return v;
}

std::unique_ptr<physics::PhysicsWorld> makeMapWorld(const gameplay::MapData& map, unsigned rate)
{
    physics::PhysicsWorldConfig c;
    c.fixedStep = 1.0 / static_cast<double>(rate);
    c.maxBodies = 4096;
    c.maxBodyPairs = 4096;
    c.maxContactConstraints = 1024;
    c.tempAllocatorBytes = 1u << 20u;
    c.workerThreads = 1;
    auto world = std::make_unique<physics::PhysicsWorld>(c);
    gameplay::buildMapPhysics(map, *world);
    return world;
}

} // namespace

// =============================================================================
// Server
// =============================================================================

double ServerStats::tickPercentile(double fraction) const
{
    std::uint64_t total = 0;
    for (std::uint64_t n : tickHistogram) {
        total += n;
    }
    if (total == 0) {
        return 0.0;
    }
    const auto target =
        static_cast<std::uint64_t>(std::ceil(fraction * static_cast<double>(total)));
    std::uint64_t seen = 0;
    for (std::size_t i = 0; i < tickHistogram.size(); ++i) {
        seen += tickHistogram[i];
        if (seen >= target) {
            return static_cast<double>(i + 1) * 0.05; // upper edge of the bucket
        }
    }
    return 20.0;
}

struct DedicatedServer::Connection {
    PeerId peer = 0;
    std::unique_ptr<SecureSession> secure;
    TokenBucket packets{512, 256};
    TokenBucket rpc{4, 8};
    TokenBucket commands{64, 4};
    SnapshotHistory history;
    PriorityAccumulator priorities;
    std::map<std::uint32_t, InputCommand> pending;
    std::uint32_t processed = 0;
    std::uint32_t player = 0;
    std::uint32_t account = 0;
    std::uint32_t rpcId = 0;
    std::uint32_t lastSentSequence = 0;
    std::uint64_t lastSentHash = 0;
    unsigned gapTicks = 0;
    // Set when handleInput() skipped a gap wider than the input window; the
    // next tick announces it as an override.
    bool resynchronized = false;
    double lastReceive = 0.0;
    bool spectator = false;
    bool welcomed = false;
};

DedicatedServer::DedicatedServer(std::unique_ptr<INetTransport> transport, ServerConfig config)
    : m_transport(std::move(transport)), m_config(std::move(config))
{
    if (!m_transport || m_config.rotation.empty() || !m_config.loadMap || !m_config.match.valid() ||
        m_config.expectedPlayers == 0 || m_config.expectedPlayers > gameplay::kMaxPlayers ||
        m_config.accounts.size() == 0 || !std::isfinite(m_config.spectatorDelaySeconds) ||
        m_config.spectatorDelaySeconds < 0.0 || m_config.spectatorDelaySeconds > 120.0 ||
        !(m_config.downstreamKbps > 8.0)) {
        throw std::invalid_argument("invalid server configuration");
    }
    if (!m_config.identity.valid()) {
        m_config.identity = ServerIdentity::generate();
    }
    if (m_config.snapshotInterval == 0) {
        m_config.snapshotInterval = std::max(1u, m_config.match.tickRate / 32u);
    }
    loadMatch(0);
    balanceBots();
}

DedicatedServer::~DedicatedServer() = default;

std::uint16_t DedicatedServer::port() const
{
    return m_transport->port();
}

bool DedicatedServer::finished() const
{
    return m_match->phase() == gameplay::MatchPhase::Finished;
}

std::uint32_t DedicatedServer::humans() const
{
    std::uint32_t n = 0;
    for (const auto& [id, p] : m_match->state().players) {
        (void)id;
        n += p.bot ? 0u : 1u;
    }
    return n;
}

void DedicatedServer::balanceBots()
{
    const std::uint32_t wanted =
        m_config.fillBots ? static_cast<std::uint32_t>(gameplay::kMaxPlayers) - humans() : 0u;
    std::vector<std::uint32_t> bots;
    for (const auto& [id, p] : m_match->state().players) {
        if (p.bot) {
            bots.push_back(id);
        }
    }
    while (bots.size() > wanted) {
        // Remove from the larger team, so a joining human finds a balanced slot.
        std::array<unsigned, 3> counts{};
        for (const auto& [id, p] : m_match->state().players) {
            (void)id;
            ++counts[p.team];
        }
        const std::uint8_t heavy = counts[gameplay::kAttackers] >= counts[gameplay::kDefenders]
                                       ? gameplay::kAttackers
                                       : gameplay::kDefenders;
        auto it = std::find_if(bots.rbegin(), bots.rend(), [&](std::uint32_t id) {
            return m_match->player(id)->team == heavy;
        });
        const std::uint32_t victim = it != bots.rend() ? *it : bots.back();
        m_match->leave(victim);
        if (m_demo) {
            m_demo->leave(victim);
        }
        bots.erase(std::find(bots.begin(), bots.end(), victim));
    }
    for (std::uint32_t id = kFirstServerBotId; bots.size() < wanted && id <= kLastServerBotId;
         ++id) {
        if (m_match->player(id) != nullptr) {
            continue;
        }
        if (m_match->join(id, true)) {
            if (m_demo) {
                m_demo->join(id, true, m_match->player(id)->team);
            }
            bots.push_back(id);
        }
    }
}

void DedicatedServer::loadMatch(std::size_t index)
{
    auto map = m_config.loadMap(m_config.rotation.at(index));
    if (!map) {
        throw std::runtime_error("cannot load map " + m_config.rotation.at(index));
    }
    m_map = std::move(map);
    m_match = std::make_unique<gameplay::CompetitiveMatch>(m_map, m_config.match);
    m_mapIndex = index;
    m_started = false;
    m_spectatorWorlds.clear();
    m_spectatorEvents.clear();
    m_purchases.clear();
    m_demo.reset();
    if (!m_config.recordingPrefix.empty()) {
        m_demo = std::make_unique<DemoWriter>(m_config.recordingPrefix.string() + "." +
                                                  std::to_string(m_recordingIndex++) + ".gedemo",
                                              *m_match, m_config.rotation.at(index));
    }
}

void DedicatedServer::beginMatch()
{
    if (m_started || m_shutdown) {
        return;
    }
    if (!m_config.fillBots && humans() < m_config.expectedPlayers) {
        return;
    }
    m_match->start();
    if (m_demo) {
        m_demo->start();
    }
    m_started = true;
}

void DedicatedServer::send(Connection& c, Channel channel, const Bytes& bytes)
{
    const Bytes sealed = c.secure->seal(channel, bytes);
    if (!sealed.empty() && m_transport->send(c.peer, channel, sealed)) {
        // ENet header and IPv4/UDP framing are counted by the match runner's
        // proxy; this is the application's own accounting.
        m_stats.sentBytes += sealed.size();
        ++m_stats.sentPackets;
    }
}

void DedicatedServer::broadcast(const std::string& text, bool includeSpectators)
{
    for (auto& [peer, c] : m_connections) {
        (void)peer;
        if (c->welcomed && (c->player != 0 || includeSpectators)) {
            send(*c, Channel::Reliable, encodeRpc({0, text}));
        }
    }
}

void DedicatedServer::welcome(Connection& c)
{
    Welcome w;
    w.playerId = c.player;
    w.spectator = c.spectator;
    w.tickRate = m_config.match.tickRate;
    w.snapshotInterval = m_config.snapshotInterval;
    w.mapHash = m_map->contentHash;
    w.schemaHash = fpsReplicationSchema().hash();
    w.mapName = m_config.rotation[m_mapIndex];
    send(c, Channel::Reliable, encodeWelcome(w));
    c.welcomed = true;
}

void DedicatedServer::joinPlayer(Connection& c)
{
    if (const auto parked = m_detached.find(c.account); parked != m_detached.end()) {
        if (m_match->player(parked->second.player) != nullptr) {
            c.player = parked->second.player;
            m_detached.erase(parked);
            welcome(c);
            return;
        }
        m_detached.erase(parked);
    }
    const std::uint32_t id = allocatePlayerId();
    if (id == 0) {
        send(c, Channel::Reliable, encodeRpc({0, "server full"}));
        return;
    }
    if (m_config.fillBots && m_match->state().players.size() >= gameplay::kMaxPlayers) {
        // Make room: balanceBots removes a bot once the human counts.
        std::uint32_t bot = 0;
        for (const auto& [pid, p] : m_match->state().players) {
            if (p.bot) {
                bot = pid;
            }
        }
        if (bot != 0) {
            m_match->leave(bot);
            if (m_demo) {
                m_demo->leave(bot);
            }
        }
    }
    if (!m_match->join(id, false)) {
        send(c, Channel::Reliable, encodeRpc({0, "server full"}));
        return;
    }
    if (m_demo) {
        m_demo->join(id, false, m_match->player(id)->team);
    }
    c.player = id;
    m_accountPlayer[c.account] = id;
    balanceBots();
    welcome(c);
    beginMatch();
}

std::uint32_t DedicatedServer::allocatePlayerId()
{
    // Human player ids stay in [1, kMaxHumanPlayerId]. Server bots use 101-199,
    // and replication derives the scoreboard entities (kScoreEntityBase + id)
    // and the match entity (kMatchEntityId) from ids, so an unbounded counter
    // collided with all three on a long-running server. A free id is reused,
    // starting after the last one handed out so a departed player's id is not
    // reused straight away.
    const auto inUse = [this](std::uint32_t id) {
        if (m_match->player(id) != nullptr) {
            return true;
        }
        for (const auto& [account, parked] : m_detached) {
            (void)account;
            if (parked.player == id) {
                return true;
            }
        }
        for (const auto& [peer, c] : m_connections) {
            (void)peer;
            if (c->player == id) {
                return true;
            }
        }
        return false;
    };
    for (std::uint32_t i = 0; i < kMaxHumanPlayerId; ++i) {
        const std::uint32_t id = (m_nextPlayer + i) % kMaxHumanPlayerId + 1;
        if (!inUse(id)) {
            m_nextPlayer = id;
            return id;
        }
    }
    return 0;
}

void DedicatedServer::dropPlayer(std::uint32_t player)
{
    if (m_match->player(player) == nullptr) {
        return;
    }
    m_match->leave(player);
    if (m_demo) {
        m_demo->leave(player);
    }
    balanceBots();
}

void DedicatedServer::handleRpc(Connection& c, const Rpc& rpc, double now)
{
    if (!c.rpc.take(now) || rpc.id <= c.rpcId) {
        ++m_stats.rejected;
        return;
    }
    c.rpcId = rpc.id;
    const auto reply = [&](const std::string& text) {
        send(c, Channel::Reliable, encodeRpc({rpc.id, text}));
    };
    if (rpc.text == "join") {
        if (c.player == 0 && !c.spectator) {
            joinPlayer(c);
        }
        return;
    }
    if (rpc.text == "spectate") {
        if (m_config.allowSpectators && c.player == 0) {
            c.spectator = true;
            welcome(c);
        } else {
            reply("spectating denied");
        }
        return;
    }
    if (rpc.text.starts_with("buy ")) {
        const std::string item = rpc.text.substr(4);
        if (c.player != 0 && validItem(item) && m_purchases.size() < 64) {
            m_purchases.emplace_back(c.player, item);
        } else {
            ++m_stats.rejected;
        }
        return;
    }
    if (rpc.text.starts_with("report ")) {
        // "report <sequence> <hash>": the client's last decoded world. The
        // server keeps what it sent under each recent sequence.
        const auto args = words(rpc.text);
        std::uint64_t hash = 0;
        const auto seq = args.size() == 3 ? parseU32(args[1]) : std::nullopt;
        const bool parsed =
            args.size() == 3 &&
            std::from_chars(args[2].data(), args[2].data() + args[2].size(), hash).ec ==
                std::errc{};
        const WorldSnapshot* sent = seq ? c.history.find(*seq) : nullptr;
        if (!parsed || sent == nullptr) {
            ++m_stats.reportsUnknown;
            reply("report unknown");
        } else if (worldHash(*sent) == hash) {
            ++m_stats.reportsMatched;
            reply("report match");
        } else {
            ++m_stats.reportsMismatched;
            reply("report mismatch");
        }
        return;
    }
    if (rpc.text.starts_with("rcon ")) {
        std::string result = "rcon denied";
        if (!isZero(m_config.rconKey) && rpc.text.size() >= 70 && rpc.text[69] == ' ') {
            try {
                const Secret key = secretFromHex(std::string_view(rpc.text).substr(5, 64));
                if (CRYPTO_memcmp(key.data(), m_config.rconKey.data(), key.size()) == 0) {
                    result = console(std::string_view(rpc.text).substr(70));
                }
            } catch (const std::invalid_argument&) {
                result = "rcon denied";
            }
        }
        if (result.size() > 500) {
            result.resize(500);
        }
        reply(result);
        return;
    }
    reply("command denied");
}

void DedicatedServer::handleInput(Connection& c, const InputBundle& bundle)
{
    if (c.player == 0) {
        ++m_stats.rejected;
        return;
    }
    c.history.acknowledge(bundle.snapshotAck);
    for (const InputCommand& command : bundle.commands) {
        if (command.sequence <= c.processed || c.pending.contains(command.sequence)) {
            ++m_stats.duplicateInputs; // the redundant copies, expected
            continue;
        }
        if (command.sequence > c.processed + kInputWindow) {
            // A loss burst longer than the window: everything between was
            // lost, and the client only ever resends its newest few commands,
            // so waiting cannot close the gap. Rejecting these froze the
            // player for good. Skip to this command instead, as tick() skips
            // a short gap, and announce it as an override.
            c.pending.clear();
            c.processed = command.sequence - 1;
            c.gapTicks = 0;
            c.resynchronized = true;
        }
        if (c.pending.size() >= 32) {
            ++m_stats.rejected;
            continue;
        }
        c.pending.emplace(command.sequence, command);
        ++m_stats.inputs;
    }
}

void DedicatedServer::poll(double now)
{
    if (!std::isfinite(now) || now < 0.0) {
        return;
    }
    m_now = now;
    const auto pollStart = std::chrono::steady_clock::now();
    for (NetEvent& event : m_transport->poll()) {
        if (event.kind == EventKind::Connected) {
            if (m_shutdown || m_connections.size() >= 32) {
                m_transport->disconnect(event.peer);
                continue;
            }
            auto c = std::make_unique<Connection>();
            c->peer = event.peer;
            c->secure = std::make_unique<SecureSession>(m_config.accounts, m_config.identity, now);
            c->lastReceive = now;
            c->commands = TokenBucket(m_config.match.tickRate, 4);
            m_connections.insert_or_assign(event.peer, std::move(c));
            continue;
        }
        const auto it = m_connections.find(event.peer);
        if (it == m_connections.end()) {
            continue;
        }
        Connection& c = *it->second;
        if (event.kind == EventKind::Disconnected) {
            if (c.player != 0) {
                m_detached[c.account] = {c.player, now};
            }
            m_connections.erase(it);
            continue;
        }
        if (!c.packets.take(now)) {
            ++m_stats.rejected;
            continue;
        }
        if (!c.secure->established()) {
            if (event.channel != Channel::Reliable) {
                ++m_stats.rejected;
                continue;
            }
            const auto response = c.secure->handshake(event.bytes, now);
            if (!response) {
                ++m_stats.rejected;
                continue;
            }
            if (!response->empty()) {
                m_transport->send(c.peer, Channel::Reliable, *response);
            }
            if (c.secure->established()) {
                c.account = c.secure->account();
                c.lastReceive = now;
                // One live session per account: a reconnect replaces the old one.
                for (auto& [peer, other] : m_connections) {
                    if (peer != c.peer && other->secure->established() &&
                        other->account == c.account) {
                        if (other->player != 0) {
                            m_detached[other->account] = {other->player, now};
                            other->player = 0;
                        }
                        m_transport->disconnect(peer);
                    }
                }
                send(c, Channel::Reliable, encodeRpc({0, "authenticated"}));
            }
            continue;
        }
        const auto plain = c.secure->open(event.channel, event.bytes);
        if (!plain || plain->empty()) {
            ++m_stats.rejected;
            continue;
        }
        c.lastReceive = now;
        const auto type = static_cast<Message>((*plain)[0]);
        if (type == Message::Rpc && event.channel == Channel::Reliable) {
            if (const auto rpc = decodeRpc(*plain)) {
                handleRpc(c, *rpc, now);
                continue;
            }
        } else if (type == Message::Clock && event.channel == Channel::Reliable) {
            if (auto sample = decodeClock(*plain); sample && c.rpc.take(now)) {
                sample->serverMicros = static_cast<std::uint64_t>(now * 1.0e6);
                send(c, Channel::Reliable, encodeClock(*sample));
                continue;
            }
        } else if (type == Message::Input && event.channel == Channel::Snapshot) {
            if (const auto bundle = decodeInputBundle(*plain)) {
                handleInput(c, *bundle);
                continue;
            }
        } else if (type == Message::Ack && event.channel == Channel::Snapshot) {
            if (const auto seq = decodeAck(*plain); seq && c.welcomed) {
                c.history.acknowledge(*seq);
                continue;
            }
        }
        ++m_stats.rejected;
    }
    for (auto it = m_connections.begin(); it != m_connections.end();) {
        Connection& c = *it->second;
        if (c.secure->expired(now) || now - c.lastReceive > 15.0) {
            m_transport->disconnect(c.peer);
            if (c.player != 0) {
                m_detached[c.account] = {c.player, now};
            }
            it = m_connections.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_detached.begin(); it != m_detached.end();) {
        if (now - it->second.since > m_config.reconnectGraceSeconds) {
            dropPlayer(it->second.player);
            it = m_detached.erase(it);
        } else {
            ++it;
        }
    }
    m_transport->flush();
    m_pollMilliseconds +=
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - pollStart)
            .count();
}

void DedicatedServer::announce(std::string_view text)
{
    std::string clean = "notice ";
    for (const char c : text.substr(0, 160)) {
        clean += c >= 0x20 && c < 0x7F ? c : '?';
    }
    broadcast(clean, true);
}

void DedicatedServer::publishEvents(double now)
{
    (void)now;
    const unsigned delayTicks =
        static_cast<unsigned>(std::ceil(m_config.spectatorDelaySeconds * m_config.match.tickRate));
    const auto toPlayer = [&](std::uint32_t player, const std::string& text) {
        for (auto& [peer, c] : m_connections) {
            (void)peer;
            if (c->welcomed && c->player == player) {
                send(*c, Channel::Reliable, encodeRpc({0, text}));
            }
        }
    };
    // Spectator delays run on the server's own tick count: the match clock
    // stops during warmup and after the match ends, which let the queue grow
    // without bound in a lobby and held the final events forever.
    const auto everyone = [&](const std::string& text) {
        broadcast(text, delayTicks == 0);
        if (delayTicks != 0) {
            m_spectatorEvents.emplace_back(m_serverTick, text);
        }
        if (m_eventListener) {
            m_eventListener(text);
        }
    };
    using Kind = gameplay::MatchEvent::Kind;
    for (const gameplay::MatchEvent& e : m_match->takeEvents()) {
        std::ostringstream text;
        switch (e.kind) {
        case Kind::Kill:
            text << "kill " << e.a << ' ' << e.b << ' '
                 << gameplay::fpsWeapon(static_cast<gameplay::WeaponId>(e.value)).name << ' '
                 << static_cast<unsigned>(e.detail);
            everyone(text.str());
            break;
        case Kind::Hit:
            toPlayer(e.a, "hit " + std::to_string(e.b) + ' ' + std::to_string(e.value) + ' ' +
                              gameplay::hitRegionName(static_cast<gameplay::HitRegion>(e.detail)));
            toPlayer(e.b, "hurt " + std::to_string(e.a) + ' ' + std::to_string(e.value));
            break;
        case Kind::Plant:
            everyone("plant " + std::to_string(e.a));
            break;
        case Kind::Defuse:
            everyone("defuse " + std::to_string(e.a));
            break;
        case Kind::Detonate:
            everyone("detonate");
            break;
        case Kind::RoundEnd:
            text << "round " << e.a << ' ' << static_cast<unsigned>(e.detail) << ' ' << e.value;
            everyone(text.str());
            break;
        case Kind::MatchEnd:
            everyone("match " + std::to_string(e.a));
            break;
        case Kind::Buy:
            toPlayer(
                e.a,
                "bought " +
                    std::string(
                        e.value < 0
                            ? "armor"
                            : gameplay::fpsWeapon(static_cast<gameplay::WeaponId>(e.value)).name));
            break;
        }
    }
    while (!m_spectatorEvents.empty() &&
           m_spectatorEvents.front().first + delayTicks <= m_serverTick) {
        for (auto& [peer, c] : m_connections) {
            (void)peer;
            if (c->welcomed && c->spectator) {
                send(*c, Channel::Reliable, encodeRpc({0, m_spectatorEvents.front().second}));
            }
        }
        m_spectatorEvents.pop_front();
    }
}

void DedicatedServer::sendSnapshots(double now)
{
    (void)now;
    ++m_snapshotSequence;
    WorldSnapshot world = captureMatch(*m_match);
    world.sequence = m_snapshotSequence;
    const unsigned rate = m_config.match.tickRate;
    const unsigned delayTicks =
        static_cast<unsigned>(std::ceil(m_config.spectatorDelaySeconds * rate));
    const bool anySpectator = std::any_of(m_connections.begin(), m_connections.end(),
                                          [](const auto& e) { return e.second->spectator; });
    if (anySpectator && delayTicks > 0) {
        // On the server's own tick count, as publishEvents() explains.
        m_spectatorWorlds.emplace_back(m_serverTick, world);
        while (m_spectatorWorlds.size() > 1 &&
               m_spectatorWorlds[1].first + delayTicks <= m_serverTick) {
            m_spectatorWorlds.pop_front();
        }
    } else {
        m_spectatorWorlds.clear();
    }

    // Per-snapshot payload budget: the per-client rate, less a tenth for
    // reliable traffic and ENet keepalives, less the per-packet framing
    // (IPv4/UDP 28, ENet 12, record 25) and the snapshot header.
    const double snapshotsPerSecond =
        static_cast<double>(rate) / static_cast<double>(m_config.snapshotInterval);
    const double perSnapshot = m_config.downstreamKbps * 1000.0 / 8.0 / snapshotsPerSecond;
    const double payload = perSnapshot * 0.9 - 65.0 - static_cast<double>(kSnapshotHeaderBytes);
    const std::size_t budget = static_cast<std::size_t>(
        std::clamp(payload, 96.0, static_cast<double>(maxPacketBytes - 128)));

    for (auto& [peer, cptr] : m_connections) {
        (void)peer;
        Connection& c = *cptr;
        if (!c.welcomed || !c.secure->established() || (c.player == 0 && !c.spectator)) {
            continue;
        }
        WorldSnapshot view;
        if (c.player != 0) {
            view = viewerSnapshot(*m_match, world, c.player, false);
            view.inputAck = c.processed;
            view.inputQueue =
                static_cast<std::uint8_t>(std::min<std::size_t>(c.pending.size(), 255));
        } else {
            const WorldSnapshot* source = &world;
            if (delayTicks > 0) {
                if (m_spectatorWorlds.empty() ||
                    m_spectatorWorlds.front().first + delayTicks > m_serverTick) {
                    continue; // the delay has not elapsed yet
                }
                source = &m_spectatorWorlds.front().second;
            }
            view = viewerSnapshot(*m_match, *source, 0, true);
            view.tick = source->tick;
        }
        view.sequence = m_snapshotSequence;
        SnapshotEncodeOptions options;
        options.payloadBudget = budget;
        const std::uint32_t viewer = c.player;
        options.priority = [&, viewer](const NetEntity& e) {
            return fpsPriority(*m_match, viewer, e);
        };
        options.critical = [viewer](const NetEntity& e) {
            return e.id == kMatchEntityId || (viewer != 0 && e.id == viewer);
        };
        const WorldSnapshot* baseline = c.history.acknowledged();
        if (baseline != nullptr && baseline->sequence >= view.sequence) {
            baseline = nullptr;
        }
        SnapshotEncodeResult result =
            encodeSnapshot(fpsReplicationSchema(), view, baseline, c.priorities, options);
        send(c, Channel::Snapshot, result.bytes);
        c.lastSentSequence = view.sequence;
        c.lastSentHash = worldHash(result.sent);
        c.history.remember(std::move(result.sent));
        ++m_stats.snapshots;
        m_stats.deferredEntities += result.deferred;
    }
}

namespace
{

// This thread's CPU time, or -1 where the platform has no thread clock.
double threadCpuMilliseconds() noexcept
{
#if defined(CLOCK_THREAD_CPUTIME_ID)
    timespec ts{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0) {
        return static_cast<double>(ts.tv_sec) * 1000.0 + static_cast<double>(ts.tv_nsec) * 1.0e-6;
    }
#endif
    return -1.0;
}

} // namespace

void DedicatedServer::tick(double now)
{
    m_now = now;
    if (m_shutdown) {
        m_pollMilliseconds = 0.0;
        return;
    }
    beginMatch();
    // Warmup ticks run too: commands are consumed (pawns are frozen), so a
    // client that joined early has no backlog when the match starts, and
    // snapshots show the lobby. Only the rules and the bots wait for start.
    const auto start = std::chrono::steady_clock::now();
    const double cpuStart = threadCpuMilliseconds();
    gameplay::TickInputs inputs;
    inputs.purchases = std::move(m_purchases);
    m_purchases.clear();
    for (auto& [peer, cptr] : m_connections) {
        (void)peer;
        Connection& c = *cptr;
        if (c.player == 0 || m_match->player(c.player) == nullptr) {
            continue;
        }
        if (c.resynchronized) {
            c.resynchronized = false;
            ++m_stats.inputGaps;
            inputs.overrides.push_back(c.player);
        }
        unsigned applied = 0;
        while (applied < 2) {
            const auto next = c.pending.find(c.processed + 1);
            if (next == c.pending.end()) {
                break;
            }
            // A second command in one tick only to drain a backlog, and never
            // faster than the tick rate over time.
            if (applied == 1 && c.pending.size() <= 2) {
                break;
            }
            if (!c.commands.take(now)) {
                break;
            }
            inputs.commands.emplace_back(c.player, next->second);
            ++m_stats.commandsApplied;
            c.processed = next->first;
            c.pending.erase(next);
            ++applied;
        }
        if (applied == 0 && !c.pending.empty() && c.pending.begin()->first > c.processed + 1) {
            // Every redundant copy of a command was lost or badly delayed.
            // Wait a quarter second for a late copy, then skip the hole
            // rather than stall the player. Skipping overrides commands the
            // client already predicted, so it is announced like any other
            // override (the epoch), and counted.
            if (++c.gapTicks > m_config.match.tickRate / 4) {
                c.processed = c.pending.begin()->first - 1;
                c.gapTicks = 0;
                ++m_stats.inputGaps;
                inputs.overrides.push_back(c.player);
            }
        } else {
            c.gapTicks = 0;
        }
    }
    gameplay::TickInputs bots = m_match->collectBotInputs();
    for (auto& p : bots.purchases) {
        inputs.purchases.push_back(std::move(p));
    }
    for (auto& cmd : bots.commands) {
        inputs.commands.push_back(cmd);
    }
    const auto simulateStart = std::chrono::steady_clock::now();
    m_match->applyTick(inputs);
    const auto simulateEnd = std::chrono::steady_clock::now();
    // Every applied tick is recorded, the finished phase included, until a
    // rotation or shutdown closes the file, so a replay ends in exactly the
    // server's final state.
    if (m_demo && !m_demo->finished()) {
        m_demo->tick(inputs, m_match->stateHash());
    }
    publishEvents(now);
    // Snapshots are paced by the server's own tick count, which advances in
    // every phase. The match tick stops once the match is finished, so pacing
    // by it sent nothing at all, or every tick, depending on the final
    // tick's parity.
    ++m_serverTick;
    const auto snapshotStart = std::chrono::steady_clock::now();
    if (m_serverTick % m_config.snapshotInterval == 0) {
        sendSnapshots(now);
    }
    const auto flushStart = std::chrono::steady_clock::now();
    m_transport->flush();
    ++m_stats.ticks;
    const auto end = std::chrono::steady_clock::now();
    const double cpuEnd = threadCpuMilliseconds();
    using Ms = std::chrono::duration<double, std::milli>;
    const double ms = Ms(end - start).count() + m_pollMilliseconds;
    if (ms > 2.0) {
        const ServerStats::SlowTick slow{m_match->tick(),
                                         static_cast<std::uint32_t>(m_match->phase()),
                                         ms,
                                         m_pollMilliseconds,
                                         Ms(simulateEnd - simulateStart).count(),
                                         Ms(end - snapshotStart).count(),
                                         Ms(end - flushStart).count(),
                                         cpuStart >= 0.0 ? cpuEnd - cpuStart : -1.0};
        auto& slowest = m_stats.slowTicks;
        if (slowest.size() < 64) {
            slowest.push_back(slow);
        } else {
            // Keep the slowest: the maximum tick is always explained.
            const auto least =
                std::min_element(slowest.begin(), slowest.end(), [](const auto& a, const auto& b) {
                    return a.milliseconds < b.milliseconds;
                });
            if (least->milliseconds < ms) {
                slowest.erase(least);
                slowest.push_back(slow);
            }
        }
    }
    m_stats.maxTickMilliseconds = std::max(m_stats.maxTickMilliseconds, ms);
    m_stats.totalTickMilliseconds += ms;
    ++m_stats.tickHistogram[std::min<std::size_t>(static_cast<std::size_t>(ms / 0.05),
                                                  m_stats.tickHistogram.size() - 1)];
    m_pollMilliseconds = 0.0;
}

void DedicatedServer::rotate(std::optional<std::size_t> index)
{
    if (m_demo && !m_demo->finished()) {
        m_demo->finish();
    }
    m_detached.clear();
    const std::size_t next = index.value_or((m_mapIndex + 1) % m_config.rotation.size());
    loadMatch(next);
    ++m_stats.maps;
    // Humans rejoin first, keeping their ids; bots then fill what is left.
    for (auto& [peer, cptr] : m_connections) {
        (void)peer;
        Connection& c = *cptr;
        c.history.clear();
        c.priorities = PriorityAccumulator{};
        if (c.player != 0) {
            if (m_match->join(c.player, false)) {
                if (m_demo) {
                    m_demo->join(c.player, false, m_match->player(c.player)->team);
                }
            } else {
                c.player = 0;
                send(c, Channel::Reliable, encodeRpc({0, "server full"}));
                continue;
            }
        }
        if (c.welcomed) {
            welcome(c);
        }
    }
    balanceBots();
    beginMatch();
}

std::string DedicatedServer::console(std::string_view command)
{
    const auto args = words(command);
    if (args.empty()) {
        return "empty command";
    }
    if (args[0] == "status") {
        std::ostringstream s;
        s << "map=" << mapPath() << " phase=" << gameplay::matchPhaseName(m_match->phase())
          << " round=" << m_match->state().round << " tick=" << m_match->tick()
          << " players=" << m_match->state().players.size() << " humans=" << humans()
          << " connections=" << m_connections.size();
        return s.str();
    }
    if (args[0] == "players") {
        std::ostringstream s;
        for (const auto& [id, p] : m_match->state().players) {
            s << id << (p.bot ? " bot" : " human") << " team=" << static_cast<unsigned>(p.team)
              << " k=" << p.kills << " d=" << p.deaths << "; ";
        }
        return s.str();
    }
    if (args[0] == "nextmap") {
        rotate();
        return "map " + mapPath();
    }
    if (args[0] == "map" && args.size() == 2) {
        const auto it = std::find(m_config.rotation.begin(), m_config.rotation.end(), args[1]);
        if (it == m_config.rotation.end()) {
            return "map not in rotation";
        }
        rotate(static_cast<std::size_t>(it - m_config.rotation.begin()));
        return "map " + mapPath();
    }
    if (args[0] == "kick" && args.size() == 2) {
        const auto id = parseU32(args[1]);
        for (auto& [peer, c] : m_connections) {
            if (id && c->player == *id) {
                const std::uint32_t player = c->player;
                c->player = 0;
                m_transport->disconnect(peer);
                dropPlayer(player);
                return "kicked " + std::to_string(player);
            }
        }
        return "no such player";
    }
    if (args[0] == "shutdown") {
        m_shutdown = true;
        if (m_demo && !m_demo->finished()) {
            m_demo->finish();
        }
        for (auto& [peer, c] : m_connections) {
            (void)peer;
            if (c->secure->established()) {
                send(*c, Channel::Reliable, Bytes{static_cast<std::uint8_t>(Message::Goodbye)});
            }
        }
        m_transport->flush();
        return "shutting down";
    }
    return "unknown command";
}

std::vector<SentRecord> DedicatedServer::lastSent() const
{
    std::vector<SentRecord> out;
    for (const auto& [peer, c] : m_connections) {
        (void)peer;
        if (c->player != 0) {
            out.push_back({c->player, c->account, c->lastSentSequence, c->lastSentHash});
        }
    }
    return out;
}

// =============================================================================
// Client
// =============================================================================

NetworkClient::NetworkClient(std::unique_ptr<INetTransport> transport, ClientConfig config)
    : m_transport(std::move(transport)), m_config(std::move(config))
{
    if (!m_transport || !m_config.loadMap || m_config.credentials.account == 0 ||
        isZero(m_config.credentials.key)) {
        throw std::invalid_argument("invalid client configuration");
    }
}

NetworkClient::~NetworkClient() = default;

bool NetworkClient::connect(std::string_view host, std::uint16_t port)
{
    m_peer = m_transport->connect(host, port);
    return m_peer != 0;
}

bool NetworkClient::ready() const
{
    return m_session && m_session->established() && !m_disconnected;
}

void NetworkClient::send(Channel channel, const Bytes& bytes)
{
    if (!ready()) {
        return;
    }
    const Bytes sealed = m_session->seal(channel, bytes);
    if (!sealed.empty()) {
        m_transport->send(m_peer, channel, sealed);
        m_transport->flush();
    }
}

bool NetworkClient::rpc(std::string text)
{
    if (!ready()) {
        return false;
    }
    try {
        send(Channel::Reliable, encodeRpc({++m_rpc, std::move(text)}));
    } catch (const std::invalid_argument&) {
        return false;
    }
    return true;
}

bool NetworkClient::reportWorld()
{
    if (m_world.sequence == 0) {
        return false;
    }
    return rpc("report " + std::to_string(m_world.sequence) + ' ' +
               std::to_string(worldHash(m_world)));
}

bool NetworkClient::requestJoin()
{
    return rpc("join");
}

bool NetworkClient::requestSpectate()
{
    return rpc("spectate");
}

void NetworkClient::fail(std::string reason)
{
    m_failure = std::move(reason);
    m_disconnected = true;
    m_inGame = false;
    if (m_peer != 0) {
        m_transport->disconnect(m_peer);
        m_transport->flush();
    }
}

void NetworkClient::onWelcome(const Welcome& w)
{
    if (w.protocol != protocolVersion || w.schemaHash != fpsReplicationSchema().hash()) {
        fail("protocol or replication schema mismatch");
        return;
    }
    auto map = m_config.loadMap(w.mapName);
    if (!map || map->contentHash != w.mapHash) {
        fail("map " + w.mapName + " missing or different from the server's");
        return;
    }
    m_map = std::move(map);
    m_physics = makeMapWorld(*m_map, w.tickRate);
    m_controller =
        std::make_unique<physics::CharacterController>(*m_physics, gameplay::fpsCharacterConfig());
    const gameplay::MapSpawn& anchor = m_map->spawns[gameplay::kAttackers].front();
    m_controller->spawn(glm::dvec3(anchor.feet), anchor.yaw);
    m_welcome = w;
    m_world = WorldSnapshot{};
    m_history.clear();
    m_pending.clear();
    m_base = gameplay::PawnState{};
    m_predicted = gameplay::PawnState{};
    m_haveBase = false;
    m_baseSequence = 0;
    m_remote.clear();
    m_delay = AdaptiveDelay{0.035, 0.25};
    m_haveOffset = false;
    m_nextCommand = -1.0;
    m_inGame = true;
    ++m_stats.mapChanges;
}

void NetworkClient::reconcile(double now)
{
    (void)now;
    if (m_welcome.playerId == 0) {
        return;
    }
    const auto it = m_world.entities.find(m_welcome.playerId);
    if (it == m_world.entities.end()) {
        return;
    }
    const auto owner = netOwner(it->second);
    if (!owner) {
        return;
    }
    const gameplay::PawnState authoritative = fromNetOwner(*owner);
    const std::uint32_t ack = m_world.inputAck;
    if (m_haveBase && ack < m_baseSequence) {
        return;
    }
    std::optional<gameplay::PawnState> predicted;
    while (!m_pending.empty() && m_pending.front().command.sequence <= ack) {
        if (m_pending.front().command.sequence == ack) {
            predicted = m_pending.front().after;
        }
        m_pending.pop_front();
    }
    if (!predicted && m_haveBase && ack == m_baseSequence) {
        predicted = m_base;
    }
    const bool same = predicted && gameplay::bitwiseEqual(*predicted, authoritative);
    if (predicted && !same) {
        ++m_stats.corrections;
        if (owner->epoch != m_epoch) {
            ++m_stats.explainedCorrections;
        } else {
            ++m_stats.predictionErrors;
        }
    }
    m_base = authoritative;
    m_baseSequence = ack;
    m_epoch = owner->epoch;
    m_haveBase = true;
    if (!same) {
        const float dt = 1.0f / static_cast<float>(m_welcome.tickRate);
        gameplay::PawnState state = m_base;
        for (Pending& p : m_pending) {
            gameplay::stepPawn(state, p.command, *m_controller, dt);
            p.after = state;
        }
    }
    m_predicted = m_pending.empty() ? m_base : m_pending.back().after;
}

void NetworkClient::onSnapshot(std::span<const std::uint8_t> bytes, double now)
{
    const auto header = peekSnapshotHeader(bytes);
    if (!header || header->first <= m_world.sequence) {
        return;
    }
    const WorldSnapshot* baseline = nullptr;
    if (header->second != 0) {
        baseline = m_history.find(header->second);
        if (baseline == nullptr) {
            ++m_stats.decodeFailures;
            return;
        }
    }
    auto decoded = decodeSnapshot(fpsReplicationSchema(), bytes, baseline);
    if (!decoded) {
        ++m_stats.decodeFailures;
        return;
    }
    ++m_stats.snapshots;
    m_stats.snapshotBytes += bytes.size();
    m_world = std::move(*decoded);
    m_history.remember(m_world);

    const double rate = static_cast<double>(m_welcome.tickRate);
    const double serverTime = static_cast<double>(m_world.tick) / rate;
    const double sample = serverTime - now;
    // Track the earliest arrival (least delayed sample) quickly and drift
    // slowly otherwise, so jitter does not shake the render clock.
    if (!m_haveOffset || sample > m_timeOffset) {
        m_timeOffset = sample;
        m_haveOffset = true;
    } else {
        m_timeOffset += (sample - m_timeOffset) * 0.01;
    }
    m_delay.observe(serverTime, now);

    for (const auto& [id, e] : m_world.entities) {
        if (id == m_welcome.playerId && !m_welcome.spectator) {
            continue;
        }
        const auto pawn = netPawn(e);
        if (!pawn) {
            continue;
        }
        auto [it, inserted] = m_remote.try_emplace(id, lerpPawn);
        (void)inserted;
        auto& buffer = it->second;
        if (const auto t = buffer.newestTime()) {
            const auto last = buffer.sample(*t);
            // A respawn or teleport: do not slide across the map.
            if (last &&
                (glm::distance(last->feet, pawn->feet) > 4.0f || last->alive != pawn->alive)) {
                buffer.clear();
            }
        }
        buffer.push(serverTime, *pawn);
    }
    for (auto it = m_remote.begin(); it != m_remote.end();) {
        if (!m_world.entities.contains(it->first)) {
            it = m_remote.erase(it);
        } else {
            ++it;
        }
    }
    // Pacing feedback: keep one or two commands waiting at the server.
    if (m_nextCommand >= 0.0) {
        const double step = 1.0 / rate;
        if (m_world.inputQueue > 3) {
            m_nextCommand += 0.25 * step;
        } else if (m_world.inputQueue == 0) {
            m_nextCommand -= 0.25 * step;
        }
    }
    reconcile(now);
    // Commands carry the acknowledgement; without them (a spectator) send one.
    if (m_welcome.spectator || now - m_lastCommandSent > 0.1) {
        send(Channel::Snapshot, encodeAck(m_world.sequence));
    }
}

void NetworkClient::poll(double now)
{
    for (NetEvent& event : m_transport->poll()) {
        if (event.peer != m_peer) {
            continue;
        }
        if (event.kind == EventKind::Disconnected) {
            m_disconnected = true;
            m_inGame = false;
            continue;
        }
        if (event.kind == EventKind::Connected) {
            m_session = std::make_unique<SecureSession>(m_config.credentials, now);
            m_transport->send(m_peer, Channel::Reliable, m_session->hello());
            m_transport->flush();
            continue;
        }
        if (!m_session) {
            continue;
        }
        if (!m_session->established()) {
            const auto response = m_session->handshake(event.bytes, now);
            if (response) {
                if (!response->empty()) {
                    m_transport->send(m_peer, Channel::Reliable, *response);
                    m_transport->flush();
                }
            } else {
                fail("server authentication failed");
            }
            continue;
        }
        const auto plain = m_session->open(event.channel, event.bytes);
        if (!plain || plain->empty()) {
            continue;
        }
        const auto type = static_cast<Message>((*plain)[0]);
        if (type == Message::Goodbye) {
            m_disconnected = true;
            m_inGame = false;
        } else if (type == Message::Welcome) {
            if (const auto w = decodeWelcome(*plain)) {
                onWelcome(*w);
            }
        } else if (type == Message::Rpc) {
            if (const auto rpc = decodeRpc(*plain)) {
                if (rpc->text != "authenticated") {
                    m_events.push_back(rpc->text);
                    if (m_events.size() > 256) {
                        m_events.erase(m_events.begin());
                    }
                }
            }
        } else if (type == Message::Clock) {
            if (const auto sample = decodeClock(*plain)) {
                m_clock.sample(static_cast<double>(sample->clientMicros) / 1.0e6,
                               static_cast<double>(sample->serverMicros) / 1.0e6, now);
            }
        } else if (type == Message::Snapshot && event.channel == Channel::Snapshot && m_inGame) {
            onSnapshot(*plain, now);
        }
    }
    if (ready() && now - m_lastClock >= 1.0) {
        m_lastClock = now;
        send(Channel::Reliable,
             encodeClock({static_cast<std::uint64_t>(std::max(now, 0.0) * 1.0e6), 0}));
    }
}

unsigned NetworkClient::commandsDue(double now)
{
    if (!m_inGame || m_welcome.playerId == 0 || !ready()) {
        return 0;
    }
    const double step = 1.0 / static_cast<double>(m_welcome.tickRate);
    if (m_nextCommand < 0.0 || now - m_nextCommand > 0.25) {
        m_nextCommand = now;
    }
    unsigned due = 0;
    while (now >= m_nextCommand && due < 4) {
        m_nextCommand += step;
        ++due;
    }
    return due;
}

double NetworkClient::viewTick(double now) const
{
    const double t =
        (now + m_timeOffset - m_delay.delay()) * static_cast<double>(m_welcome.tickRate);
    return std::max(0.0, t);
}

bool NetworkClient::sendCommand(InputCommand c, double now)
{
    if (!m_inGame || m_welcome.playerId == 0 || !ready() || !m_controller) {
        return false;
    }
    c.sequence = m_sequence + 1;
    const double view = viewTick(now);
    const double whole = std::floor(view);
    c.viewTick = static_cast<std::uint32_t>(std::min(whole, 4.0e9));
    c.viewFraction = static_cast<std::uint8_t>(std::clamp((view - whole) * 256.0, 0.0, 255.0));
    if (!validInput(c)) {
        return false;
    }
    m_sequence = c.sequence;
    const float dt = 1.0f / static_cast<float>(m_welcome.tickRate);
    gameplay::PawnState next = m_predicted;
    gameplay::PawnStepResult r = gameplay::stepPawn(next, c, *m_controller, dt);
    m_pending.push_back({c, next});
    m_predicted = next;
    for (auto& shot : r.shots) {
        m_shots.push_back(shot);
    }
    if (m_shots.size() > 256) {
        m_shots.erase(m_shots.begin(), m_shots.begin() + 128);
    }
    if (m_pending.size() > 512) {
        m_pending.pop_front();
    }
    InputBundle bundle;
    bundle.snapshotAck = m_world.sequence;
    const std::size_t count = std::min<std::size_t>(kMaxBundledCommands, m_pending.size());
    for (std::size_t i = m_pending.size() - count; i < m_pending.size(); ++i) {
        bundle.commands.push_back(m_pending[i].command);
    }
    send(Channel::Snapshot, encodeInputBundle(bundle));
    m_lastCommandSent = now;
    ++m_stats.commandsSent;
    return true;
}

std::optional<NetPawn> NetworkClient::remotePawn(std::uint32_t id, double now) const
{
    const auto it = m_remote.find(id);
    if (it == m_remote.end() || !m_world.entities.contains(id)) {
        return std::nullopt;
    }
    return it->second.sample(viewTick(now) / static_cast<double>(m_welcome.tickRate));
}

std::vector<std::uint32_t> NetworkClient::pawnIds() const
{
    std::vector<std::uint32_t> ids;
    for (const auto& [id, e] : m_world.entities) {
        if (e.has(kNetPawn)) {
            ids.push_back(id);
        }
    }
    return ids;
}

std::vector<std::string> NetworkClient::takeEvents()
{
    std::vector<std::string> out = std::move(m_events);
    m_events.clear();
    return out;
}

std::vector<gameplay::PawnShot> NetworkClient::takePredictedShots()
{
    std::vector<gameplay::PawnShot> out = std::move(m_shots);
    m_shots.clear();
    return out;
}

} // namespace ge::net
