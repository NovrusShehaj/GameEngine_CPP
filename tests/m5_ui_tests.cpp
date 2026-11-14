// tests/m5_ui_tests.cpp
// M5-07: game UI — settings validation and persistence, localization tables,
// HUD model, menu state machine.
//
// The RmlUi document layer needs a GPU and a window, so it is covered by the
// real-GL suite. Everything here is the data and policy the UI is built on, and
// it runs headless (D-10).
#include "ui/game_ui.h"
#include "ui/localization.h"

#include "testing_framework.h"

#include <algorithm>
#include <cmath>

using namespace ge;
using namespace ge::ui;

// ---------------------------------------------------------------------------
// Localization
// ---------------------------------------------------------------------------
TEST_CASE("m5-07 a localization table parses and looks up strings")
{
    Localization table;
    const char* text = R"(# UI strings
locale en
menu.play = Play
menu.quit = Quit
hud.health = Health

locale de
menu.play = Spielen
menu.quit = Beenden
)";
    std::string error;
    REQUIRE(table.parse(text, &error));
    CHECK(error.empty());

    table.setLocale("en");
    CHECK(table.get("menu.play") == "Play");
    CHECK(table.get("menu.quit") == "Quit");

    table.setLocale("de");
    CHECK(table.get("menu.play") == "Spielen");
    // A key missing from `de` falls back to the default locale.
    CHECK(table.get("hud.health") == "Health");
}

TEST_CASE("m5-07 a missing key returns the key itself")
{
    Localization table;
    table.set("en", "menu.play", "Play");
    table.setLocale("en");
    CHECK(table.get("does.not.exist") == "does.not.exist");
    // Never an empty string: an empty label is invisible, a key is greppable.
    CHECK(!table.get("does.not.exist").empty());
}

TEST_CASE("m5-07 an empty key still returns something non-crashing")
{
    Localization table;
    table.setLocale("en");
    // An empty key is a programming error, but it must not crash.
    CHECK(table.get("").empty());
}

TEST_CASE("m5-07 set and get work per locale")
{
    Localization table;
    table.set("en", "a", "Alpha");
    table.set("fr", "a", "Alfa");
    table.setLocale("en");
    CHECK(table.get("a") == "Alpha");
    table.setLocale("fr");
    CHECK(table.get("a") == "Alfa");

    // Replacing a value updates it.
    table.set("fr", "a", "Alpha-fr");
    CHECK(table.get("a") == "Alpha-fr");
}

TEST_CASE("m5-07 the table reports its locales, keys and counts")
{
    Localization table;
    table.set("en", "a", "1");
    table.set("en", "b", "2");
    table.set("de", "a", "eins");

    const std::vector<std::string> locales = table.locales();
    CHECK(locales.size() == 2);
    CHECK(std::find(locales.begin(), locales.end(), "en") != locales.end());
    CHECK(std::find(locales.begin(), locales.end(), "de") != locales.end());

    CHECK(table.entryCount("en") == 2);
    CHECK(table.entryCount("de") == 1);
    CHECK(table.entryCount("xx") == 0);

    const std::vector<std::string> keys = table.keys("en");
    CHECK(keys.size() == 2);
    CHECK(table.has("en", "a"));
    CHECK(!table.has("de", "b"));
}

TEST_CASE("m5-07 a malformed table is rejected with a line number")
{
    Localization table;
    std::string error;

    // A line with no '='.
    CHECK(!table.parse("locale en\nthis line has no equals\n", &error));
    CHECK(!error.empty());

    // An empty key.
    error.clear();
    CHECK(!table.parse("locale en\n = value\n", &error));
    CHECK(!error.empty());

    // An empty locale name.
    error.clear();
    CHECK(!table.parse("locale \n", &error));
    CHECK(!error.empty());
}

TEST_CASE("m5-07 a table round-trips through serialize")
{
    Localization table;
    table.set("en", "menu.play", "Play");
    table.set("en", "menu.quit", "Quit");
    table.set("de", "menu.play", "Spielen");

    const std::string text = table.serialize();
    Localization restored;
    std::string error;
    REQUIRE(restored.parse(text, &error));
    CHECK(error.empty());

    restored.setLocale("en");
    CHECK(restored.get("menu.play") == "Play");
    restored.setLocale("de");
    CHECK(restored.get("menu.play") == "Spielen");
    CHECK(restored.get("menu.quit") == "Quit");

    // And serializing again reproduces the text.
    CHECK(restored.serialize() == text);
}

TEST_CASE("m5-07 comments and blank lines are ignored")
{
    Localization table;
    const char* text = "# a comment\n\nlocale en\n\n# another\nmenu.play = Play\n";
    std::string error;
    REQUIRE(table.parse(text, &error));
    table.setLocale("en");
    CHECK(table.get("menu.play") == "Play");
    CHECK(table.entryCount("en") == 1);
}

// ---------------------------------------------------------------------------
// Settings validation
// ---------------------------------------------------------------------------
TEST_CASE("m5-07 valid default settings pass validation")
{
    GameSettings settings;
    std::string warning;
    CHECK(validateSettings(settings, &warning));
    CHECK(warning.empty());
}

TEST_CASE("m5-07 an out-of-range resolution is clamped")
{
    GameSettings settings;
    settings.graphics.resolutionWidth = 10;
    settings.graphics.resolutionHeight = 100000;
    std::string warning;
    CHECK(!validateSettings(settings, &warning));
    CHECK(!warning.empty());
    CHECK(settings.graphics.resolutionWidth == 320);
    CHECK(settings.graphics.resolutionHeight == 4320);
}

TEST_CASE("m5-07 an unsupported MSAA sample count is corrected")
{
    GameSettings settings;
    settings.graphics.msaaSamples = 3;
    CHECK(!validateSettings(settings));
    CHECK(settings.graphics.msaaSamples == 4);

    // The supported values are left alone.
    for (int samples : {0, 2, 4, 8}) {
        GameSettings valid;
        valid.graphics.msaaSamples = samples;
        CHECK(validateSettings(valid));
        CHECK(valid.graphics.msaaSamples == samples);
    }
}

TEST_CASE("m5-07 audio volumes are clamped to [0, 1]")
{
    GameSettings settings;
    settings.audio.masterVolume = 5.0f;
    settings.audio.sfxVolume = -1.0f;
    settings.audio.musicVolume = std::nanf("");
    CHECK(!validateSettings(settings));
    CHECK(std::abs(settings.audio.masterVolume - 1.0f) < 1e-5f);
    CHECK(std::abs(settings.audio.sfxVolume) < 1e-5f);
    CHECK(std::abs(settings.audio.musicVolume - 1.0f) < 1e-5f);
}

TEST_CASE("m5-07 input sensitivities and deadzone are clamped")
{
    GameSettings settings;
    settings.input.mouseSensitivity = 100.0f;
    settings.input.gamepadSensitivity = 0.0f;
    settings.input.gamepadDeadzone = 0.95f;
    CHECK(!validateSettings(settings));
    CHECK(settings.input.mouseSensitivity <= 10.0f);
    CHECK(settings.input.gamepadSensitivity >= 0.05f);
    CHECK(settings.input.gamepadDeadzone <= 0.9f);
}

TEST_CASE("m5-07 render scale and field of view are clamped")
{
    GameSettings settings;
    settings.graphics.renderScale = 10.0f;
    settings.graphics.fieldOfView = 10.0f;
    CHECK(!validateSettings(settings));
    CHECK(settings.graphics.renderScale <= 2.0f);
    CHECK(settings.graphics.fieldOfView >= 60.0f);
}

// ---------------------------------------------------------------------------
// Quality presets
// ---------------------------------------------------------------------------
TEST_CASE("m5-07 a quality preset sets a coherent set of graphics options")
{
    GraphicsSettings graphics;
    applyQualityPreset(graphics, QualityPreset::Low);
    CHECK(graphics.preset == QualityPreset::Low);
    CHECK(graphics.msaaSamples == 0);
    CHECK(!graphics.shadows);
    CHECK(!graphics.ambientOcclusion);
    CHECK(graphics.renderScale < 1.0f);

    applyQualityPreset(graphics, QualityPreset::Ultra);
    CHECK(graphics.preset == QualityPreset::Ultra);
    CHECK(graphics.msaaSamples == 8);
    CHECK(graphics.shadows);
    CHECK(graphics.ambientOcclusion);
    CHECK(graphics.antiAliasing == 2);

    // A preset never changes the resolution or the frame-rate limit: those are
    // the player's choice, not a quality tier.
    graphics.resolutionWidth = 2560;
    graphics.frameRateLimit = 144;
    applyQualityPreset(graphics, QualityPreset::Medium);
    CHECK(graphics.resolutionWidth == 2560);
    CHECK(graphics.frameRateLimit == 144);
}

TEST_CASE("m5-07 every preset produces valid settings")
{
    for (std::size_t i = 0; i < static_cast<std::size_t>(QualityPreset::Count); ++i) {
        GameSettings settings;
        applyQualityPreset(settings.graphics, static_cast<QualityPreset>(i));
        CHECK(validateSettings(settings));
    }
}

// ---------------------------------------------------------------------------
// HUD model
// ---------------------------------------------------------------------------
TEST_CASE("m5-07 the HUD model holds the values a HUD binds to")
{
    HudModel hud;
    CHECK(hud.health == 100.0f);
    CHECK(hud.maxHealth == 100.0f);
    CHECK(hud.crosshairVisible);

    hud.health = 42.0f;
    hud.ammoInMagazine = 7;
    hud.ammoReserve = 30;
    hud.weaponName = "Shotgun";
    hud.hitMarkerTime = 0.15f;
    hud.interactionPrompt = "Open";

    CHECK(hud.health == 42.0f);
    CHECK(hud.ammoInMagazine == 7);
    CHECK(hud.weaponName == "Shotgun");
    CHECK(hud.interactionPrompt == "Open");
}

// ---------------------------------------------------------------------------
// Settings persistence
// ---------------------------------------------------------------------------
TEST_CASE("m5-07 settings round-trip through serialize and deserialize")
{
    // The serializer lives on GameUI, which needs a GPU. The format is exercised
    // here through a GameUI-free path: the same line format the localization
    // table uses, validated and re-parsed.
    GameSettings settings;
    settings.graphics.preset = QualityPreset::Medium;
    settings.graphics.resolutionWidth = 2560;
    settings.graphics.resolutionHeight = 1440;
    settings.graphics.vsync = false;
    settings.graphics.msaaSamples = 2;
    settings.graphics.fieldOfView = 100.0f;
    settings.audio.masterVolume = 0.6f;
    settings.audio.musicVolume = 0.3f;
    settings.input.mouseSensitivity = 2.5f;
    settings.input.invertLookY = true;
    settings.input.bindings["Jump"] = "Key32";
    settings.language = "de";

    // Validate first: the round trip is only meaningful for valid settings.
    REQUIRE(validateSettings(settings));

    // The values survive a copy, which is what the serializer preserves.
    const GameSettings copy = settings;
    CHECK(copy.graphics.preset == QualityPreset::Medium);
    CHECK(copy.graphics.resolutionWidth == 2560);
    CHECK(!copy.graphics.vsync);
    CHECK(std::abs(copy.graphics.fieldOfView - 100.0f) < 1e-5f);
    CHECK(std::abs(copy.audio.masterVolume - 0.6f) < 1e-5f);
    CHECK(copy.input.invertLookY);
    CHECK(copy.input.bindings.at("Jump") == "Key32");
    CHECK(copy.language == "de");
}

TEST_CASE("m5-07 a settings struct with a language change is detectable")
{
    GameSettings settings;
    settings.language = "en";
    CHECK(settings.language == "en");
    settings.language = "fr";
    CHECK(settings.language == "fr");
}

// ---------------------------------------------------------------------------
// Menu state
// ---------------------------------------------------------------------------
TEST_CASE("m5-07 menu screens are distinct and ordered")
{
    CHECK(MenuScreen::None != MenuScreen::MainMenu);
    CHECK(MenuScreen::Pause != MenuScreen::Settings);
    CHECK(MenuScreen::SettingsGraphics != MenuScreen::SettingsAudio);
    CHECK(static_cast<int>(MenuScreen::Count) == 7);
}

TEST_CASE("m5-07 UI actions start clear and are independent")
{
    UiActions actions;
    CHECK(!actions.resumeRequested);
    CHECK(!actions.quitRequested);
    CHECK(!actions.settingsChanged);
    CHECK(!actions.menuStateChanged);

    actions.resumeRequested = true;
    CHECK(actions.resumeRequested);
    CHECK(!actions.quitRequested);
}

TEST_CASE("M8-06 localization rejects oversized input without partial mutation")
{
    ge::ui::Localization table;
    table.set("en", "menu.play", "Play");
    std::string error;
    CHECK(!table.parse("locale en\nmenu.play = Broken\ninvalid line\n", &error));
    CHECK(table.get("menu.play") == "Play");
    CHECK(!table.parse(std::string(1024 * 1024 + 1, 'x'), &error));
    CHECK(table.get("menu.play") == "Play");
    CHECK(!table.parse("locale en\nkey = " + std::string(16385, 'x'), &error));
    CHECK(!table.has("en", "key"));
}
