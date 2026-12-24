// games/capstone_fps/client/main.cpp
// gefps: the Capstone A graphical client.
#include "fps_client.h"

#include "common/crash_reporting.h"

#include "core/environment.h"
#include "core/log.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>

namespace
{

void usage()
{
    std::printf(
        "gefps - Capstone A client\n\n"
        "  --connect HOST:PORT     play on a server (default 127.0.0.1:7777)\n"
        "  --spectate              join as a spectator (the server must allow it)\n"
        "  --demo FILE             replay a recording (Space, arrows, click, F)\n"
        "  --account ID --key HEX  credentials (or --accounts FILE with --account ID)\n"
        "  --server-key HEX        pin the server's identity (printed by geserver)\n"
        "  --content PAK           cooked content (default: capstone.gepak next to gefps)\n"
        "  --size WxH              window size (default 1920x1080)\n"
        "  --render-size WxH       3D render resolution, scaled to the window\n"
        "  --quality competitive|low|medium|high|deck\n"
        "  --telemetry FILE        write local aggregate frame timings to FILE (no upload)\n"
        "  --settings DIR          settings directory (default: per-user config dir)\n"
        "  --no-settings           neither read nor save settings\n"
        "  --open-settings         start with the settings (pause) menu open\n"
        "  --language en|es        HUD language\n"
        "  --ui-scale 1..1.5       larger HUD text\n"
        "  --reduce-flashes       hide muzzle flashes and damage flashes\n"
        "  --high-contrast        opaque HUD backdrop\n"
        "  --no-vsync              uncapped frame rate\n"
        "  --sensitivity S         radians per mouse count (default 0.0022)\n"
        "  --autoplay              let the bot brain play the local player\n"
        "  --benchmark SECONDS     measure frame times (after --warmup), then quit\n"
        "  --warmup SECONDS        ignored lead-in before measuring (default 5)\n"
        "  --json FILE             write the benchmark result\n"
        "  --screenshot FILE [--screenshot-at S]\n"
        "  --frames N | --timeout S\n"
        "  --suspend-for S         once in game, act minimized for S seconds; exit 3 if\n"
        "                          the connection does not survive (a test)\n%s\n"
        "Play: WASD move, mouse look, LMB fire, R reload, 1/2 weapons, E plant/defuse,\n"
        "      Space jump, Ctrl crouch, Shift walk, B buy, Tab scores, F3 net graph, Esc pause\n",
        capstone::kCrashUsage);
}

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
    ge::Logger::init(ge::LogLevel::Info);
    try {
        capstone::installCrashReporting(argc, argv, "gefps");
        capstone::ClientOptions o;
        o.content = capstone::defaultContentPath(argv[0]);
        std::filesystem::path accounts;
        std::string keyHex;
        // M8-04: saved settings first; flags override them for this run.
        // Automated runs (benchmarks, screenshots, timed runs, autoplay) read
        // no per-user settings unless --settings names a directory.
        bool automated = false;
        bool explicitSettings = false;
        bool noSettings = false;
        for (int i = 1; i < argc; ++i) {
            const std::string_view arg = argv[i];
            if (arg == "--settings" && i + 1 < argc) {
                o.settingsDirectory = argv[++i];
                explicitSettings = true;
            } else if (arg == "--no-settings") {
                noSettings = true;
            } else if (arg == "--benchmark" || arg == "--screenshot" || arg == "--frames" ||
                       arg == "--timeout" || arg == "--autoplay") {
                automated = true;
            }
        }
        if (noSettings || (automated && !explicitSettings)) {
            o.settingsDirectory.clear();
        } else if (!explicitSettings) {
            o.settingsDirectory = ge::ui::defaultConfigDirectory();
        }
        if (!o.settingsDirectory.empty()) {
            std::string error;
            if (!ge::ui::loadClientSettings(o.settingsDirectory / "gefps.cfg", o.settings,
                                            &error) &&
                error != "missing") {
                std::fprintf(stderr, "gefps: ignoring settings (%s): %s\n",
                             (o.settingsDirectory / "gefps.cfg").string().c_str(), error.c_str());
            }
        }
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
            } else if (arg == "--settings") {
                (void)value(); // handled above
            } else if (arg == "--no-settings") {
                // handled above
            } else if (arg == "--open-settings") {
                o.openSettings = true;
            } else if (arg == "--connect") {
                const std::string v = value();
                const auto colon = v.rfind(':');
                o.host = v.substr(0, colon);
                if (colon != std::string::npos) {
                    o.port = static_cast<std::uint16_t>(std::stoul(v.substr(colon + 1)));
                }
            } else if (arg == "--spectate") {
                o.mode = capstone::ClientMode::Spectate;
            } else if (arg == "--demo") {
                o.mode = capstone::ClientMode::Demo;
                o.demo = value();
            } else if (arg == "--account") {
                o.credentials.account = static_cast<std::uint32_t>(std::stoul(value()));
            } else if (arg == "--key") {
                keyHex = value();
            } else if (arg == "--accounts") {
                accounts = value();
            } else if (arg == "--server-key") {
                o.credentials.serverKey = ge::net::secretFromHex(value());
            } else if (arg == "--content") {
                o.content = value();
            } else if (arg == "--size") {
                const std::string v = value();
                const auto x = v.find('x');
                o.width = static_cast<std::uint32_t>(std::stoul(v.substr(0, x)));
                o.height = static_cast<std::uint32_t>(std::stoul(v.substr(x + 1)));
            } else if (arg == "--render-size") {
                const std::string v = value();
                const auto x = v.find('x');
                o.renderWidth = static_cast<std::uint32_t>(std::stoul(v.substr(0, x)));
                o.renderHeight = static_cast<std::uint32_t>(std::stoul(v.substr(x + 1)));
            } else if (arg == "--quality") {
                const std::string q = value();
                o.settings.quality = ge::ui::parseQuality(q);
            } else if (arg == "--language") {
                o.settings.language = value();
                if (!ge::ui::supportedLanguage(o.settings.language)) {
                    throw std::invalid_argument("unsupported language (en, es)");
                }
            } else if (arg == "--ui-scale") {
                o.settings.accessibility.uiScale = std::stof(value());
                if (!ge::ui::validateAccessibility(o.settings.accessibility)) {
                    throw std::invalid_argument("UI scale must be 1..1.5");
                }
            } else if (arg == "--reduce-flashes") {
                o.settings.accessibility.reduceFlashes = true;
            } else if (arg == "--high-contrast") {
                o.settings.accessibility.highContrast = true;
            } else if (arg == "--telemetry") {
                o.telemetryFile = value();
            } else if (arg == "--no-vsync") {
                o.vsync = false;
            } else if (arg == "--sensitivity") {
                o.settings.sensitivity = std::stof(value());
                if (!(o.settings.sensitivity >= 0.0001f && o.settings.sensitivity <= 0.05f)) {
                    throw std::invalid_argument("sensitivity must be 0.0001..0.05");
                }
            } else if (arg == "--autoplay") {
                o.autoplay = true;
            } else if (arg == "--benchmark") {
                o.benchmarkSeconds = std::stod(value());
            } else if (arg == "--warmup") {
                o.benchmarkWarmup = std::stod(value());
            } else if (arg == "--json") {
                o.benchmarkJson = value();
            } else if (arg == "--screenshot") {
                o.screenshot = value();
            } else if (arg == "--screenshot-at") {
                o.screenshotAt = std::stod(value());
            } else if (arg == "--frames") {
                o.frames = std::stoll(value());
            } else if (arg == "--timeout") {
                o.timeout = std::stod(value());
            } else if (arg == "--suspend-for") {
                o.suspendFor = std::stod(value());
            } else {
                throw std::invalid_argument("unknown option " + arg + " (see --help)");
            }
        }
        if (o.mode != capstone::ClientMode::Demo) {
            if (!accounts.empty()) {
                const ge::net::AccountDirectory dir =
                    ge::net::AccountDirectory::parse(readFile(accounts));
                const ge::net::Secret* key = dir.find(o.credentials.account);
                if (key == nullptr) {
                    throw std::invalid_argument("account not in the accounts file");
                }
                o.credentials.key = *key;
            } else if (!keyHex.empty()) {
                o.credentials.key = ge::net::secretFromHex(keyHex);
            } else if (const auto env = ge::environmentVariable("GE_ACCOUNT_KEY")) {
                o.credentials.key = ge::net::secretFromHex(*env);
            }
            if (o.credentials.account == 0 || ge::net::isZero(o.credentials.key)) {
                throw std::invalid_argument("--account and a key are required to connect");
            }
        }
        const auto profile = ge::ui::qualityProfile(o.settings.quality);
        if (o.renderWidth == 0 && profile.width != 0) {
            o.renderWidth = profile.width;
            o.renderHeight = profile.height;
        }
        capstone::FpsApp app(o);
        app.run();
        return app.exitCode();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "gefps: %s\n", e.what());
        return 1;
    }
}
