// games/capstone_fps/server_main.cpp
// geserver: the Capstone A dedicated server (M6-02).
//
// Headless (D-10): no window, GPU or audio. Fixed 64 Hz tick with a 128 Hz
// option, bounded catch-up, an interactive console on stdin (a reader thread,
// so it works the same on Linux and Windows), encrypted RCON, map rotation
// through the cooked content pak, demo recording and graceful shutdown on
// SIGINT/SIGTERM or the "shutdown" command.
#include "common/content.h"
#include "common/crash_reporting.h"
#include "core/environment.h"
#include "net/session.h"
#include "server_mods.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>

#ifndef _WIN32
#include <poll.h>
#include <unistd.h>
#endif

namespace
{

std::atomic<bool> g_interrupted{false};

void onSignal(int /*signal*/)
{
    g_interrupted.store(true);
}

// Reads console lines on a background thread. On POSIX it polls fd 0 with a
// timeout and reads it directly: a thread blocked inside stdio's getline holds
// the stdin FILE lock, and glibc's exit-time stream flush then waits on that
// lock forever whenever stdin is an open pipe (a supervisor, CI). The thread is
// joined at shutdown. Windows uses std::getline (blocking; detached) and is
// not yet verified.
class ConsoleReader
{
public:
    ConsoleReader()
    {
#ifndef _WIN32
        m_thread = std::thread([this] {
            ge::diagnostics::prepareThreadForCrashReports();
            std::string partial;
            char buffer[256];
            while (!m_stop.load()) {
                pollfd fd{STDIN_FILENO, POLLIN, 0};
                const int ready = ::poll(&fd, 1, 50);
                if (ready <= 0) {
                    continue;
                }
                const ssize_t n = ::read(STDIN_FILENO, buffer, sizeof(buffer));
                if (n <= 0) {
                    return; // end of input: the console is closed
                }
                partial.append(buffer, static_cast<std::size_t>(n));
                std::size_t eol = 0;
                while ((eol = partial.find('\n')) != std::string::npos) {
                    push(partial.substr(0, eol));
                    partial.erase(0, eol + 1);
                }
                if (partial.size() > 4096) {
                    partial.clear();
                }
            }
        });
#else
        std::thread([this] {
            ge::diagnostics::prepareThreadForCrashReports();
            std::string line;
            while (std::getline(std::cin, line)) {
                push(line);
            }
        }).detach();
#endif
    }
    ~ConsoleReader()
    {
        m_stop.store(true);
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }
    ConsoleReader(const ConsoleReader&) = delete;
    ConsoleReader& operator=(const ConsoleReader&) = delete;
    ConsoleReader(ConsoleReader&&) = delete;
    ConsoleReader& operator=(ConsoleReader&&) = delete;

    bool next(std::string& out)
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_lines.empty()) {
            return false;
        }
        out = std::move(m_lines.front());
        m_lines.pop_front();
        return true;
    }

private:
    void push(std::string line)
    {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_lines.size() < 256) {
            m_lines.push_back(std::move(line));
        }
    }
    std::mutex m_mutex;
    std::deque<std::string> m_lines;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

std::string readFile(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("cannot read " + path.string());
    }
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

void usage()
{
    std::cout
        << "geserver - Capstone A dedicated server\n\n"
           "  --accounts FILE        player accounts ('<id> <64 hex key>' per line; required)\n"
           "  --content PAK          cooked content (default: capstone.gepak next to geserver)\n"
           "  --map PATH             add a map to the rotation (default maps/switchyard.level)\n"
           "  --bind ADDR --port N   listen address (default 127.0.0.1:7777)\n"
           "  --tick-rate 64|128     simulation rate (default 64)\n"
           "  --players N            humans needed to start without bots (default 10)\n"
           "  --bots                 fill empty slots with bots; humans replace them\n"
           "  --rounds N             rounds to win (default 5)\n"
           "  --round-seconds N      round length (default 105)\n"
           "  --buy-seconds N        buy time (default 6)\n"
           "  --allow-spectators     accept trusted spectators\n"
           "  --spectator-delay S    delay spectators' view and kill feed by S seconds\n"
           "  --kbps N               per-client downstream budget (default 60)\n"
           "  --record PREFIX        write PREFIX.<n>.gedemo per map\n"
           "  --exit-after-match     exit when the first match finishes (CI)\n"
           "  --mod FILE.lua         load a sandboxed Lua mod (repeatable; docs/MODDING.md)\n"
        << capstone::kCrashUsage
        << "\n"
           "Environment: GE_SERVER_KEY (Ed25519 seed, 64 hex; generated if unset),\n"
           "             GE_RCON_KEY (enables RCON).\n"
           "Console: status | players | nextmap | map PATH | kick ID | shutdown\n";
}

} // namespace

int main(int argc, char** argv)
{
    try {
        capstone::installCrashReporting(argc, argv, "geserver");
        ge::net::ServerConfig config;
        std::filesystem::path contentPath = capstone::defaultContentPath(argv[0]);
        std::filesystem::path accountsPath;
        std::string bind = "127.0.0.1";
        unsigned port = 7777;
        unsigned tickRate = 64;
        unsigned rounds = 5;
        double roundSeconds = 105.0;
        double buySeconds = 6.0;
        bool exitAfterMatch = false;
        std::vector<std::string> maps;
        std::vector<std::filesystem::path> mods;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            const auto value = [&]() -> std::string {
                if (i + 1 >= argc) {
                    throw std::invalid_argument("missing value for " + arg);
                }
                return argv[++i];
            };
            if (arg == "--help" || arg == "-h") {
                usage();
                return 0;
            } else if (arg == "--bots") {
                config.fillBots = true;
            } else if (arg == "--allow-spectators") {
                config.allowSpectators = true;
            } else if (arg == "--exit-after-match") {
                exitAfterMatch = true;
            } else if (arg == "--accounts") {
                accountsPath = value();
            } else if (arg == "--content") {
                contentPath = value();
            } else if (arg == "--map") {
                maps.push_back(value());
            } else if (arg == "--bind") {
                bind = value();
            } else if (arg == "--port") {
                port = static_cast<unsigned>(std::stoul(value()));
            } else if (arg == "--tick-rate") {
                tickRate = static_cast<unsigned>(std::stoul(value()));
            } else if (arg == "--players") {
                config.expectedPlayers = static_cast<unsigned>(std::stoul(value()));
            } else if (arg == "--rounds") {
                rounds = static_cast<unsigned>(std::stoul(value()));
            } else if (arg == "--round-seconds") {
                roundSeconds = std::stod(value());
            } else if (arg == "--buy-seconds") {
                buySeconds = std::stod(value());
            } else if (arg == "--spectator-delay") {
                config.spectatorDelaySeconds = std::stod(value());
            } else if (arg == "--kbps") {
                config.downstreamKbps = std::stod(value());
            } else if (arg == "--record") {
                config.recordingPrefix = value();
            } else if (arg == "--mod") {
                mods.emplace_back(value());
            } else {
                throw std::invalid_argument("unknown option " + arg + " (see --help)");
            }
        }
        if (accountsPath.empty()) {
            throw std::invalid_argument("--accounts is required");
        }
        if (port == 0 || port > 65535 || !(roundSeconds >= 5.0) || !(buySeconds > 0.0)) {
            throw std::invalid_argument("option out of range");
        }
        config.accounts = ge::net::AccountDirectory::parse(readFile(accountsPath));
        if (const auto seed = ge::environmentVariable("GE_SERVER_KEY")) {
            config.identity = ge::net::ServerIdentity::fromSeed(ge::net::secretFromHex(*seed));
        }
        if (const auto rcon = ge::environmentVariable("GE_RCON_KEY")) {
            config.rconKey = ge::net::secretFromHex(*rcon);
        }
        config.match = ge::gameplay::MatchConfig::standard(tickRate);
        config.match.roundsToWin = rounds;
        config.match.roundTicks = static_cast<unsigned>(roundSeconds * tickRate);
        config.match.buyTicks = static_cast<unsigned>(buySeconds * tickRate);
        config.match.buyWindowTicks =
            std::min(config.match.buyWindowTicks, config.match.roundTicks);
        if (!maps.empty()) {
            config.rotation = maps;
        }
        capstone::Content content(contentPath);
        config.loadMap = content.loader();
        if (!config.recordingPrefix.empty() && !mods.empty()) {
            // Mods only observe, so a recording stays exact; say so in the log.
            std::cout << "mods observe only: recordings are unaffected\n";
        }

        ge::net::DedicatedServer server(
            ge::net::makeEnetTransport(bind, static_cast<std::uint16_t>(port)), config);
        std::signal(SIGINT, onSignal);
        std::signal(SIGTERM, onSignal);
        capstone::ServerMods serverMods(server, [](const std::string& line) {
            std::cout << line << '\n' << std::flush;
        });
        for (const auto& mod : mods) {
            std::string error;
            if (!serverMods.load(mod, &error)) {
                throw std::runtime_error("cannot load mod: " + error);
            }
            std::cout << "mod loaded: " << mod.filename().string() << '\n' << std::flush;
        }
        ConsoleReader console;

        const auto start = std::chrono::steady_clock::now();
        const auto interval = std::chrono::nanoseconds(1000000000 / tickRate);
        auto next = start;
        std::cout << "listening " << server.port() << " tick_rate=" << tickRate
                  << " map=" << server.mapPath()
                  << " identity=" << ge::net::secretToHex(server.identity().publicKey) << '\n'
                  << std::flush;
        double finishedAt = -1.0;
        const auto seconds = [&] {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        };
        while (!server.shuttingDown()) {
            const auto now = std::chrono::steady_clock::now();
            const double t = std::chrono::duration<double>(now - start).count();
            server.poll(t);
            std::string line;
            while (console.next(line)) {
                std::cout << server.console(line) << '\n' << std::flush;
            }
            if (g_interrupted.load()) {
                std::cout << server.console("shutdown") << '\n' << std::flush;
                break;
            }
            if (now >= next) {
                server.tick(t);
                next += interval;
                // Bounded catch-up: at most four ticks behind, never a
                // variable time step.
                if (now - next > interval * 4) {
                    next = now + interval;
                }
            }
            if (server.finished()) {
                if (finishedAt < 0.0) {
                    finishedAt = t;
                    std::cout << "match finished: attackers="
                              << server.match().state().score[ge::gameplay::kAttackers]
                              << " defenders="
                              << server.match().state().score[ge::gameplay::kDefenders] << '\n'
                              << std::flush;
                }
                // Keep serving for a while so clients can report convergence.
                if (t - finishedAt > (exitAfterMatch ? 6.0 : 8.0)) {
                    if (exitAfterMatch) {
                        break;
                    }
                    std::cout << server.console("nextmap") << '\n' << std::flush;
                    finishedAt = -1.0;
                }
            }
            std::this_thread::sleep_until(
                std::min(next, std::chrono::steady_clock::now() + std::chrono::milliseconds(1)));
        }
        if (!server.shuttingDown()) {
            server.console("shutdown");
        }
        for (unsigned i = 0; i < 40; ++i) {
            server.poll(seconds());
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        const ge::net::ServerStats& s = server.stats();
        std::cout << "{\"server\":{\"ticks\":" << s.ticks
                  << ",\"max_tick_ms\":" << s.maxTickMilliseconds
                  << ",\"p50_tick_ms\":" << s.tickPercentile(0.5)
                  << ",\"p99_tick_ms\":" << s.tickPercentile(0.99)
                  << ",\"p999_tick_ms\":" << s.tickPercentile(0.999) << ",\"mean_tick_ms\":"
                  << (s.ticks ? s.totalTickMilliseconds / static_cast<double>(s.ticks) : 0.0)
                  << ",\"inputs\":" << s.inputs << ",\"duplicate_inputs\":" << s.duplicateInputs
                  << ",\"input_gaps\":" << s.inputGaps << ",\"rejected\":" << s.rejected
                  << ",\"snapshots\":" << s.snapshots << ",\"deferred\":" << s.deferredEntities
                  << ",\"sent_bytes\":" << s.sentBytes << ",\"maps\":" << s.maps
                  << ",\"reports_matched\":" << s.reportsMatched
                  << ",\"reports_mismatched\":" << s.reportsMismatched
                  << ",\"reports_unknown\":" << s.reportsUnknown
                  << ",\"attackers\":" << server.match().state().score[ge::gameplay::kAttackers]
                  << ",\"defenders\":" << server.match().state().score[ge::gameplay::kDefenders]
                  << ",\"finished\":" << (server.finished() ? "true" : "false")
                  << ",\"slow_ticks\":[";
        for (std::size_t i = 0; i < s.slowTicks.size(); ++i) {
            const auto& t = s.slowTicks[i];
            std::cout << (i ? "," : "") << "{\"tick\":" << t.tick << ",\"phase\":" << t.phase
                      << ",\"ms\":" << t.milliseconds << ",\"poll_ms\":" << t.pollMilliseconds
                      << ",\"simulate_ms\":" << t.simulateMilliseconds
                      << ",\"snapshot_ms\":" << t.snapshotMilliseconds
                      << ",\"flush_ms\":" << t.flushMilliseconds
                      << ",\"cpu_ms\":" << t.cpuMilliseconds << "}";
        }
        std::cout << "]}}" << '\n' << std::flush;
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "geserver: " << e.what() << '\n';
        return 1;
    }
}
