// Isolated server snapshot-path timing: one process, no network.
#include "assets/pak_archive.h"
#include "gameplay/competitive_match.h"
#include "gameplay/fps_map.h"
#include "net/fps_replication.h"
#include "net/replication.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <thread>
#include <vector>

using namespace ge;
using Clock = std::chrono::steady_clock;
static double ms(Clock::time_point a, Clock::time_point b)
{
    return std::chrono::duration<double, std::milli>(b - a).count();
}

int main(int argc, char** argv)
{
    assets::PakArchive pak;
    std::string err;
    if (argc < 2 || !pak.openFromFile(argv[1], &err)) {
        std::printf("pak: %s\n", err.c_str());
        return 1;
    }
    auto map = std::make_shared<gameplay::MapData>();
    if (!gameplay::loadMapFromPak(pak, "maps/switchyard.level", *map, &err)) {
        std::printf("map: %s\n", err.c_str());
        return 1;
    }
    gameplay::prepareMap(*map);
    const unsigned rate = 64;
    gameplay::CompetitiveMatch match(map, gameplay::MatchConfig::standard(rate));
    match.fillBots();
    match.start();
    struct Conn {
        net::PriorityAccumulator pri;
        net::SnapshotHistory hist;
    };
    std::map<std::uint32_t, Conn> conns;
    for (const auto& [id, p] : match.state().players) {
        conns[id];
    }
    std::vector<double> sim, filt, enc, hash, cap;
    std::map<unsigned, std::vector<double>> byMod;
    std::uint32_t seq = 0;
    const bool paced = argc > 2 && std::atoi(argv[2]) != 0;
    const unsigned total = rate * (argc > 3 ? std::atoi(argv[3]) : 240);
    auto next = Clock::now();
    std::vector<double> whole;
    for (unsigned t = 0; t < total; ++t) {
        if (paced) {
            next += std::chrono::microseconds(1000000 / rate);
            std::this_thread::sleep_until(next);
        }
        const auto a = Clock::now();
        match.applyTick(match.collectBotInputs());
        const auto b = Clock::now();
        sim.push_back(ms(a, b));
        if (t % 2 != 1) {
            whole.push_back(ms(a, Clock::now()));
            continue;
        }
        ++seq;
        const auto c0 = Clock::now();
        net::WorldSnapshot world = net::captureMatch(match);
        world.sequence = seq;
        const auto c1 = Clock::now();
        cap.push_back(ms(c0, c1));
        double f = 0, e = 0, h = 0;
        for (auto& [id, c] : conns) {
            const auto x0 = Clock::now();
            net::WorldSnapshot view = net::viewerSnapshot(match, world, id, false);
            view.sequence = seq;
            const auto x1 = Clock::now();
            net::SnapshotEncodeOptions o;
            o.payloadBudget = 160;
            const std::uint32_t viewer = id;
            o.priority = [&, viewer](const net::NetEntity& en) {
                return net::fpsPriority(match, viewer, en);
            };
            o.critical = [viewer](const net::NetEntity& en) {
                return en.id == net::kMatchEntityId || en.id == viewer;
            };
            auto r = net::encodeSnapshot(net::fpsReplicationSchema(), view, c.hist.acknowledged(),
                                         c.pri, o);
            const auto x2 = Clock::now();
            const auto hv = net::worldHash(r.sent);
            (void)hv;
            const auto x3 = Clock::now();
            c.hist.remember(std::move(r.sent));
            if (seq > 3) {
                c.hist.acknowledge(seq - 3);
            }
            f += ms(x0, x1);
            e += ms(x1, x2);
            h += ms(x2, x3);
        }
        filt.push_back(f);
        enc.push_back(e);
        hash.push_back(h);
        byMod[match.tick() % 16].push_back(f + e + h + ms(c0, c1));
        whole.push_back(ms(a, Clock::now()));
    }
    auto report = [](const char* name, std::vector<double> v) {
        std::sort(v.begin(), v.end());
        std::printf("%-8s n=%zu p50=%.3f p99=%.3f p999=%.3f max=%.3f ms\n", name, v.size(),
                    v[v.size() / 2], v[v.size() * 99 / 100], v[v.size() * 999 / 1000], v.back());
    };
    report("sim", sim);
    report("capture", cap);
    report("filter", filt);
    report("encode", enc);
    report("hash", hash);
    report("tick", whole);
    std::size_t over = 0;
    for (double w : whole)
        over += w > 2.0 ? 1 : 0;
    std::printf("ticks over 2 ms: %zu of %zu\n", over, whole.size());
    for (auto& [m, v] : byMod) {
        if (paced)
            break;
        std::sort(v.begin(), v.end());
        std::printf("tick%%16=%2u n=%zu p50=%.3f p99=%.3f\n", m, v.size(), v[v.size() / 2],
                    v[v.size() * 99 / 100]);
    }
    return 0;
}
