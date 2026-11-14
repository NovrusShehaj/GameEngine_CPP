// games/capstone_fps/client/fps_hud.h
// The Capstone A HUD, scoreboard, buy menu, net graph and replay controls.
//
// Drawn with Dear ImGui draw lists through the engine's ImGuiLayer, not the
// M5-07 RmlUi layer: GameUI never initializes RmlUi (no Rml::Initialise, no
// system interface, no font asset, no data model), so it cannot draw yet.
// ADR 0018 records the deviation from D-07 and the M5 follow-up.
#pragma once

#include "gameplay/competitive_match.h"
#include "render/imgui_layer.h"

#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace ge
{
class Window;
}

namespace capstone
{

struct ScoreRow {
    std::uint32_t id = 0;
    std::uint8_t team = 0;
    int kills = 0;
    int deaths = 0;
    bool alive = false;
    bool bot = false;
    bool self = false;
};

struct FeedLine {
    std::string text;
    double time = 0.0;
    std::uint8_t team = 0;
};

struct HudState {
    std::string status; // connection state, shown when not in game
    bool inGame = false;
    bool spectator = false;
    bool demo = false;
    bool alive = false;
    int health = 0;
    int armor = 0;
    int money = 0;
    std::string weapon;
    int ammo = 0;
    int reserve = 0;
    bool reloading = false;
    ge::gameplay::MatchPhase phase = ge::gameplay::MatchPhase::Warmup;
    int round = 0;
    int attackers = 0;
    int defenders = 0;
    double secondsLeft = 0.0;
    bool planted = false;
    double bombSecondsLeft = 0.0;
    float objectiveProgress = 0.0f; // 0..1 while someone plants or defuses
    std::uint8_t team = 0;
    std::vector<ScoreRow> rows;
    std::deque<FeedLine> feed;
    std::string centre; // round result
    double centreTime = -10.0;
    double hitTime = -10.0;
    double hurtTime = -10.0;
    bool scoreboard = false;
    bool buyMenu = false;
    bool netGraph = false;
    bool menu = false;
    std::string follow; // spectator / demo target
    // Net graph.
    double fps = 0.0;
    double frameMs = 0.0;
    double rttMs = 0.0;
    double interpMs = 0.0;
    std::uint64_t predictionErrors = 0;
    std::uint64_t corrections = 0;
    std::uint64_t snapshots = 0;
    std::uint32_t drawCalls = 0;
    // Replay.
    std::uint32_t demoTick = 0;
    std::uint32_t demoLastTick = 0;
    double demoSpeed = 1.0;
    bool demoPaused = false;
    unsigned tickRate = 64;
};

class FpsHud
{
public:
    FpsHud(ge::rhi::IDevice& device, ge::render::ShaderSystem& shaders, ge::Window* window);
    // Builds the frame's HUD. `purchases` receives the buy-menu clicks.
    void draw(const HudState& state, std::uint32_t width, std::uint32_t height, float dt,
              double now, std::vector<std::string>& purchases);
    void render(ge::rhi::ICommandList& cmd, std::uint32_t fbWidth, std::uint32_t fbHeight);

private:
    ge::render::ImGuiLayer m_imgui;
};

} // namespace capstone
