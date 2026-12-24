// games/capstone_fps/client/fps_hud.cpp
#include "fps_hud.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace capstone
{
namespace
{

// ORs ImGui window flags without signed bitwise arithmetic on the enum.
template <class... Flags>
ImGuiWindowFlags windowFlags(Flags... flags)
{
    return static_cast<ImGuiWindowFlags>((0u | ... | static_cast<unsigned>(flags)));
}

ImU32 teamColor(std::uint8_t team, int alpha = 255)
{
    return team == ge::gameplay::kAttackers ? IM_COL32(235, 140, 50, alpha)
                                            : IM_COL32(80, 150, 245, alpha);
}

void text(ImDrawList* dl, float size, ImVec2 p, ImU32 col, const char* s, bool shadow = true)
{
    ImFont* font = ImGui::GetFont();
    if (shadow) {
        dl->AddText(font, size, ImVec2(p.x + 2, p.y + 2), IM_COL32(0, 0, 0, 160), s);
    }
    dl->AddText(font, size, p, col, s);
}

ImVec2 measure(float size, const char* s)
{
    return ImGui::GetFont()->CalcTextSizeA(size, 1.0e9f, 0.0f, s);
}

std::string clock(double seconds)
{
    const int s = std::max(0, static_cast<int>(std::ceil(seconds)));
    char buf[16];
    std::snprintf(buf, sizeof buf, "%d:%02d", s / 60, s % 60);
    return buf;
}

} // namespace

FpsHud::FpsHud(ge::rhi::IDevice& device, ge::render::ShaderSystem& shaders, ge::Window* window)
    : m_imgui(device, shaders, window, ge::render::ImGuiLayerOptions{})
{
}

void FpsHud::draw(const HudState& s, std::uint32_t width, std::uint32_t height, float dt,
                  double now, std::vector<std::string>& purchases)
{
    m_imgui.beginFrame(width, height, dt);
    const float w = static_cast<float>(width);
    const float h = static_cast<float>(height);
    const float u = std::max(h / 1080.0f, 0.5f); // 1 unit at 1080p
    ImDrawList* dl = ImGui::GetForegroundDrawList();

    if (!s.inGame) {
        const char* msg = s.status.empty() ? "Connecting..." : s.status.c_str();
        const ImVec2 sz = measure(30 * u, msg);
        text(dl, 30 * u, ImVec2((w - sz.x) * 0.5f, h * 0.45f), IM_COL32(230, 230, 230, 255), msg);
        return; // render() closes the frame either way
    }

    // --- Top bar: score and clock --------------------------------------
    {
        char buf[128];
        const std::string t = clock(s.planted ? s.bombSecondsLeft : s.secondsLeft);
        std::snprintf(buf, sizeof buf, "%s", t.c_str());
        const ImVec2 sz = measure(34 * u, buf);
        const float cx = w * 0.5f;
        dl->AddRectFilled(ImVec2(cx - 150 * u, 8 * u), ImVec2(cx + 150 * u, 58 * u),
                          IM_COL32(10, 12, 16, 170), 6 * u);
        text(dl, 34 * u, ImVec2(cx - sz.x * 0.5f, 14 * u),
             s.planted ? IM_COL32(255, 80, 60, 255) : IM_COL32(240, 240, 240, 255), buf);
        std::snprintf(buf, sizeof buf, "%d", s.attackers);
        text(dl, 34 * u, ImVec2(cx - 130 * u, 14 * u), teamColor(ge::gameplay::kAttackers), buf);
        std::snprintf(buf, sizeof buf, "%d", s.defenders);
        const ImVec2 d = measure(34 * u, buf);
        text(dl, 34 * u, ImVec2(cx + 130 * u - d.x, 14 * u), teamColor(ge::gameplay::kDefenders),
             buf);
        const char* phase = s.phase == ge::gameplay::MatchPhase::Buy        ? "BUY TIME"
                            : s.phase == ge::gameplay::MatchPhase::Warmup   ? "WARMUP"
                            : s.phase == ge::gameplay::MatchPhase::Planted  ? "BOMB PLANTED"
                            : s.phase == ge::gameplay::MatchPhase::RoundEnd ? "ROUND OVER"
                            : s.phase == ge::gameplay::MatchPhase::Finished ? "MATCH OVER"
                                                                            : "";
        if (*phase != 0) {
            const ImVec2 p = measure(20 * u, phase);
            text(dl, 20 * u, ImVec2(cx - p.x * 0.5f, 62 * u), IM_COL32(255, 220, 120, 255), phase);
        }
        std::snprintf(buf, sizeof buf, "Round %d", s.round);
        text(dl, 18 * u, ImVec2(cx - 40 * u, 88 * u), IM_COL32(200, 200, 200, 220), buf);
    }

    // --- Crosshair and hit marker ---------------------------------------
    if (s.alive && !s.spectator && !s.demo && !s.menu) {
        const float cx = w * 0.5f;
        const float cy = h * 0.5f;
        const ImU32 col = IM_COL32(120, 255, 120, 230);
        const float g = 5 * u;
        const float l = 9 * u;
        dl->AddLine(ImVec2(cx - g - l, cy), ImVec2(cx - g, cy), col, 2 * u);
        dl->AddLine(ImVec2(cx + g, cy), ImVec2(cx + g + l, cy), col, 2 * u);
        dl->AddLine(ImVec2(cx, cy - g - l), ImVec2(cx, cy - g), col, 2 * u);
        dl->AddLine(ImVec2(cx, cy + g), ImVec2(cx, cy + g + l), col, 2 * u);
        if (now - s.hitTime < 0.25) {
            const ImU32 hit = IM_COL32(255, 255, 255, 230);
            const float a = 7 * u;
            const float b = 14 * u;
            dl->AddLine(ImVec2(cx - b, cy - b), ImVec2(cx - a, cy - a), hit, 2 * u);
            dl->AddLine(ImVec2(cx + a, cy - a), ImVec2(cx + b, cy - b), hit, 2 * u);
            dl->AddLine(ImVec2(cx - b, cy + b), ImVec2(cx - a, cy + a), hit, 2 * u);
            dl->AddLine(ImVec2(cx + a, cy + a), ImVec2(cx + b, cy + b), hit, 2 * u);
        }
    }
    if (now - s.hurtTime < 0.35) {
        const int a = static_cast<int>(110 * (1.0 - (now - s.hurtTime) / 0.35));
        dl->AddRect(ImVec2(0, 0), ImVec2(w, h), IM_COL32(220, 20, 20, a), 0, 0, 40 * u);
    }

    // --- Vitals, money, ammo ----------------------------------------------
    if (!s.demo && !s.spectator) {
        char buf[96];
        dl->AddRectFilled(ImVec2(20 * u, h - 90 * u), ImVec2(360 * u, h - 20 * u),
                          IM_COL32(10, 12, 16, 160), 6 * u);
        std::snprintf(buf, sizeof buf, "+ %d", s.health);
        text(dl, 40 * u, ImVec2(36 * u, h - 82 * u),
             s.health > 30 ? IM_COL32(240, 240, 240, 255) : IM_COL32(255, 70, 60, 255), buf);
        std::snprintf(buf, sizeof buf, "# %d", s.armor);
        text(dl, 40 * u, ImVec2(190 * u, h - 82 * u), IM_COL32(170, 200, 240, 255), buf);
        std::snprintf(buf, sizeof buf, "$ %d", s.money);
        text(dl, 30 * u, ImVec2(24 * u, h - 140 * u), IM_COL32(120, 230, 120, 255), buf);

        dl->AddRectFilled(ImVec2(w - 380 * u, h - 90 * u), ImVec2(w - 20 * u, h - 20 * u),
                          IM_COL32(10, 12, 16, 160), 6 * u);
        std::snprintf(buf, sizeof buf, "%d / %d", s.ammo, s.reserve);
        text(dl, 40 * u, ImVec2(w - 250 * u, h - 82 * u),
             s.ammo > 0 ? IM_COL32(240, 240, 240, 255) : IM_COL32(255, 70, 60, 255), buf);
        text(dl, 22 * u, ImVec2(w - 370 * u, h - 72 * u), IM_COL32(200, 200, 200, 255),
             s.reloading ? "reloading" : s.weapon.c_str());
        if (!s.alive) {
            const char* dead = "You are dead - spectating teammates (click to switch)";
            const ImVec2 p = measure(24 * u, dead);
            text(dl, 24 * u, ImVec2((w - p.x) * 0.5f, h - 140 * u), IM_COL32(230, 230, 230, 255),
                 dead);
        }
    }
    if (s.objectiveProgress > 0.0f) {
        const float bw = 300 * u;
        const float x = (w - bw) * 0.5f;
        const float y = h * 0.62f;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + bw, y + 14 * u), IM_COL32(20, 20, 20, 190),
                          4 * u);
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + bw * s.objectiveProgress, y + 14 * u),
                          IM_COL32(255, 200, 60, 230), 4 * u);
    }
    if (!s.follow.empty()) {
        const ImVec2 p = measure(26 * u, s.follow.c_str());
        text(dl, 26 * u, ImVec2((w - p.x) * 0.5f, h - (s.demo || s.spectator ? 110 : 60) * u),
             IM_COL32(240, 240, 240, 255), s.follow.c_str());
    }

    // --- Kill feed and centre message ---------------------------------------
    float fy = 20 * u;
    for (const FeedLine& line : s.feed) {
        if (now - line.time > 6.0) {
            continue;
        }
        const ImVec2 p = measure(20 * u, line.text.c_str());
        dl->AddRectFilled(ImVec2(w - p.x - 34 * u, fy - 3 * u),
                          ImVec2(w - 14 * u, fy + p.y + 3 * u), IM_COL32(10, 12, 16, 150), 4 * u);
        text(dl, 20 * u, ImVec2(w - p.x - 24 * u, fy), teamColor(line.team), line.text.c_str(),
             false);
        fy += p.y + 10 * u;
    }
    if (now - s.centreTime < 3.0 && !s.centre.empty()) {
        const ImVec2 p = measure(44 * u, s.centre.c_str());
        text(dl, 44 * u, ImVec2((w - p.x) * 0.5f, h * 0.28f), IM_COL32(255, 230, 140, 255),
             s.centre.c_str());
    }

    // --- Scoreboard -------------------------------------------------------
    if (s.scoreboard || s.phase == ge::gameplay::MatchPhase::Finished) {
        const float bw = 640 * u;
        const float x = (w - bw) * 0.5f;
        float y = h * 0.18f;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + bw, y + 60 * u + 2 * 6 * 34 * u),
                          IM_COL32(8, 10, 14, 215), 8 * u);
        text(dl, 26 * u, ImVec2(x + 20 * u, y + 14 * u), IM_COL32(240, 240, 240, 255), "Player");
        text(dl, 26 * u, ImVec2(x + bw - 200 * u, y + 14 * u), IM_COL32(240, 240, 240, 255), "K");
        text(dl, 26 * u, ImVec2(x + bw - 110 * u, y + 14 * u), IM_COL32(240, 240, 240, 255), "D");
        y += 56 * u;
        for (std::uint8_t team : {ge::gameplay::kAttackers, ge::gameplay::kDefenders}) {
            text(dl, 22 * u, ImVec2(x + 20 * u, y), teamColor(team),
                 team == ge::gameplay::kAttackers ? "Attackers" : "Defenders");
            y += 32 * u;
            for (const ScoreRow& r : s.rows) {
                if (r.team != team) {
                    continue;
                }
                char name[48];
                std::snprintf(name, sizeof name, "%s %u%s%s", r.bot ? "Bot" : "Player", r.id,
                              r.self ? "  (you)" : "", r.alive ? "" : "  [dead]");
                const ImU32 c =
                    r.alive ? IM_COL32(235, 235, 235, 255) : IM_COL32(140, 140, 140, 255);
                text(dl, 22 * u, ImVec2(x + 40 * u, y), c, name, false);
                char k[16];
                std::snprintf(k, sizeof k, "%d", r.kills);
                text(dl, 22 * u, ImVec2(x + bw - 200 * u, y), c, k, false);
                std::snprintf(k, sizeof k, "%d", r.deaths);
                text(dl, 22 * u, ImVec2(x + bw - 110 * u, y), c, k, false);
                y += 30 * u;
            }
            y += 10 * u;
        }
    }

    // --- Buy menu (cursor released) -----------------------------------------
    if (s.buyMenu) {
        ImGui::SetNextWindowPos(ImVec2(w * 0.5f, h * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(360 * u, 0));
        ImGui::Begin("Buy", nullptr,
                     windowFlags(ImGuiWindowFlags_NoCollapse, ImGuiWindowFlags_NoResize,
                                 ImGuiWindowFlags_NoMove));
        ImGui::PushFont(nullptr, 22.0f * u);
        ImGui::Text("Money: $%d", s.money);
        ImGui::Separator();
        const struct {
            const char* item;
            const char* label;
            int price;
        } items[] = {{"rifle", "Rifle", 2700},
                     {"smg", "SMG", 1250},
                     {"shotgun", "Shotgun", 1200},
                     {"pistol", "Pistol", 200},
                     {"armor", "Armor", 650}};
        for (const auto& item : items) {
            char label[48];
            std::snprintf(label, sizeof label, "%s  ($%d)", item.label, item.price);
            ImGui::BeginDisabled(s.money < item.price);
            if (ImGui::Button(label, ImVec2(-1.0f, 0.0f))) {
                purchases.emplace_back(item.item);
            }
            ImGui::EndDisabled();
        }
        ImGui::TextDisabled("B or Escape to close");
        ImGui::PopFont();
        ImGui::End();
    }

    // --- Replay controls ------------------------------------------------------
    if (s.demo) {
        const float bw = w * 0.6f;
        const float x = (w - bw) * 0.5f;
        const float y = h - 40 * u;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + bw, y + 10 * u), IM_COL32(30, 30, 30, 200),
                          4 * u);
        const float f = s.demoLastTick > 0 ? std::min(1.0f, static_cast<float>(s.demoTick) /
                                                                static_cast<float>(s.demoLastTick))
                                           : 0.0f;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + bw * f, y + 10 * u), IM_COL32(230, 200, 90, 230),
                          4 * u);
        char buf[160];
        std::snprintf(buf, sizeof buf,
                      "%s  %.2fx  %s   [Space] pause  [<- ->] seek 5 s  [Up/Down] speed  "
                      "[Click] next player  [V] first/third person  [F] free camera",
                      s.demoPaused ? "PAUSED" : "PLAYING", s.demoSpeed,
                      clock(static_cast<double>(s.demoTick) / s.tickRate).c_str());
        text(dl, 18 * u, ImVec2(x, y - 26 * u), IM_COL32(230, 230, 230, 255), buf);
    } else if (s.spectator) {
        text(dl, 18 * u, ImVec2(20 * u, h - 30 * u), IM_COL32(220, 220, 220, 230),
             "SPECTATING  [Click] next player  [V] first/third person  [F] free camera (WASD)");
    }

    // --- Net graph ------------------------------------------------------------
    if (s.netGraph) {
        char buf[256];
        std::snprintf(buf, sizeof buf,
                      "fps %.0f (%.2f ms)  rtt %.0f ms  interp %.0f ms  snapshots %llu  "
                      "corrections %llu  prediction errors %llu  draws %u",
                      s.fps, s.frameMs, s.rttMs, s.interpMs,
                      static_cast<unsigned long long>(s.snapshots),
                      static_cast<unsigned long long>(s.corrections),
                      static_cast<unsigned long long>(s.predictionErrors), s.drawCalls);
        text(dl, 17 * u, ImVec2(20 * u, 120 * u), IM_COL32(200, 255, 200, 255), buf);
    }
}

void FpsHud::render(ge::rhi::ICommandList& cmd, std::uint32_t fbWidth, std::uint32_t fbHeight)
{
    m_imgui.endFrameAndRender(cmd, nullptr, fbWidth, fbHeight);
}

} // namespace capstone
