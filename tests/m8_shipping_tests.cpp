#include "assets/asset_guid.h"
#include "core/atomic_file.h"
#include "core/environment.h"
#include "core/input_mapping.h"
#include "core/json.h"
#include "core/version.h"
#include "diagnostics/crash_handler.h"
#include "diagnostics/performance.h"
#include "gameplay/save_system.h"
#include "testing_framework.h"
#include "ui/shipping_settings.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace
{
struct TempDirectory {
    std::filesystem::path path = std::filesystem::temp_directory_path() /
                                 ("ge-m8-" + ge::assets::AssetGuid::generateRandom().toString());
    TempDirectory()
    {
        std::filesystem::create_directory(path);
    }
    TempDirectory(const TempDirectory&) = delete;
    TempDirectory& operator=(const TempDirectory&) = delete;
    TempDirectory(TempDirectory&&) = delete;
    TempDirectory& operator=(TempDirectory&&) = delete;
    ~TempDirectory()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};
std::string read(const std::filesystem::path& path)
{
    std::ifstream in(path);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}
} // namespace

TEST_CASE("M8 CHECK takes compile-time constant and explicit-bool conditions")
{
    // A constant condition must compile cleanly under MSVC /W4 /WX (C4127).
    constexpr int kAnswer = 42;
    CHECK(kAnswer == 42);
    REQUIRE(sizeof(std::uint32_t) == 4);
    // Explicit operator bool still converts, as it did with if (!(condition)).
    const std::optional<int> empty;
    const std::optional<int> full = 7;
    CHECK(!empty);
    CHECK(full);
}

TEST_CASE("M8 environmentVariable reports unset, empty and set variables")
{
    const char* name = "GE_M8_ENVIRONMENT_TEST";
#if defined(_WIN32)
    const auto set = [&](const char* value) { CHECK(_putenv_s(name, value) == 0); };
    // _putenv_s with an empty value removes the variable on Windows, so the
    // empty case is POSIX-only.
    set("");
    CHECK(!ge::environmentVariable(name).has_value());
#else
    const auto set = [&](const char* value) { CHECK(setenv(name, value, 1) == 0); };
    CHECK(unsetenv(name) == 0);
    CHECK(!ge::environmentVariable(name).has_value());
    set("");
    CHECK(ge::environmentVariable(name) == std::optional<std::string>(""));
#endif
    set("a value");
    CHECK(ge::environmentVariable(name) == std::optional<std::string>("a value"));
#if defined(_WIN32)
    set("");
#else
    CHECK(unsetenv(name) == 0);
#endif
}

TEST_CASE("M8-02 telemetry requires consent and revocation erases samples")
{
    TempDirectory temp;
    const auto path = temp.path / "performance.json";
    ge::diagnostics::PerformanceTelemetry t;
    t.record(12.0);
    CHECK(t.samples() == 0);
    CHECK(!t.write(path));
    CHECK(!std::filesystem::exists(path));
    t.setConsent(true);
    t.record(10.0);
    t.record(20.0);
    t.record(std::numeric_limits<double>::quiet_NaN());
    t.record(std::numeric_limits<double>::infinity());
    t.record(-1.0);
    CHECK(t.samples() == 2);
    REQUIRE(t.write(path));
    ge::json::Value json;
    REQUIRE(ge::json::parse(read(path), json));
    REQUIRE(json.find("mean_frame_ms") != nullptr);
    double mean = 0;
    CHECK(json.find("mean_frame_ms")->getDouble(mean));
    CHECK(mean == 15.0);
    CHECK(json.size() == 6); // Whitelisted fields only.
    t.setConsent(false);
    CHECK(t.samples() == 0);
    CHECK(!t.write(temp.path / "disabled.json"));
    CHECK(!std::filesystem::exists(temp.path / "disabled.json"));
    t.setConsent(true);
    CHECK(t.samples() == 0);
}

TEST_CASE("M8-03 quality profiles have explicit behavior and reject typos")
{
    using namespace ge::ui;
    const auto high = qualityProfile(parseQuality("high"));
    const auto low = qualityProfile(parseQuality("low"));
    const auto deck = qualityProfile(parseQuality("deck"));
    CHECK(high.samples > low.samples);
    CHECK(high.ssao && !low.ssao);
    CHECK(high.bloom && !low.bloom);
    CHECK(deck.width == 1280 && deck.height == 800);
    CHECK(high.width == 0);
    bool failed = false;
    try {
        (void)parseQuality("hihg");
    } catch (const std::invalid_argument&) {
        failed = true;
    }
    CHECK(failed);
}

TEST_CASE("M8-04 accessibility settings reject nonfinite scale and localization falls back")
{
    ge::ui::AccessibilitySettings settings;
    settings.uiScale = std::numeric_limits<float>::quiet_NaN();
    CHECK(!ge::ui::validateAccessibility(settings));
    CHECK(settings.uiScale == 1.0f);
    settings.uiScale = 5.0f;
    CHECK(!ge::ui::validateAccessibility(settings));
    CHECK(settings.uiScale == 1.5f);
    CHECK(std::string(ge::ui::capstoneText("es", "Buy")) == "Comprar");
    CHECK(std::string(ge::ui::capstoneText("xx", "Buy")) == "Buy");
    CHECK(std::string(ge::ui::capstoneText("es", "Unknown")) == "Unknown");
}

TEST_CASE("M8-06 failed save replacement preserves existing data and reports failure")
{
    TempDirectory temp;
    const auto file = temp.path / "save.gesave";
    REQUIRE(ge::writeFileAtomically(file, "previous"));
    REQUIRE(ge::writeFileAtomically(file, "replacement"));
    CHECK(read(file) == "replacement");
    const auto directory = temp.path / "occupied";
    std::filesystem::create_directory(directory);
    REQUIRE(ge::writeFileAtomically(directory / "keep", "important"));
    ge::gameplay::SaveGame save;
    std::string error;
    CHECK(!ge::gameplay::writeSaveFile(directory, save, &error));
    CHECK(!error.empty());
    CHECK(read(directory / "keep") == "important");
    CHECK(std::distance(std::filesystem::directory_iterator(temp.path),
                        std::filesystem::directory_iterator{}) == 2);
    // Sparse oversized file exercises the read cap without a large allocation.
    const auto oversized = temp.path / "oversized";
    {
        std::ofstream out(oversized);
        out.seekp(std::streamoff{17} * 1024 * 1024);
        out.put('x');
    }
    CHECK(!ge::gameplay::readSaveFile(oversized, save, &error));
    CHECK(error.find("limit") != std::string::npos);
}

// ---------------------------------------------------------------------------
// M8-01 SDK version, M8-02 crash handler configuration, M8-02/M8-04 settings,
// M8-04 localization, palette and rebinding.
// ---------------------------------------------------------------------------

TEST_CASE("M8-01 SDK version: headers and library agree; 0.x minor releases are incompatible")
{
    const ge::SdkVersion v = ge::sdkVersion();
    CHECK(v.major == GE_VERSION_MAJOR);
    CHECK(v.minor == GE_VERSION_MINOR);
    CHECK(v.patch == GE_VERSION_PATCH);
    CHECK(std::string(ge::sdkVersionString()) == GE_VERSION_STRING);
    CHECK(ge::sdkCompatible());
    CHECK(ge::sdkCompatible({v.major, v.minor, v.patch + 7})); // patches are compatible
    CHECK(!ge::sdkCompatible({v.major + 1, v.minor, v.patch}));
    if (v.major == 0) {
        CHECK(!ge::sdkCompatible({0, v.minor + 1, 0}));
    }
}

TEST_CASE("M8-02 crash handler rejects unusable configuration without installing")
{
    TempDirectory temp;
    std::string error;
    ge::diagnostics::CrashHandlerConfig bad;
    bad.directory = temp.path;
    bad.application = "../escape";
    CHECK(!ge::diagnostics::installCrashHandler(bad, &error));
    CHECK(!error.empty());
    bad.application = "";
    CHECK(!ge::diagnostics::installCrashHandler(bad, &error));
    bad.application = "ok";
    bad.directory.clear();
    CHECK(!ge::diagnostics::installCrashHandler(bad, &error));
    CHECK(!ge::diagnostics::crashHandlerInstalled());
    CHECK(!ge::diagnostics::defaultCrashDirectory().empty());
}

TEST_CASE("M8-04 client settings round-trip and reject bad files transactionally")
{
    ge::ui::ClientSettings s;
    s.language = "es";
    s.quality = ge::ui::ShippingQuality::Deck;
    s.accessibility.uiScale = 1.25f;
    s.accessibility.reduceFlashes = true;
    s.accessibility.highContrast = true;
    s.sensitivity = 0.0031f;
    s.invertY = true;
    s.toggleCrouch = true;
    s.telemetryConsent = true;
    ge::ui::ClientSettings parsed;
    std::string error;
    REQUIRE(ge::ui::parseClientSettings(ge::ui::serializeClientSettings(s), parsed, &error));
    CHECK(parsed == s);
    // Serialization is canonical.
    CHECK(ge::ui::serializeClientSettings(parsed) == ge::ui::serializeClientSettings(s));

    // Defaults: telemetry is off unless the player opts in.
    ge::ui::ClientSettings defaults;
    REQUIRE(ge::ui::parseClientSettings("version = 1\n", defaults, &error));
    CHECK(!defaults.telemetryConsent);
    CHECK(defaults == ge::ui::ClientSettings{});

    const char* bad[] = {
        "language = es\n",              // no version
        "version = 2\n",                // future version
        "version = 1\nlanguage = fr\n", // unsupported language
        "version = 1\nui_scale = 3\n",  // out of range
        "version = 1\nui_scale = nan\n",
        "version = 1\nsensitivity = 1\n",
        "version = 1\ninvert_y = yes\n",
        "version = 1\nquality = ultra\n",
        "version = 1\nmystery = 1\n",                  // unknown key
        "version = 1\nlanguage = es\nlanguage = en\n", // duplicate
        "version = 1\nlanguage\n",                     // no '='
    };
    for (const char* text : bad) {
        ge::ui::ClientSettings untouched = s;
        CHECK(!ge::ui::parseClientSettings(text, untouched, &error));
        CHECK(untouched == s);
        CHECK(!error.empty());
    }
    ge::ui::ClientSettings untouched = s;
    CHECK(
        !ge::ui::parseClientSettings(std::string(std::size_t{70} * 1024, '#'), untouched, &error));
    CHECK(untouched == s);

    TempDirectory temp;
    const auto file = temp.path / "nested" / "gefps.cfg";
    ge::ui::ClientSettings loaded;
    CHECK(!ge::ui::loadClientSettings(file, loaded, &error));
    CHECK(error == "missing");
    REQUIRE(ge::ui::saveClientSettings(file, s, &error));
    REQUIRE(ge::ui::loadClientSettings(file, loaded, &error));
    CHECK(loaded == s);
    CHECK(!ge::ui::defaultConfigDirectory().empty());
}

namespace
{
// The printf conversions of a format string, in order ("%d", "%s", "%.2f").
std::vector<std::string> conversions(std::string_view format)
{
    std::vector<std::string> out;
    for (std::size_t i = 0; i < format.size(); ++i) {
        if (format[i] != '%') {
            continue;
        }
        if (i + 1 < format.size() && format[i + 1] == '%') {
            ++i;
            continue;
        }
        std::size_t j = i + 1;
        while (j < format.size() &&
               std::string_view("diouxXeEfgGcsp").find(format[j]) == std::string_view::npos) {
            ++j;
        }
        out.emplace_back(format.substr(i, j - i + 1));
        i = j;
    }
    return out;
}

bool validUtf8(std::string_view s)
{
    for (std::size_t i = 0; i < s.size();) {
        const unsigned c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80u            ? 1
                              : (c >> 5u) == 0x6u  ? 2
                              : (c >> 4u) == 0xEu  ? 3
                              : (c >> 3u) == 0x1Eu ? 4
                                                   : 0;
        if (n == 0 || i + n > s.size()) {
            return false;
        }
        for (std::size_t k = 1; k < n; ++k) {
            if ((static_cast<unsigned>(static_cast<unsigned char>(s[i + k])) >> 6u) != 0x2u) {
                return false;
            }
        }
        i += n;
    }
    return true;
}
} // namespace

TEST_CASE("M8-04 every Spanish string keeps the English printf conversions and is valid UTF-8")
{
    const auto table = ge::ui::capstoneTranslations("es");
    REQUIRE(table.size() >= 80);
    for (const auto& [en, es] : table) {
        CHECK(!es.empty());
        CHECK(validUtf8(es));
        CHECK(conversions(en) == conversions(es));
        const std::string key(en);
        CHECK(std::string_view(ge::ui::capstoneText("es", key.c_str())) == es);
    }
    // Accented Spanish survives (not an ASCII transliteration).
    CHECK(std::string(ge::ui::capstoneText("es", "Free camera")) == "Cámara libre");
    CHECK(ge::ui::supportedLanguage("es"));
    CHECK(!ge::ui::supportedLanguage("fr"));
    CHECK(ge::ui::capstoneTranslations("fr").empty());
}

namespace
{
std::array<double, 3> labOf(std::array<double, 3> linear)
{
    const double x = 0.4124 * linear[0] + 0.3576 * linear[1] + 0.1805 * linear[2];
    const double y = 0.2126 * linear[0] + 0.7152 * linear[1] + 0.0722 * linear[2];
    const double z = 0.0193 * linear[0] + 0.1192 * linear[1] + 0.9505 * linear[2];
    auto f = [](double t) { return t > 0.008856 ? std::cbrt(t) : 7.787 * t + 16.0 / 116.0; };
    return {116.0 * f(y) - 16.0, 500.0 * (f(x / 0.95047) - f(y)), 200.0 * (f(y) - f(z / 1.08883))};
}

double simulatedDeltaE(ge::ui::Rgb8 a, ge::ui::Rgb8 b, const double (&m)[3][3])
{
    auto linear = [](std::uint8_t c) {
        const double v = c / 255.0;
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    auto simulate = [&](ge::ui::Rgb8 c) {
        const double in[3] = {linear(c.r), linear(c.g), linear(c.b)};
        std::array<double, 3> out{};
        for (int i = 0; i < 3; ++i) {
            out[static_cast<std::size_t>(i)] =
                std::clamp(m[i][0] * in[0] + m[i][1] * in[1] + m[i][2] * in[2], 0.0, 1.0);
        }
        return labOf(out);
    };
    const auto la = simulate(a);
    const auto lb = simulate(b);
    return std::sqrt((la[0] - lb[0]) * (la[0] - lb[0]) + (la[1] - lb[1]) * (la[1] - lb[1]) +
                     (la[2] - lb[2]) * (la[2] - lb[2]));
}
} // namespace

TEST_CASE("M8-04 team colours stay distinct under protan, deutan and tritan colour vision")
{
    // Machado, Oliveira & Fernandes (2009), severity 1.0, linear RGB.
    constexpr double normal[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    constexpr double protan[3][3] = {{0.152286, 1.052583, -0.204868},
                                     {0.114503, 0.786281, 0.099216},
                                     {-0.003882, -0.048116, 1.051998}};
    constexpr double deutan[3][3] = {{0.367322, 0.860646, -0.227968},
                                     {0.280085, 0.672501, 0.047413},
                                     {-0.011820, 0.042940, 0.968881}};
    constexpr double tritan[3][3] = {{1.255528, -0.076749, -0.178779},
                                     {-0.078411, 0.930809, 0.147602},
                                     {0.004733, 0.691367, 0.303900}};
    const auto attackers = ge::ui::teamColor(1);
    const auto defenders = ge::ui::teamColor(2);
    // CIE76 delta E above 40 is an unmistakable difference.
    CHECK(simulatedDeltaE(attackers, defenders, normal) > 40.0);
    CHECK(simulatedDeltaE(attackers, defenders, protan) > 40.0);
    CHECK(simulatedDeltaE(attackers, defenders, deutan) > 40.0);
    CHECK(simulatedDeltaE(attackers, defenders, tritan) > 40.0);
}

TEST_CASE("M8-04 rebinding replaces keyboard/mouse sources, keeps gamepad, steals the key")
{
    ge::InputMapping m = ge::makeDefaultShooterMapping();
    using Slot = ge::InputMapping::BindingSlot;
    const auto r = ge::InputSource::key(ge::Key::R);
    // Jump moves to R; Reload loses R (one key, one control) but keeps its pad button.
    const std::size_t reloadPadBefore = [&] {
        std::size_t n = 0;
        for (const auto& b : m.actionBindings()) {
            if (b.action == "Reload") {
                for (const auto& s : b.sources) {
                    n += s.kind == ge::InputSource::Kind::GamepadButton ? 1u : 0u;
                }
            }
        }
        return n;
    }();
    REQUIRE(m.rebindKeyboardMouse("Jump", Slot::Action, r));
    CHECK(m.keyboardMouseSources("Jump", Slot::Action) == std::vector<ge::InputSource>{r});
    CHECK(m.keyboardMouseSources("Reload", Slot::Action).empty());
    std::size_t reloadPadAfter = 0;
    bool jumpPad = false;
    for (const auto& b : m.actionBindings()) {
        for (const auto& s : b.sources) {
            if (s.kind == ge::InputSource::Kind::GamepadButton) {
                reloadPadAfter += b.action == "Reload" ? 1u : 0u;
                jumpPad = jumpPad || b.action == "Jump";
            }
        }
    }
    CHECK(reloadPadAfter == reloadPadBefore);
    CHECK(jumpPad);

    // ESDF movement for players who cannot use WASD.
    REQUIRE(
        m.rebindKeyboardMouse("MoveForward", Slot::AxisPositive, ge::InputSource::key(ge::Key::E)));
    REQUIRE(
        m.rebindKeyboardMouse("MoveForward", Slot::AxisNegative, ge::InputSource::key(ge::Key::D)));
    CHECK(m.keyboardMouseSources("MoveForward", Slot::AxisNegative) ==
          std::vector<ge::InputSource>{ge::InputSource::key(ge::Key::D)});
    CHECK(m.keyboardMouseSources("MoveRight", Slot::AxisPositive).empty()); // D was stolen

    ge::InputDeviceState devices;
    devices.keys[static_cast<std::size_t>(ge::Key::E)] = true;
    m.update(devices, 1.0f / 60.0f);
    CHECK(m.axis("MoveForward") > 0.5f);
    devices = {};
    devices.keys[static_cast<std::size_t>(ge::Key::R)] = true;
    m.update(devices, 1.0f / 60.0f);
    CHECK(m.action("Jump").held);
    CHECK(!m.action("Reload").held);

    // Rebinds survive a restart (the bindings file).
    ge::InputMapping reloaded;
    REQUIRE(reloaded.deserialize(m.serialize()));
    CHECK(reloaded.keyboardMouseSources("Jump", Slot::Action) == std::vector<ge::InputSource>{r});

    // The settings screen shows names a player recognises.
    CHECK(ge::InputMapping::displayName(ge::InputSource::key(ge::Key::W)) == "W");
    CHECK(ge::InputMapping::displayName(ge::InputSource::key(ge::Key::Space)) == "Space");
    CHECK(ge::InputMapping::displayName(ge::InputSource::key(ge::Key::LeftControl)) == "Left Ctrl");
    CHECK(ge::InputMapping::displayName(ge::InputSource::key(ge::Key::F3)) == "F3");
    CHECK(ge::InputMapping::displayName(ge::InputSource::mouse(ge::MouseButton::Left)) ==
          "Mouse left");

    // Invalid targets and sources change nothing.
    const std::string before = m.serialize();
    CHECK(!m.rebindKeyboardMouse("NoSuchAction", Slot::Action, r));
    CHECK(!m.rebindKeyboardMouse("Jump", Slot::Action, ge::InputSource::gamepadButton(0)));
    CHECK(!m.rebindKeyboardMouse("LookYaw", Slot::AxisPositive, r)); // analog axis
    CHECK(m.serialize() == before);
}
