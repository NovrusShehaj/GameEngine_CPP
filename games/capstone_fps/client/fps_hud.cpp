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

// The shared, colour-vision-tested palette (ui/shipping_settings.h).
ImU32 teamColor(std::uint8_t team, int alpha = 255)
{
    const ge::ui::Rgb8 c = ge::ui::teamColor(team);
    return IM_COL32(c.r, c.g, c.b, alpha);
}

// The rebindable controls, as the settings window lists them.
struct Control {
    const char* label; // English; translated with tr()
    const char* name;  // InputMapping action or axis
    ge::InputMapping::BindingSlot slot;
};
constexpr Control kControls[] = {
    {"Move forward", "MoveForward", ge::InputMapping::BindingSlot::AxisPositive},
    {"Move back", "MoveForward", ge::InputMapping::BindingSlot::AxisNegative},
    {"Move left", "MoveRight", ge::InputMapping::BindingSlot::AxisNegative},
    {"Move right", "MoveRight", ge::InputMapping::BindingSlot::AxisPositive},
    {"Fire", "Fire", ge::InputMapping::BindingSlot::Action},
    {"Jump", "Jump", ge::InputMapping::BindingSlot::Action},
    {"Crouch", "Crouch", ge::InputMapping::BindingSlot::Action},
    {"Walk", "Sprint", ge::InputMapping::BindingSlot::Action},
    {"Reload", "Reload", ge::InputMapping::BindingSlot::Action},
    {"Use / plant / defuse", "Interact", ge::InputMapping::BindingSlot::Action},
    {"Primary weapon", "Weapon1", ge::InputMapping::BindingSlot::Action},
    {"Secondary weapon", "Weapon2", ge::InputMapping::BindingSlot::Action},
    {"Buy menu", "Buy", ge::InputMapping::BindingSlot::Action},
    {"Scoreboard", "Scoreboard", ge::InputMapping::BindingSlot::Action},
    {"Net graph", "NetGraph", ge::InputMapping::BindingSlot::Action},
};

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

// The largest size, at most `size`, at which `s` fits in `width` (never below
// 55%): a long translation or a large interface scale must not run off the
// screen or over other HUD elements (M8-04).
float fitted(float size, const char* s, float width)
{
    const float natural = measure(size, s).x;
    return natural <= width || natural <= 0.0f ? size
                                               : std::max(size * width / natural, size * 0.55f);
}

// Centred text that always fits the window.
void centred(ImDrawList* dl, float size, float w, float y, ImU32 col, const char* s)
{
    const float sz = fitted(size, s, w - 40.0f);
    const ImVec2 p = measure(sz, s);
    text(dl, sz, ImVec2((w - p.x) * 0.5f, y), col, s);
}

std::string clock(double seconds)
{
    const int s = std::max(0, static_cast<int>(std::ceil(seconds)));
    char buf[16];
    std::snprintf(buf, sizeof buf, "%d:%02d", s / 60, s % 60);
    return buf;
}

} // namespace

namespace
{
ge::render::ImGuiLayerOptions hudOptions()
{
    // Menus (buy, settings) are usable with the keyboard alone (Tab/arrows,
    // Space/Enter) and with a gamepad (D-pad, A/B), not only a mouse.
    ge::render::ImGuiLayerOptions options;
    options.keyboardNav = true;
    options.gamepadNav = true;
    return options;
}
} // namespace

FpsHud::FpsHud(ge::rhi::IDevice& device, ge::render::ShaderSystem& shaders, ge::Window* window)
    : m_imgui(device, shaders, window, hudOptions())
{
}

void FpsHud::drawSettings(SettingsMenu& menu, float w, float h, float u)
{
    menu.changed = menu.resume = menu.quit = menu.resetControls = false;
    menu.rebindName.clear();
    if (menu.settings == nullptr) {
        return;
    }
    ge::ui::ClientSettings& s = *menu.settings;
    ImGui::SetNextWindowPos(ImVec2(w * 0.5f, h * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(760 * u, w - 20.0f), std::min(900 * u, h - 20.0f)));
    ImGui::Begin(tr("Settings"), nullptr,
                 windowFlags(ImGuiWindowFlags_NoCollapse, ImGuiWindowFlags_NoResize,
                             ImGuiWindowFlags_NoMove));
    ImGui::PushFont(nullptr, 20.0f * u);
    if (accessibility.highContrast) {
        ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 255));
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 255, 255, 255));
    }

    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.42f);
    // Languages are listed in their own language, never translated.
    int languageIndex = s.language == "es" ? 1 : 0;
    if (ImGui::Combo(tr("Language"), &languageIndex, "English\0Español\0")) {
        s.language = languageIndex == 1 ? "es" : "en";
        menu.changed = true;
    }
    menu.changed |=
        ImGui::SliderFloat(tr("Interface scale"), &s.accessibility.uiScale, 1.0f, 1.5f, "%.2f");
    menu.changed |= ImGui::Checkbox(tr("Reduce flashes"), &s.accessibility.reduceFlashes);
    menu.changed |= ImGui::Checkbox(tr("High-contrast HUD"), &s.accessibility.highContrast);
    menu.changed |= ImGui::SliderFloat(tr("Mouse sensitivity"), &s.sensitivity, 0.0005f, 0.01f,
                                       "%.4f", ImGuiSliderFlags_Logarithmic);
    menu.changed |= ImGui::Checkbox(tr("Invert mouse Y"), &s.invertY);
    menu.changed |= ImGui::Checkbox(tr("Toggle crouch (press instead of hold)"), &s.toggleCrouch);
    menu.changed |= ImGui::Checkbox(tr("Toggle walk (press instead of hold)"), &s.toggleWalk);
    int quality = static_cast<int>(s.quality);
    const char* presets[] = {tr("Competitive"), tr("Low"), tr("Medium"), tr("High"),
                             tr("Handheld (1280x800)")};
    if (ImGui::Combo(tr("Graphics quality (applies on restart)"), &quality, presets,
                     static_cast<int>(std::size(presets)))) {
        s.quality = static_cast<ge::ui::ShippingQuality>(quality);
        menu.changed = true;
    }
    ImGui::PopItemWidth();
    menu.changed |= ImGui::Checkbox(
        tr("Share performance statistics (stored on this computer only)"), &s.telemetryConsent);

    ImGui::SeparatorText(tr("Controls"));
    if (menu.input != nullptr &&
        ImGui::BeginTable("controls", 3,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        for (const Control& c : kControls) {
            ImGui::PushID(c.label);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(tr(c.label));
            ImGui::TableNextColumn();
            if (menu.rebinding == c.label) {
                ImGui::TextUnformatted("...");
            } else {
                std::string names;
                for (const auto& source : menu.input->keyboardMouseSources(c.name, c.slot)) {
                    names += (names.empty() ? "" : ", ") + ge::InputMapping::displayName(source);
                }
                ImGui::TextUnformatted(names.empty() ? tr("unbound") : names.c_str());
            }
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!menu.rebinding.empty());
            if (ImGui::Button(tr("Rebind"))) {
                menu.rebindName = c.name;
                menu.rebindSlot = c.slot;
                menu.rebinding = c.label;
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (!menu.rebinding.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.86f, 0.4f, 1.0f), "%s",
                           tr("Press a key or mouse button (Escape cancels)"));
    }
    if (ImGui::Button(tr("Reset controls"))) {
        menu.resetControls = true;
    }
    if (!menu.status.empty()) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.4f, 1.0f), tr("Settings could not be saved: %s"),
                           menu.status.c_str());
    }
    ImGui::Separator();
    if (ImGui::Button(tr("Resume"))) {
        menu.resume = true;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Quit"))) {
        menu.quit = true;
    }
    if (accessibility.highContrast) {
        ImGui::PopStyleColor(2);
    }
    ImGui::PopFont();
    ImGui::End();
}

void FpsHud::draw(const HudState& s, std::uint32_t width, std::uint32_t height, float dt,
                  double now, std::vector<std::string>& purchases, SettingsMenu* menu)
{
    m_imgui.beginFrame(width, height, dt);
    const float w = static_cast<float>(width);
    const float h = static_cast<float>(height);
    const float u = std::max(h / 1080.0f, 0.5f) * accessibility.uiScale; // 1 unit at 1080p
    // Rows laid out across the screen (the bottom panels) are also bounded by
    // the width, so a large scale on a narrow window cannot make them overlap.
    const float uw = std::min(u, w / 1000.0f);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    if (accessibility.highContrast) {
        dl->AddRectFilled(ImVec2(0, 0), ImVec2(w, 115 * u), IM_COL32(0, 0, 0, 245));
        dl->AddRectFilled(ImVec2(0, h - 150 * uw), ImVec2(w, h), IM_COL32(0, 0, 0, 245));
    }

    if (!s.inGame) {
        const char* msg = s.status.empty() ? tr("Connecting...") : s.status.c_str();
        centred(dl, 30 * u, w, h * 0.45f, IM_COL32(230, 230, 230, 255), msg);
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
        const char* phase = s.phase == ge::gameplay::MatchPhase::Buy        ? tr("BUY TIME")
                            : s.phase == ge::gameplay::MatchPhase::Warmup   ? tr("WARMUP")
                            : s.phase == ge::gameplay::MatchPhase::Planted  ? tr("BOMB PLANTED")
                            : s.phase == ge::gameplay::MatchPhase::RoundEnd ? tr("ROUND OVER")
                            : s.phase == ge::gameplay::MatchPhase::Finished ? tr("MATCH OVER")
                                                                            : "";
        if (*phase != 0) {
            const ImVec2 p = measure(20 * u, phase);
            text(dl, 20 * u, ImVec2(cx - p.x * 0.5f, 62 * u), IM_COL32(255, 220, 120, 255), phase);
        }
        std::snprintf(buf, sizeof buf, tr("Round %d"), s.round);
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
    if (!accessibility.reduceFlashes && now - s.hurtTime < 0.35) {
        const int a = static_cast<int>(110 * (1.0 - (now - s.hurtTime) / 0.35));
        dl->AddRect(ImVec2(0, 0), ImVec2(w, h), IM_COL32(220, 20, 20, a), 0, 0, 40 * u);
    }

    // --- Vitals, money, ammo ----------------------------------------------
    if (!s.demo && !s.spectator) {
        char buf[96];
        dl->AddRectFilled(ImVec2(20 * uw, h - 90 * uw), ImVec2(360 * uw, h - 20 * uw),
                          IM_COL32(10, 12, 16, 160), 6 * uw);
        std::snprintf(buf, sizeof buf, "+ %d", s.health);
        text(dl, 40 * uw, ImVec2(36 * uw, h - 82 * uw),
             s.health > 30 ? IM_COL32(240, 240, 240, 255) : IM_COL32(255, 70, 60, 255), buf);
        std::snprintf(buf, sizeof buf, "# %d", s.armor);
        text(dl, 40 * uw, ImVec2(190 * uw, h - 82 * uw), IM_COL32(170, 200, 240, 255), buf);
        std::snprintf(buf, sizeof buf, "$ %d", s.money);
        text(dl, 30 * uw, ImVec2(24 * uw, h - 140 * uw), IM_COL32(120, 230, 120, 255), buf);

        dl->AddRectFilled(ImVec2(w - 380 * uw, h - 90 * uw), ImVec2(w - 20 * uw, h - 20 * uw),
                          IM_COL32(10, 12, 16, 160), 6 * uw);
        std::snprintf(buf, sizeof buf, "%d / %d", s.ammo, s.reserve);
        text(dl, 40 * uw, ImVec2(w - 250 * uw, h - 82 * uw),
             s.ammo > 0 ? IM_COL32(240, 240, 240, 255) : IM_COL32(255, 70, 60, 255), buf);
        const char* weapon = s.reloading ? tr("reloading") : tr(s.weapon.c_str());
        text(dl, fitted(22 * uw, weapon, 120 * uw), ImVec2(w - 370 * uw, h - 72 * uw),
             IM_COL32(200, 200, 200, 255), weapon);
        if (!s.alive) {
            // Above the panels, in the screen's free lower centre.
            centred(dl, 24 * u, w, h * 0.70f, IM_COL32(230, 230, 230, 255),
                    tr("You are dead - spectating teammates (click to switch)"));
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
        const bool panels = !s.demo && !s.spectator; // a dead player's view
        centred(dl, 26 * u, w, panels ? h * 0.70f + 40 * u : h - 110 * u,
                IM_COL32(240, 240, 240, 255), s.follow.c_str());
    }

    // --- Kill feed and centre message ---------------------------------------
    // Beside the score panel (centre +-150 units) only if every visible line
    // fits there at 75% size or more; otherwise below the top bar, so the feed
    // never covers the score on a narrow window or at a large interface scale.
    const float besideScore = w - 34 * u - (w * 0.5f + 150 * u) - 12 * u;
    float widest = 0.0f;
    for (const FeedLine& line : s.feed) {
        if (now - line.time <= 6.0) {
            widest = std::max(widest, measure(20 * u, line.text.c_str()).x);
        }
    }
    const bool beside = widest * 0.75f <= besideScore;
    const float feedWidth = beside ? besideScore : w * 0.45f;
    float fy = beside ? 20 * u : 100 * u;
    for (const FeedLine& line : s.feed) {
        if (now - line.time > 6.0) {
            continue;
        }
        const float size = fitted(20 * u, line.text.c_str(), feedWidth);
        const ImVec2 p = measure(size, line.text.c_str());
        dl->AddRectFilled(ImVec2(w - p.x - 34 * u, fy - 3 * u),
                          ImVec2(w - 14 * u, fy + p.y + 3 * u), IM_COL32(10, 12, 16, 150), 4 * u);
        text(dl, size, ImVec2(w - p.x - 24 * u, fy), teamColor(line.team), line.text.c_str(),
             false);
        fy += p.y + 10 * u;
    }
    if (now - s.centreTime < 3.0 && !s.centre.empty()) {
        centred(dl, 44 * u, w, h * 0.28f, IM_COL32(255, 230, 140, 255), s.centre.c_str());
    }

    // --- Scoreboard -------------------------------------------------------
    if (s.scoreboard || s.phase == ge::gameplay::MatchPhase::Finished) {
        const float bw = 640 * u;
        const float x = (w - bw) * 0.5f;
        float y = h * 0.18f;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + bw, y + 60 * u + 2 * 6 * 34 * u),
                          IM_COL32(8, 10, 14, 215), 8 * u);
        text(dl, 26 * u, ImVec2(x + 20 * u, y + 14 * u), IM_COL32(240, 240, 240, 255),
             tr("Player"));
        text(dl, 26 * u, ImVec2(x + bw - 200 * u, y + 14 * u), IM_COL32(240, 240, 240, 255),
             tr("K"));
        text(dl, 26 * u, ImVec2(x + bw - 110 * u, y + 14 * u), IM_COL32(240, 240, 240, 255),
             tr("D"));
        y += 56 * u;
        for (std::uint8_t team : {ge::gameplay::kAttackers, ge::gameplay::kDefenders}) {
            text(dl, 22 * u, ImVec2(x + 20 * u, y), teamColor(team),
                 team == ge::gameplay::kAttackers ? tr("Attackers") : tr("Defenders"));
            y += 32 * u;
            for (const ScoreRow& r : s.rows) {
                if (r.team != team) {
                    continue;
                }
                char name[48];
                std::snprintf(name, sizeof name, "%s %u%s%s", r.bot ? tr("Bot") : tr("Player"),
                              r.id, r.self ? tr("  (you)") : "", r.alive ? "" : tr("  [dead]"));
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
        ImGui::Begin(tr("Buy"), nullptr,
                     windowFlags(ImGuiWindowFlags_NoCollapse, ImGuiWindowFlags_NoResize,
                                 ImGuiWindowFlags_NoMove));
        ImGui::PushFont(nullptr, 22.0f * u);
        ImGui::Text(tr("Money: $%d"), s.money);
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
            std::snprintf(label, sizeof label, "%s  ($%d)", tr(item.label), item.price);
            ImGui::BeginDisabled(s.money < item.price);
            if (ImGui::Button(label, ImVec2(-1.0f, 0.0f))) {
                purchases.emplace_back(item.item);
            }
            ImGui::EndDisabled();
        }
        ImGui::TextDisabled(tr("B or Escape to close"));
        ImGui::PopFont();
        ImGui::End();
    }

    // --- Settings (the pause menu) ---------------------------------------------
    if (menu != nullptr) {
        drawSettings(*menu, w, h, u);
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
                      tr("%s  %.2fx  %s   [Space] pause  [<- ->] seek 5 s  [Up/Down] speed  "
                         "[Click] next player  [V] first/third person  [F] free camera"),
                      s.demoPaused ? tr("PAUSED") : tr("PLAYING"), s.demoSpeed,
                      clock(static_cast<double>(s.demoTick) / s.tickRate).c_str());
        text(dl, 18 * u, ImVec2(x, y - 26 * u), IM_COL32(230, 230, 230, 255), buf);
    } else if (s.spectator) {
        text(dl, 18 * u, ImVec2(20 * u, h - 30 * u), IM_COL32(220, 220, 220, 230),
             tr("SPECTATING  [Click] next player  [V] first/third person  [F] free camera (WASD)"));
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
