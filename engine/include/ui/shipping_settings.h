#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__GNUC__) || defined(__clang__)
#define GE_FORMAT_TRANSLATION(index) __attribute__((format_arg(index)))
#else
#define GE_FORMAT_TRANSLATION(index)
#endif

namespace ge::ui
{
enum class ShippingQuality { Competitive, Low, Medium, High, Deck };
struct QualityProfile {
    std::uint32_t samples;
    bool ssao;
    bool bloom;
    bool fog;
    bool smaa;
    // Suggested 3D resolution; zero means native. Window/UI remain native.
    std::uint32_t width;
    std::uint32_t height;
};
ShippingQuality parseQuality(std::string_view name); // throws on unknown names
QualityProfile qualityProfile(ShippingQuality quality);

struct AccessibilitySettings {
    float uiScale = 1.0f; // 1..1.5; HUD layout fits at 1280x720 at maximum
    bool reduceFlashes = false;
    bool highContrast = false;

    bool operator==(const AccessibilitySettings&) const = default;
};
bool validateAccessibility(AccessibilitySettings& settings) noexcept;
// Built-in English/Spanish capstone strings. Format placeholders are identical.
// Unknown keys fall back to the English literal; no dynamically supplied format.
GE_FORMAT_TRANSLATION(2)
const char* capstoneText(std::string_view locale, const char* english) noexcept;
// Every (English, translation) pair for a locale: coverage and format tests.
std::vector<std::pair<std::string_view, std::string_view>>
capstoneTranslations(std::string_view locale);
// Languages the capstone HUD ships: "en", "es".
bool supportedLanguage(std::string_view locale) noexcept;

// M8-04: the one team palette for the HUD and the 3D view. It was chosen, and
// is tested (Machado et al. 2009 simulation), to stay distinct under protan,
// deutan and tritan colour vision; team labels back it up everywhere.
struct Rgb8 {
    std::uint8_t r;
    std::uint8_t g;
    std::uint8_t b;
};
Rgb8 teamColor(std::uint8_t team) noexcept; // 1 attackers, 2 defenders, else neutral

// M8-02/M8-04: the persisted client settings (gefps.cfg). A small canonical
// "key = value" text file; parsing is strict (unknown or duplicate keys,
// out-of-range values and a missing version fail) and transactional (a
// failure leaves the destination untouched). Saving is atomic.
struct ClientSettings {
    std::string language = "en";
    ShippingQuality quality = ShippingQuality::Competitive;
    AccessibilitySettings accessibility;
    float sensitivity = 0.0022f; // radians per mouse count
    bool invertY = false;
    bool toggleCrouch = false; // press to crouch / stand instead of hold
    bool toggleWalk = false;
    // Off unless the player opts in. Aggregate frame timings only, written
    // locally (diagnostics/performance.h); never uploaded by the engine.
    bool telemetryConsent = false;

    bool operator==(const ClientSettings&) const = default;
};
const char* qualityName(ShippingQuality quality) noexcept;
std::string serializeClientSettings(const ClientSettings& settings);
bool parseClientSettings(std::string_view text, ClientSettings& out, std::string* error = nullptr);
// Missing file: returns false with *error = "missing" and leaves `out` alone.
bool loadClientSettings(const std::filesystem::path& path, ClientSettings& out,
                        std::string* error = nullptr);
bool saveClientSettings(const std::filesystem::path& path, const ClientSettings& settings,
                        std::string* error = nullptr);
// $XDG_CONFIG_HOME/GameEngine (~/.config/GameEngine) or %APPDATA%\GameEngine.
std::filesystem::path defaultConfigDirectory();
} // namespace ge::ui
