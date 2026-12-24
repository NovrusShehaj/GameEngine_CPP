// engine/include/net/session.h
// The Capstone A dedicated server and network client (M6-02 .. M6-07).
//
// Server tick: purchases queued since the last tick, then at most one command
// per player (two while it has a backlog, never more than the tick rate over
// time), then the bots, then CompetitiveMatch::applyTick, then the demo
// record and, every snapshotInterval ticks, one scheduled snapshot per
// connection. Spectators receive the world delayed by spectatorDelaySeconds.
//
// Client: every command is predicted with the same pawn step the server runs;
// an authoritative owner state that differs bit-for-bit from the prediction
// at the acknowledged command is counted as a prediction error unless the
// server reported an override (epoch). Remote pawns are interpolated behind
// the newest snapshot by an adaptive delay, and that render time is what the
// client stamps into its commands for lag compensation.
#pragma once

#include "net/demo.h"
#include "net/fps_replication.h"
#include "net/security.h"
#include "net/simulation.h"

#include <array>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ge::physics
{
class PhysicsWorld;
class CharacterController;
} // namespace ge::physics

namespace ge::net
{

struct ServerConfig {
    gameplay::MatchConfig match = gameplay::MatchConfig::standard(64);
    // Logical paths in the content pak, cycled after each finished match.
    std::vector<std::string> rotation{"maps/switchyard.level"};
    MapLoader loadMap;
    AccountDirectory accounts;
    ServerIdentity identity; // generated when not valid
    Secret rconKey{};        // all-zero disables RCON
    std::filesystem::path recordingPrefix;
    bool allowSpectators = false;
    double spectatorDelaySeconds = 0.0;
    bool fillBots = false;         // bots fill empty slots; a joining human replaces one
    unsigned expectedPlayers = 10; // humans needed to start when not filling with bots
    unsigned snapshotInterval = 0; // ticks between snapshots; 0 = tickRate / 32
    double downstreamKbps = 60.0;  // per-client target, transport overhead included
    double reconnectGraceSeconds = 60.0;
};

struct ServerStats {
    std::uint64_t sentBytes = 0;
    std::uint64_t sentPackets = 0;
    std::uint64_t rejected = 0;
    std::uint64_t inputs = 0;
    std::uint64_t duplicateInputs = 0;
    std::uint64_t inputGaps = 0;
    std::uint64_t commandsApplied = 0;
    std::uint64_t ticks = 0;
    std::uint64_t snapshots = 0;
    std::uint64_t deferredEntities = 0;
    std::uint64_t maps = 1;
    // Convergence reports: a client's last decoded world against the server's
    // record of what it sent under that sequence.
    std::uint64_t reportsMatched = 0;
    std::uint64_t reportsMismatched = 0;
    std::uint64_t reportsUnknown = 0;
    double maxTickMilliseconds = 0.0;
    double totalTickMilliseconds = 0.0;
    // Tick wall time in 0.05 ms buckets (the last bucket holds >= 20 ms).
    std::array<std::uint64_t, 401> tickHistogram{};
    double tickPercentile(double fraction) const;
    // The 64 slowest ticks over 2 ms (in tick order): where the time went.
    struct SlowTick {
        std::uint32_t tick = 0;
        std::uint32_t phase = 0;
        double milliseconds = 0.0;
        double pollMilliseconds = 0.0;
        double simulateMilliseconds = 0.0;
        double snapshotMilliseconds = 0.0; // encoding and queueing, then the flush
        double flushMilliseconds = 0.0;    // ENet's sends (the syscalls)
        // CPU time this thread spent from the inputs to the flush (the tick
        // less the poll). Far below the matching wall time means the thread
        // waited for a CPU rather than worked. -1 where unavailable.
        double cpuMilliseconds = -1.0;
    };
    std::vector<SlowTick> slowTicks;
};

// What the server last sent one player, for the convergence check.
struct SentRecord {
    std::uint32_t player = 0;
    std::uint32_t account = 0;
    std::uint32_t sequence = 0;
    std::uint64_t hash = 0;
};

class DedicatedServer
{
public:
    DedicatedServer(std::unique_ptr<INetTransport> transport, ServerConfig config);
    ~DedicatedServer();
    DedicatedServer(const DedicatedServer&) = delete;
    DedicatedServer& operator=(const DedicatedServer&) = delete;
    DedicatedServer(DedicatedServer&&) = delete;
    DedicatedServer& operator=(DedicatedServer&&) = delete;

    void poll(double now);
    void tick(double now);
    // status | players | nextmap | map <path> | kick <player> | shutdown
    std::string console(std::string_view command);

    bool shuttingDown() const noexcept
    {
        return m_shutdown;
    }
    bool started() const noexcept
    {
        return m_started;
    }
    bool finished() const;
    std::size_t connected() const noexcept
    {
        return m_connections.size();
    }
    const gameplay::CompetitiveMatch& match() const
    {
        return *m_match;
    }
    const ServerStats& stats() const noexcept
    {
        return m_stats;
    }
    std::uint16_t port() const;
    const std::string& mapPath() const
    {
        return m_config.rotation[m_mapIndex];
    }
    const ServerIdentity& identity() const noexcept
    {
        return m_config.identity;
    }
    std::vector<SentRecord> lastSent() const;

    // M8-07: every public match event, as the RPC text clients receive
    // ("kill A B WEAPON HS", "round W REASON N", "plant P", "defuse P",
    // "detonate", "match W"), for server-side mods. Called inside tick().
    void setEventListener(std::function<void(std::string_view)> listener)
    {
        m_eventListener = std::move(listener);
    }
    // Shows `text` to every player and spectator ("notice TEXT"). Reduced to
    // printable ASCII and 160 characters, so a mod cannot break the protocol.
    void announce(std::string_view text);

private:
    struct Connection;
    struct Detached {
        std::uint32_t player = 0;
        double since = 0.0;
    };
    void send(Connection& c, Channel channel, const Bytes& bytes);
    void broadcast(const std::string& text, bool includeSpectators = true);
    void handleRpc(Connection& c, const Rpc& rpc, double now);
    void handleInput(Connection& c, const InputBundle& bundle);
    void welcome(Connection& c);
    void joinPlayer(Connection& c);
    void dropPlayer(std::uint32_t player);
    void beginMatch();
    void loadMatch(std::size_t mapIndex);
    void rotate(std::optional<std::size_t> index = std::nullopt);
    void sendSnapshots(double now);
    void publishEvents(double now);
    std::uint32_t humans() const;
    std::uint32_t allocatePlayerId();
    void balanceBots();

    std::unique_ptr<INetTransport> m_transport;
    std::function<void(std::string_view)> m_eventListener;
    ServerConfig m_config;
    std::shared_ptr<const gameplay::MapData> m_map;
    std::unique_ptr<gameplay::CompetitiveMatch> m_match;
    std::map<PeerId, std::unique_ptr<Connection>> m_connections;
    std::map<std::uint32_t, Detached> m_detached; // account -> parked player
    std::map<std::uint32_t, std::uint32_t> m_accountPlayer;
    std::unique_ptr<DemoWriter> m_demo;
    std::vector<std::pair<std::uint32_t, std::string>> m_purchases;
    std::deque<std::pair<std::uint32_t, WorldSnapshot>> m_spectatorWorlds;
    std::deque<std::pair<std::uint32_t, std::string>> m_spectatorEvents;
    ServerStats m_stats;
    double m_pollMilliseconds = 0.0;
    double m_now = 0.0;
    std::uint32_t m_snapshotSequence = 0;
    std::uint32_t m_serverTick = 0; // counts every tick() call, warmup included
    std::uint32_t m_nextPlayer = 0;
    unsigned m_recordingIndex = 0;
    std::size_t m_mapIndex = 0;
    bool m_started = false;
    bool m_shutdown = false;
};

struct ClientConfig {
    ClientCredentials credentials;
    MapLoader loadMap;
};

struct ClientStats {
    std::uint64_t snapshots = 0;
    std::uint64_t snapshotBytes = 0;
    std::uint64_t decodeFailures = 0;
    std::uint64_t commandsSent = 0;
    std::uint64_t corrections = 0;          // owner state differed from the prediction
    std::uint64_t explainedCorrections = 0; // ... and the server reported an override
    std::uint64_t predictionErrors = 0;     // ... with no override: a real desync
    std::uint64_t mapChanges = 0;
};

class NetworkClient
{
public:
    NetworkClient(std::unique_ptr<INetTransport> transport, ClientConfig config);
    ~NetworkClient();
    NetworkClient(const NetworkClient&) = delete;
    NetworkClient& operator=(const NetworkClient&) = delete;
    NetworkClient(NetworkClient&&) = delete;
    NetworkClient& operator=(NetworkClient&&) = delete;

    bool connect(std::string_view host, std::uint16_t port);
    void poll(double now);
    bool requestJoin();
    bool requestSpectate();
    bool rpc(std::string text);
    // Asks the server to verify this client's last decoded world ("report").
    bool reportWorld();

    // Authenticated.
    bool ready() const;
    // Welcomed and holding the matching map.
    bool inGame() const noexcept
    {
        return m_inGame;
    }
    bool spectator() const noexcept
    {
        return m_welcome.spectator;
    }
    bool disconnected() const noexcept
    {
        return m_disconnected;
    }
    const std::string& failure() const noexcept
    {
        return m_failure;
    }
    std::uint32_t playerId() const noexcept
    {
        return m_welcome.playerId;
    }
    const Welcome& welcome() const noexcept
    {
        return m_welcome;
    }

    // How many commands are due now. Paced at the tick rate on the local
    // clock, nudged by the server's queue report so the server always has
    // one or two commands waiting and never a growing backlog.
    unsigned commandsDue(double now);
    // Stamps sequence and view tick, predicts, and sends the newest commands.
    bool sendCommand(InputCommand intent, double now);

    const WorldSnapshot& world() const noexcept
    {
        return m_world;
    }
    const gameplay::PawnState& predicted() const noexcept
    {
        return m_predicted;
    }
    std::optional<NetMatch> match() const
    {
        return netMatch(m_world);
    }
    // Interpolated remote pawn, or nullopt when the server stopped sending
    // it (culled or gone).
    std::optional<NetPawn> remotePawn(std::uint32_t id, double now) const;
    std::vector<std::uint32_t> pawnIds() const;
    // Render time of remote entities, in server ticks.
    double viewTick(double now) const;
    double interpolationDelay() const noexcept
    {
        return m_delay.delay();
    }
    double rtt() const noexcept
    {
        return m_clock.rtt();
    }
    const gameplay::MapData* map() const noexcept
    {
        return m_map.get();
    }
    const physics::PhysicsWorld* physics() const noexcept
    {
        return m_physics.get();
    }
    std::uint32_t lastSequence() const noexcept
    {
        return m_sequence;
    }
    const ClientStats& stats() const noexcept
    {
        return m_stats;
    }
    std::vector<std::string> takeEvents();
    // Shots the local prediction fired since the last take (for effects).
    std::vector<gameplay::PawnShot> takePredictedShots();

private:
    void send(Channel channel, const Bytes& bytes);
    void onWelcome(const Welcome& welcome);
    void onSnapshot(std::span<const std::uint8_t> bytes, double now);
    void reconcile(double now);
    void fail(std::string reason);

    std::unique_ptr<INetTransport> m_transport;
    ClientConfig m_config;
    std::unique_ptr<SecureSession> m_session;
    PeerId m_peer = 0;
    Welcome m_welcome;
    bool m_inGame = false;
    bool m_disconnected = false;
    std::string m_failure;
    std::uint32_t m_rpc = 0;
    std::uint32_t m_sequence = 0;
    std::shared_ptr<const gameplay::MapData> m_map;
    std::unique_ptr<physics::PhysicsWorld> m_physics;
    std::unique_ptr<physics::CharacterController> m_controller;
    WorldSnapshot m_world;
    SnapshotHistory m_history;
    struct Pending {
        InputCommand command;
        gameplay::PawnState after;
    };
    std::deque<Pending> m_pending;
    gameplay::PawnState m_base;
    gameplay::PawnState m_predicted;
    std::uint32_t m_baseSequence = 0;
    std::uint32_t m_epoch = 0;
    bool m_haveBase = false;
    std::map<std::uint32_t, InterpolationBuffer<NetPawn>> m_remote;
    AdaptiveDelay m_delay{0.035, 0.25};
    double m_timeOffset = 0.0;
    bool m_haveOffset = false;
    double m_nextCommand = -1.0;
    double m_lastCommandSent = -1.0e9;
    ClockSync m_clock;
    double m_lastClock = -10.0;
    std::vector<std::string> m_events;
    std::vector<gameplay::PawnShot> m_shots;
    ClientStats m_stats;
};

} // namespace ge::net
