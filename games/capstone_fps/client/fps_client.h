// games/capstone_fps/client/fps_client.h
// gefps: the Capstone A graphical client (M6-04, M6-07, M6-08).
//
// Three sources feed one renderer:
//   Play      a NetworkClient: predicted local pawn, interpolated remote pawns
//   Spectate  a NetworkClient in spectator mode: follow or free camera
//   Demo      a DemoPlayer: deterministic replay with pause, speed and seek
// The map is the cooked level from the content pak, bound through the M4
// AssetSystem and drawn by the M3 SceneRenderer; players are the animated
// hitbox rig drawn as solid capsules, so what is drawn is what is hit.
#pragma once

#include "common/content.h"
#include "core/application.h"
#include "core/input_mapping.h"
#include "diagnostics/performance.h"
#include "net/client_bot.h"
#include "net/demo.h"
#include "net/session.h"

#include "fps_hud.h"
#include "fps_view.h"

#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace capstone
{

enum class ClientMode { Play, Spectate, Demo };

struct ClientOptions {
    ClientMode mode = ClientMode::Play;
    std::string host = "127.0.0.1";
    std::uint16_t port = 7777;
    ge::net::ClientCredentials credentials;
    std::filesystem::path content;
    std::filesystem::path demo;
    std::uint32_t width = 1920;
    std::uint32_t height = 1080;
    std::uint32_t renderWidth = 0; // 0: the window's size
    std::uint32_t renderHeight = 0;
    bool vsync = true;
    bool autoplay = false;       // the local player is driven by the bot brain
    double benchmarkSeconds = 0; // > 0: measure frame times for this long, then quit
    double benchmarkWarmup = 5;  // seconds ignored before measuring
    std::filesystem::path benchmarkJson;
    std::filesystem::path screenshot; // captured at screenshotAt seconds
    double screenshotAt = 10;
    long long frames = 0; // > 0: quit after this many frames
    double timeout = 0;   // > 0: quit after this many seconds
    // > 0: once in game, act as if the window were minimized for this many
    // seconds, then exit 3 unless the session survived: still connected and
    // still receiving snapshots at the end (a test).
    double suspendFor = 0;
    std::filesystem::path telemetryFile; // explicit file for this run's timings
    // M8-02/M8-04: persisted settings (gefps.cfg, gefps-bindings.cfg in
    // settingsDirectory; empty: nothing read or saved). Flags override them.
    ge::ui::ClientSettings settings;
    std::filesystem::path settingsDirectory;
    bool openSettings = false; // start with the pause menu open (screenshots)
};

class FpsApp final : public ge::Application
{
public:
    explicit FpsApp(ClientOptions options);
    ~FpsApp() override;
    FpsApp(const FpsApp&) = delete;
    FpsApp& operator=(const FpsApp&) = delete;
    FpsApp(FpsApp&&) = delete;
    FpsApp& operator=(FpsApp&&) = delete;

    int exitCode() const noexcept
    {
        return m_exitCode;
    }

protected:
    void update(double stepDelta) override;
    void render(double alpha) override;
    void suspendedFrame() override;
    bool isSuspended() const override;
    void onEvent(ge::Event& event) override;

private:
    GE_FORMAT_TRANSLATION(2) const char* tr(const char* english) const noexcept
    {
        return ge::ui::capstoneText(m_options.settings.language, english);
    }
    double now() const;
    void loadMap(const std::string& path);
    void tickNetwork(double t, double frameSeconds);
    void tickDemo(double t, double frameSeconds);
    ge::net::InputCommand sampleCommand();
    void sampleLook();
    void handleEvent(const std::string& text);
    void gatherNetworkPawns(double t, std::vector<PawnView>& out);
    void gatherDemoPawns(std::vector<PawnView>& out);
    void chooseCamera(const std::vector<PawnView>& pawns, double t, double frameSeconds);
    void fillHud(const std::vector<PawnView>& pawns, double t);
    void finishBenchmark();
    std::filesystem::path telemetryPath() const;
    void applySettings();
    void saveSettings();
    void loadBindings();
    void saveBindings();
    void captureRebind();

    ClientOptions m_options;
    ge::diagnostics::PerformanceTelemetry m_telemetry;
    std::unique_ptr<Content> m_content;
    std::unique_ptr<ge::net::NetworkClient> m_client;
    std::unique_ptr<ge::net::DemoPlayer> m_demo;
    std::unique_ptr<ge::net::ClientBot> m_bot;
    std::unique_ptr<FpsView> m_view;
    std::unique_ptr<FpsHud> m_hud;
    ge::InputMapping m_input;
    ge::InputMapping m_defaultInput; // "Reset controls" and new-control defaults
    SettingsMenu m_settingsMenu;
    std::string m_rebindName; // the binding waiting for a key
    ge::InputMapping::BindingSlot m_rebindSlot = ge::InputMapping::BindingSlot::Action;
    bool m_crouchLatched = false; // toggle crouch / walk state
    bool m_walkLatched = false;
    std::string m_mapPath;
    std::chrono::steady_clock::time_point m_start;
    double m_lastFrame = 0.0;

    // Look (radians) sampled every frame, stamped into each command.
    float m_yaw = 0.0f;
    float m_pitch = 0.0f;
    bool m_lookInitialized = false;
    // Interpolation of the predicted eye between commands.
    glm::vec3 m_eyePrev{0.0f};
    glm::vec3 m_eyeCurr{0.0f};
    double m_eyeTime = 0.0;
    std::uint32_t m_lastSequence = 0;
    bool m_joined = false;
    double m_suspendUntil = -1.0; // --suspend-for: suspended until this time
    std::uint32_t m_lastWorldSequence = 0;
    double m_lastSnapshotTime = -1.0; // when the latest snapshot arrived
    bool m_menu = false;              // cursor free: buy menu or pause
    bool m_buyMenu = false;
    bool m_scoreboard = false;
    bool m_netGraph = false;

    // Spectator / demo camera.
    std::uint32_t m_follow = 0;
    bool m_freeCamera = false;
    bool m_chaseCamera = true; // spectator / replay: third person by default (V toggles)
    glm::vec3 m_freePosition{0.0f, 8.0f, 20.0f};
    double m_demoAccumulator = 0.0;
    double m_demoSpeed = 1.0;
    bool m_demoPaused = false;

    CameraState m_camera;
    HudState m_hudState;

    // Benchmark: frame times and where the CPU time of a frame goes.
    std::vector<double> m_frameTimes;
    struct Sections {
        double network = 0.0, scene = 0.0, hud = 0.0, outside = 0.0;
        std::uint64_t frames = 0;
    } m_sections;
    std::chrono::steady_clock::time_point m_renderEnd{};
    std::uint64_t m_frameCount = 0;
    bool m_screenshotTaken = false;
    int m_exitCode = 0;
};

} // namespace capstone
