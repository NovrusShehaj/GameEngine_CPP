// engine/include/ui/game_ui.h
// Game UI over RmlUi (M5-07): HUD, menus, settings screens, font rendering and
// localization.
//
// RmlUi is the document/layout engine (D-07); it renders through an
// `RmlUi::RenderInterface` that this module implements on top of the engine's
// RHI, so no GL call appears here and the UI works on any future backend (D-03).
//
// The split:
//  - `GameUI` owns the RmlUi context, the document set, the settings model and
//    the input routing.
//  - `HudModel` is the data a HUD binds to (health, ammo, crosshair state). RmlUi
//    data bindings read it, so gameplay writes plain values and never touches a
//    document.
//  - `SettingsModel` is the graphics/audio/input settings a settings screen
//    edits, with validation and a serialize/deserialize round trip so the screen
//    persists what the player chose.
//
// A headless build compiles this module out entirely: it needs a GPU and a
// window, and a dedicated server has neither (D-10).
#pragma once

#include "ui/localization.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ge
{
class Input;
}

namespace ge::rhi
{
class IDevice;
class ICommandList;
} // namespace ge::rhi

namespace ge::ui
{

// --- HUD data ---------------------------------------------------------------
// What a HUD document binds to. Gameplay writes these; the document reads them.
struct HudModel {
    float health = 100.0f;
    float maxHealth = 100.0f;
    float armor = 0.0f;
    std::int32_t ammoInMagazine = 30;
    std::int32_t ammoReserve = 90;
    std::string weaponName = "Rifle";
    std::int32_t score = 0;
    std::int32_t kills = 0;
    std::int32_t deaths = 0;
    // 0..1, drives the crosshair spread.
    float crosshairSpread = 0.0f;
    bool crosshairVisible = true;
    // A hit marker's remaining time, in seconds.
    float hitMarkerTime = 0.0f;
    // A damage indicator's remaining time and the direction it came from
    // (radians, relative to the camera).
    float damageIndicatorTime = 0.0f;
    float damageIndicatorDirection = 0.0f;
    // The interaction prompt, empty when there is nothing to interact with.
    std::string interactionPrompt;
    // Objective text.
    std::string objective;
    // A subtitle line, empty when silent.
    std::string subtitle;
    float subtitleTime = 0.0f;
};

// --- Settings ---------------------------------------------------------------
enum class QualityPreset : std::uint8_t { Low = 0, Medium = 1, High = 2, Ultra = 3, Count = 4 };

struct GraphicsSettings {
    QualityPreset preset = QualityPreset::High;
    std::uint32_t resolutionWidth = 1920;
    std::uint32_t resolutionHeight = 1080;
    bool fullscreen = false;
    bool vsync = true;
    // 0 = unlimited.
    std::uint32_t frameRateLimit = 0;
    int msaaSamples = 4; // 0, 2, 4, 8
    bool shadows = true;
    int shadowQuality = 2; // 0..3
    bool ambientOcclusion = true;
    bool bloom = true;
    int antiAliasing = 1; // 0 = off, 1 = SMAA, 2 = TAA
    float renderScale = 1.0f;
    float fieldOfView = 90.0f;
};

struct AudioSettings {
    float masterVolume = 1.0f;
    float sfxVolume = 1.0f;
    float musicVolume = 0.7f;
    float voiceVolume = 1.0f;
    float ambientVolume = 0.8f;
    float uiVolume = 1.0f;
    bool subtitles = true;
};

struct InputSettings {
    float mouseSensitivity = 1.0f;
    bool invertLookY = false;
    float gamepadSensitivity = 1.0f;
    float gamepadDeadzone = 0.18f;
    bool toggleCrouch = false;
    bool toggleSprint = false;
    // Action -> primary input source name, from InputMapping::sourceName.
    std::map<std::string, std::string> bindings;
};

struct GameSettings {
    GraphicsSettings graphics;
    AudioSettings audio;
    InputSettings input;
    std::string language = "en";
};

// Validates and clamps a settings struct in place. Returns false when a value
// had to be corrected, with a description of what changed.
bool validateSettings(GameSettings& settings, std::string* outWarning = nullptr);
// Applies a quality preset to the graphics settings, leaving resolution and
// frame-rate limit alone.
void applyQualityPreset(GraphicsSettings& graphics, QualityPreset preset);

// --- Menu state -------------------------------------------------------------
enum class MenuScreen : std::uint8_t {
    None = 0,
    MainMenu,
    Pause,
    Settings,
    SettingsGraphics,
    SettingsAudio,
    SettingsInput,
    Count,
};

// What the UI wants the game to do. The game reads this each frame.
struct UiActions {
    bool resumeRequested = false;
    bool quitRequested = false;
    bool restartRequested = false;
    bool settingsChanged = false;
    bool languageChanged = false;
    // Set when a menu was opened or closed this frame, so the game can release
    // or capture the mouse.
    bool menuStateChanged = false;
};

struct GameUiConfig {
    std::string title = "GameEngine";
    // Directory holding the .rml documents and their .rcss stylesheets.
    std::string documentRoot;
    // Font files to load, relative to documentRoot.
    std::vector<std::string> fontFiles;
    std::uint32_t width = 1920;
    std::uint32_t height = 1080;
    // The locale loaded at startup.
    std::string language = "en";
};

// The UI system. A headless build never constructs one.
class GameUI
{
public:
    GameUI(rhi::IDevice& device, const GameUiConfig& config);
    ~GameUI();

    GameUI(const GameUI&) = delete;
    GameUI& operator=(const GameUI&) = delete;
    GameUI(GameUI&&) = delete;
    GameUI& operator=(GameUI&&) = delete;

    // --- Documents --------------------------------------------------------
    // Loads a document from `documentRoot`. Returns false and sets lastError()
    // when the file is missing or fails to parse.
    bool loadDocument(std::string_view name);
    bool hasDocument(std::string_view name) const;
    // Shows a document (a HUD is always shown; a menu is shown on demand).
    void showDocument(std::string_view name);
    void hideDocument(std::string_view name);
    bool isDocumentVisible(std::string_view name) const;
    std::size_t documentCount() const noexcept
    {
        return m_documents.size();
    }

    // --- HUD --------------------------------------------------------------
    HudModel& hud() noexcept
    {
        return m_hud;
    }
    const HudModel& hud() const noexcept
    {
        return m_hud;
    }
    // Pushes the HUD model into the bound document. Called by update().
    void refreshHud();

    // --- Menus ------------------------------------------------------------
    MenuScreen currentMenu() const noexcept
    {
        return m_menu;
    }
    bool isMenuOpen() const noexcept
    {
        return m_menu != MenuScreen::None;
    }
    void openMenu(MenuScreen screen);
    void closeMenu();
    // The actions the UI produced this frame. Cleared by consumeActions().
    const UiActions& actions() const noexcept
    {
        return m_actions;
    }
    UiActions consumeActions();

    // --- Settings ---------------------------------------------------------
    GameSettings& settings() noexcept
    {
        return m_settings;
    }
    const GameSettings& settings() const noexcept
    {
        return m_settings;
    }
    // Applies the settings to the UI's own state (language, resolution) and
    // marks them changed. Validation is the caller's job.
    void applySettings(const GameSettings& settings);
    // Serializes the settings to the same line format the localization table
    // uses, so one file holds both.
    std::string serializeSettings() const;
    bool deserializeSettings(std::string_view text, std::string* outError = nullptr);

    // --- Localization -----------------------------------------------------
    Localization& localization() noexcept
    {
        return m_localization;
    }
    const Localization& localization() const noexcept
    {
        return m_localization;
    }
    bool loadLocalization(std::string_view text, std::string* outError = nullptr);
    void setLanguage(std::string language);

    // --- Frame ------------------------------------------------------------
    // Routes input, updates the RmlUi context and refreshes the HUD.
    void update(Input& input, float deltaSeconds);
    // Draws every visible document. `viewProj` is unused for 2D UI but kept so a
    // future 3D UI can use it.
    void render(rhi::ICommandList& cmd, std::uint32_t viewportWidth, std::uint32_t viewportHeight);
    void setViewport(std::uint32_t width, std::uint32_t height);

    // --- Diagnostics ------------------------------------------------------
    const std::string& lastError() const noexcept
    {
        return m_lastError;
    }
    // Number of draw calls the UI issued last frame, for the perf overlay.
    std::uint32_t drawCallCount() const noexcept
    {
        return m_drawCalls;
    }

private:
    struct Impl;

    bool loadDocumentInternal(std::string_view name, bool show);
    std::string resolvePath(std::string_view name) const;

    GameUiConfig m_config;
    std::unique_ptr<Impl> m_impl;
    std::map<std::string, bool> m_documents;
    HudModel m_hud;
    GameSettings m_settings;
    Localization m_localization;
    MenuScreen m_menu = MenuScreen::None;
    UiActions m_actions;
    std::uint32_t m_drawCalls = 0;
    std::string m_lastError;
};

} // namespace ge::ui
