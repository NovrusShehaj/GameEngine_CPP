// games/capstone_fps/bot_main.cpp
// geclients: scripted network players for load, soak and regression runs
// (M6-09). Each client is a full NetworkClient (own encrypted session,
// prediction, interpolation) driven by the same bot brain the server uses for
// its own bots, so a "ten clients finish a match" run exercises real players'
// paths. At the end each client asks the server to verify its last decoded
// world, and the run prints one JSON line per client.
#include "common/content.h"
#include "common/crash_reporting.h"
#include "net/client_bot.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>

namespace
{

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

} // namespace

int main(int argc, char** argv)
{
    try {
        capstone::installCrashReporting(argc, argv, "geclients");
        std::string host = "127.0.0.1";
        unsigned port = 7777;
        unsigned count = 10;
        double timeout = 600.0;
        unsigned matches = 1;
        std::filesystem::path accountsPath;
        std::filesystem::path contentPath = capstone::defaultContentPath(argv[0]);
        std::optional<ge::net::Secret> pin;
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (i + 1 >= argc) {
                throw std::invalid_argument("missing value for " + arg);
            }
            const std::string value = argv[++i];
            if (arg == "--host") {
                host = value;
            } else if (arg == "--port") {
                port = static_cast<unsigned>(std::stoul(value));
            } else if (arg == "--count") {
                count = static_cast<unsigned>(std::stoul(value));
            } else if (arg == "--timeout") {
                timeout = std::stod(value);
            } else if (arg == "--matches") {
                matches = static_cast<unsigned>(std::stoul(value));
            } else if (arg == "--accounts") {
                accountsPath = value;
            } else if (arg == "--content") {
                contentPath = value;
            } else if (arg == "--server-key") {
                pin = ge::net::secretFromHex(value);
            } else {
                throw std::invalid_argument("unknown option " + arg);
            }
        }
        if (count == 0 || count > 10 || port == 0 || port > 65535 || accountsPath.empty() ||
            matches == 0) {
            throw std::invalid_argument(
                "usage: geclients --accounts FILE [--count 1..10] [--port N]");
        }
        // Accounts are taken in file order: client i uses the i-th account.
        std::vector<std::pair<std::uint32_t, ge::net::Secret>> accounts;
        {
            std::istringstream lines(readFile(accountsPath));
            std::string line;
            while (std::getline(lines, line)) {
                if (line.empty() || line[0] == '#') {
                    continue;
                }
                std::istringstream row(line);
                std::uint32_t id = 0;
                std::string hex;
                row >> id >> hex;
                accounts.emplace_back(id, ge::net::secretFromHex(hex));
            }
        }
        if (accounts.size() < count) {
            throw std::invalid_argument("not enough accounts for --count");
        }
        capstone::Content content(contentPath);

        struct Bot {
            std::unique_ptr<ge::net::NetworkClient> client;
            ge::net::ClientBot brain;
            bool joined = false;
            unsigned finished = 0; // matches seen to completion
            bool reported = false;
            std::string report;
        };
        std::vector<Bot> bots;
        for (unsigned i = 0; i < count; ++i) {
            ge::net::ClientConfig cfg;
            cfg.credentials.account = accounts[i].first;
            cfg.credentials.key = accounts[i].second;
            cfg.credentials.serverKey = pin;
            cfg.loadMap = content.loader();
            Bot b{std::make_unique<ge::net::NetworkClient>(
                      ge::net::makeEnetTransport("127.0.0.1", 0), cfg),
                  ge::net::ClientBot(0xC11E0000u + i),
                  false,
                  0,
                  false,
                  std::string()};
            if (!b.client->connect(host, static_cast<std::uint16_t>(port))) {
                throw std::runtime_error("connection failed");
            }
            bots.push_back(std::move(b));
        }

        const auto start = std::chrono::steady_clock::now();
        double finishSeen = -1.0;
        for (;;) {
            const double now =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            if (now > timeout) {
                throw std::runtime_error("match timeout");
            }
            bool allDone = true;
            for (Bot& b : bots) {
                ge::net::NetworkClient& c = *b.client;
                c.poll(now);
                if (!c.failure().empty()) {
                    throw std::runtime_error("client failed: " + c.failure());
                }
                if (c.disconnected() && b.finished < matches) {
                    throw std::runtime_error("client disconnected before the match finished");
                }
                if (c.ready() && !b.joined) {
                    b.joined = c.requestJoin();
                }
                b.brain.update(c, now);
                for (const std::string& e : c.takeEvents()) {
                    if (e.starts_with("report ")) {
                        b.report = e.substr(7);
                    }
                }
                const auto m = c.match();
                const bool over = m && static_cast<ge::gameplay::MatchPhase>(m->phase) ==
                                           ge::gameplay::MatchPhase::Finished;
                if (over && b.finished < matches && c.stats().mapChanges == b.finished + 1) {
                    ++b.finished;
                }
                if (b.finished >= matches && !b.reported && finishSeen >= 0.0 &&
                    now - finishSeen > 1.0) {
                    b.reported = c.reportWorld();
                }
                allDone = allDone && b.reported && !b.report.empty();
            }
            const bool allFinished = std::all_of(
                bots.begin(), bots.end(), [&](const Bot& b) { return b.finished >= matches; });
            if (allFinished && finishSeen < 0.0) {
                finishSeen = now;
            }
            if (allDone) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        std::uint64_t errors = 0;
        bool matched = true;
        for (const Bot& b : bots) {
            const ge::net::ClientStats& s = b.client->stats();
            errors += s.predictionErrors;
            matched = matched && b.report == "match";
            std::cout << "{\"client\":{\"player\":" << b.client->playerId() << ",\"report\":\""
                      << b.report << "\",\"sequence\":" << b.client->world().sequence
                      << ",\"snapshots\":" << s.snapshots
                      << ",\"snapshot_bytes\":" << s.snapshotBytes
                      << ",\"decode_failures\":" << s.decodeFailures
                      << ",\"commands\":" << s.commandsSent << ",\"corrections\":" << s.corrections
                      << ",\"explained_corrections\":" << s.explainedCorrections
                      << ",\"prediction_errors\":" << s.predictionErrors
                      << ",\"interp_delay_ms\":" << b.client->interpolationDelay() * 1000.0
                      << ",\"rtt_ms\":" << b.client->rtt() * 1000.0 << "}}\n";
        }
        std::cout << "{\"clients\":" << count
                  << ",\"finished\":true,\"all_reports_match\":" << (matched ? "true" : "false")
                  << ",\"prediction_errors\":" << errors << "}" << '\n'
                  << std::flush;
        return matched && errors == 0 ? 0 : 3;
    } catch (const std::exception& e) {
        std::cerr << "geclients: " << e.what() << '\n';
        return 1;
    }
}
