// engine/src/ui/shipping_settings.cpp
// M8-03 quality profiles, M8-04 accessibility, localization and palette,
// and the persisted client settings (M8-02 consent lives there too).
#include "ui/shipping_settings.h"

#include "core/atomic_file.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <set>
#include <stdexcept>

namespace ge::ui
{

ShippingQuality parseQuality(std::string_view name)
{
    if (name == "competitive") {
        return ShippingQuality::Competitive;
    }
    if (name == "low") {
        return ShippingQuality::Low;
    }
    if (name == "medium") {
        return ShippingQuality::Medium;
    }
    if (name == "high") {
        return ShippingQuality::High;
    }
    if (name == "deck") {
        return ShippingQuality::Deck;
    }
    throw std::invalid_argument("unknown graphics quality preset");
}

const char* qualityName(ShippingQuality quality) noexcept
{
    switch (quality) {
    case ShippingQuality::Competitive:
        return "competitive";
    case ShippingQuality::Low:
        return "low";
    case ShippingQuality::Medium:
        return "medium";
    case ShippingQuality::High:
        return "high";
    case ShippingQuality::Deck:
        return "deck";
    }
    return "competitive";
}

QualityProfile qualityProfile(ShippingQuality q)
{
    switch (q) {
    case ShippingQuality::Competitive:
        return {1, false, false, false, false, 0, 0};
    case ShippingQuality::Low:
        return {1, false, false, false, true, 0, 0};
    case ShippingQuality::Medium:
        return {2, true, false, true, true, 0, 0};
    case ShippingQuality::High:
        return {4, true, true, true, true, 0, 0};
    case ShippingQuality::Deck:
        return {1, false, false, false, true, 1280, 800};
    }
    throw std::invalid_argument("invalid graphics quality preset");
}

bool validateAccessibility(AccessibilitySettings& s) noexcept
{
    const float before = s.uiScale;
    s.uiScale = std::isfinite(before) ? std::clamp(before, 1.0f, 1.5f) : 1.0f;
    return s.uiScale == before;
}

// --- Localization -------------------------------------------------------------

namespace
{

struct Entry {
    const char* en;
    const char* es;
};

// UTF-8. The HUD font covers Latin-1, which Spanish needs (á é í ó ú ñ ¿ ¡).
constexpr Entry kSpanish[] = {
    {"Connecting...", "Conectando..."},
    {"BUY TIME", "COMPRAS"},
    {"WARMUP", "CALENTAMIENTO"},
    {"BOMB PLANTED", "BOMBA ACTIVADA"},
    {"ROUND OVER", "FIN DE RONDA"},
    {"MATCH OVER", "FIN DE PARTIDA"},
    {"Round %d", "Ronda %d"},
    {"reloading", "recargando"},
    {"You are dead - spectating teammates (click to switch)",
     "Has muerto: observas a tu equipo (clic para cambiar)"},
    {"Player", "Jugador"},
    {"K", "B"},
    {"D", "M"},
    {"Attackers", "Atacantes"},
    {"Defenders", "Defensores"},
    {"Bot", "Bot"},
    {"  (you)", "  (tú)"},
    {"  [dead]", "  [muerto]"},
    {"Buy", "Comprar"},
    {"Money: $%d", "Dinero: $%d"},
    {"Rifle", "Fusil"},
    {"SMG", "Subfusil"},
    {"Shotgun", "Escopeta"},
    {"Pistol", "Pistola"},
    {"Armor", "Armadura"},
    {"B or Escape to close", "B o Escape para cerrar"},
    {"PAUSED", "PAUSA"},
    {"PLAYING", "REPRODUCIENDO"},
    {"SPECTATING  [Click] next player  [V] first/third person  [F] free camera (WASD)",
     "OBSERVANDO  [Clic] siguiente  [V] primera/tercera persona  [F] cámara libre (WASD)"},
    {"World", "Mundo"},
    {", headshot", ", a la cabeza"},
    {"elimination", "eliminación"},
    {"time", "tiempo"},
    {"the bomb", "la bomba"},
    {"defuse", "desactivación"},
    {" win the round (", " ganan la ronda ("},
    {"Bomb planted", "Bomba activada"},
    {"Bomb defused", "Bomba desactivada"},
    {" win the match", " ganan la partida"},
    {"Bought ", "Comprado: "},
    {"Disconnected: ", "Desconectado: "},
    {"Disconnected", "Desconectado"},
    {"Connecting to ", "Conectando a "},
    {"Joining...", "Entrando..."},
    {"Free camera", "Cámara libre"},
    {"Following %s %u%s", "Siguiendo a %s %u%s"},
    {"Paused (Escape to resume)", "Pausa (Escape para continuar)"},
    {"%s  %.2fx  %s   [Space] pause  [<- ->] seek 5 s  [Up/Down] speed  [Click] next player  "
     "[V] first/third person  [F] free camera",
     "%s  %.2fx  %s   [Espacio] pausa  [<- ->] saltar 5 s  [Arriba/Abajo] velocidad  [Clic] "
     "siguiente  [V] vista  [F] cámara libre"},
    // Settings menu (M8-04).
    {"Settings", "Ajustes"},
    {"Language", "Idioma"},
    {"Interface scale", "Tamaño de la interfaz"},
    {"Reduce flashes", "Reducir destellos"},
    {"High-contrast HUD", "HUD de alto contraste"},
    {"Mouse sensitivity", "Sensibilidad del ratón"},
    {"Invert mouse Y", "Invertir eje Y del ratón"},
    {"Toggle crouch (press instead of hold)", "Agacharse al pulsar (sin mantener)"},
    {"Toggle walk (press instead of hold)", "Caminar al pulsar (sin mantener)"},
    {"Graphics quality (applies on restart)", "Calidad gráfica (al reiniciar)"},
    {"Share performance statistics (stored on this computer only)",
     "Compartir estadísticas de rendimiento (solo en este equipo)"},
    {"Controls", "Controles"},
    {"Rebind", "Cambiar"},
    {"Press a key or mouse button (Escape cancels)",
     "Pulsa una tecla o botón del ratón (Escape cancela)"},
    {"unbound", "sin asignar"},
    {"Reset controls", "Restablecer controles"},
    {"Resume", "Continuar"},
    {"Quit", "Salir"},
    {"Settings could not be saved: %s", "No se pudieron guardar los ajustes: %s"},
    {"Move forward", "Avanzar"},
    {"Move back", "Retroceder"},
    {"Move left", "Izquierda"},
    {"Move right", "Derecha"},
    {"Fire", "Disparar"},
    {"Jump", "Saltar"},
    {"Crouch", "Agacharse"},
    {"Walk", "Caminar"},
    {"Reload", "Recargar"},
    {"Use / plant / defuse", "Usar / colocar / desactivar"},
    {"Primary weapon", "Arma principal"},
    {"Secondary weapon", "Arma secundaria"},
    {"Buy menu", "Menú de compra"},
    {"Scoreboard", "Marcador"},
    {"Net graph", "Gráfico de red"},
    {"Competitive", "Competitivo"},
    {"Low", "Baja"},
    {"Medium", "Media"},
    {"High", "Alta"},
    {"Handheld (1280x800)", "Portátil (1280x800)"},
    {" (%d hp)", " (%d PV)"},
};

} // namespace

const char* capstoneText(std::string_view locale, const char* english) noexcept
{
    if (locale != "es") {
        return english;
    }
    for (const Entry& e : kSpanish) {
        if (std::string_view(english) == e.en) {
            return e.es;
        }
    }
    return english;
}

std::vector<std::pair<std::string_view, std::string_view>>
capstoneTranslations(std::string_view locale)
{
    std::vector<std::pair<std::string_view, std::string_view>> out;
    if (locale == "es") {
        for (const Entry& e : kSpanish) {
            out.emplace_back(e.en, e.es);
        }
    }
    return out;
}

bool supportedLanguage(std::string_view locale) noexcept
{
    return locale == "en" || locale == "es";
}

// --- Palette ------------------------------------------------------------------

Rgb8 teamColor(std::uint8_t team) noexcept
{
    switch (team) {
    case 1:
        return {235, 140, 50}; // attackers: orange
    case 2:
        return {80, 150, 245}; // defenders: blue
    default:
        return {200, 200, 200};
    }
}

// --- Client settings ------------------------------------------------------------

namespace
{

constexpr std::size_t kMaxSettingsBytes = std::size_t{64} * 1024;

std::string_view trim(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

bool parseBool(std::string_view v, bool& out)
{
    if (v == "true") {
        out = true;
        return true;
    }
    if (v == "false") {
        out = false;
        return true;
    }
    return false;
}

bool parseFloat(std::string_view v, float& out)
{
    float value = 0.0f;
    const auto [end, ec] = std::from_chars(v.data(), v.data() + v.size(), value);
    if (ec != std::errc{} || end != v.data() + v.size() || !std::isfinite(value)) {
        return false;
    }
    out = value;
    return true;
}

std::string floatText(float v)
{
    std::array<char, 32> buffer{};
    const auto [end, ec] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), v);
    return ec == std::errc{} ? std::string(buffer.data(), end) : std::string("0");
}

const char* boolText(bool v)
{
    return v ? "true" : "false";
}

} // namespace

std::string serializeClientSettings(const ClientSettings& s)
{
    std::string out = "# GameEngine client settings (gefps). Edited by the settings menu.\n";
    out += "version = 1\n";
    out += "language = " + s.language + "\n";
    out += std::string("quality = ") + qualityName(s.quality) + "\n";
    out += "ui_scale = " + floatText(s.accessibility.uiScale) + "\n";
    out += std::string("reduce_flashes = ") + boolText(s.accessibility.reduceFlashes) + "\n";
    out += std::string("high_contrast = ") + boolText(s.accessibility.highContrast) + "\n";
    out += "sensitivity = " + floatText(s.sensitivity) + "\n";
    out += std::string("invert_y = ") + boolText(s.invertY) + "\n";
    out += std::string("toggle_crouch = ") + boolText(s.toggleCrouch) + "\n";
    out += std::string("toggle_walk = ") + boolText(s.toggleWalk) + "\n";
    out += std::string("telemetry_consent = ") + boolText(s.telemetryConsent) + "\n";
    return out;
}

bool parseClientSettings(std::string_view text, ClientSettings& out, std::string* error)
{
    auto fail = [&](std::size_t line, const std::string& why) {
        if (error != nullptr) {
            *error = line == 0 ? why : "line " + std::to_string(line) + ": " + why;
        }
        return false;
    };
    if (text.size() > kMaxSettingsBytes) {
        return fail(0, "settings exceed 64 KiB");
    }
    ClientSettings staged; // defaults for anything absent
    std::set<std::string, std::less<>> seen;
    std::size_t lineNumber = 0;
    while (!text.empty()) {
        const std::size_t newline = text.find('\n');
        const std::string_view raw = text.substr(0, newline);
        text = newline == std::string_view::npos ? std::string_view{} : text.substr(newline + 1);
        ++lineNumber;
        const std::string_view line = trim(raw);
        if (line.empty() || line.front() == '#') {
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            return fail(lineNumber, "expected key = value");
        }
        const std::string_view key = trim(line.substr(0, eq));
        const std::string_view value = trim(line.substr(eq + 1));
        if (!seen.insert(std::string(key)).second) {
            return fail(lineNumber, "duplicate key '" + std::string(key) + "'");
        }
        bool ok = true;
        if (key == "version") {
            ok = value == "1";
        } else if (key == "language") {
            ok = supportedLanguage(value);
            staged.language = std::string(value);
        } else if (key == "quality") {
            try {
                staged.quality = parseQuality(value);
            } catch (const std::invalid_argument&) {
                ok = false;
            }
        } else if (key == "ui_scale") {
            ok = parseFloat(value, staged.accessibility.uiScale) &&
                 validateAccessibility(staged.accessibility);
        } else if (key == "reduce_flashes") {
            ok = parseBool(value, staged.accessibility.reduceFlashes);
        } else if (key == "high_contrast") {
            ok = parseBool(value, staged.accessibility.highContrast);
        } else if (key == "sensitivity") {
            ok = parseFloat(value, staged.sensitivity) && staged.sensitivity >= 0.0001f &&
                 staged.sensitivity <= 0.05f;
        } else if (key == "invert_y") {
            ok = parseBool(value, staged.invertY);
        } else if (key == "toggle_crouch") {
            ok = parseBool(value, staged.toggleCrouch);
        } else if (key == "toggle_walk") {
            ok = parseBool(value, staged.toggleWalk);
        } else if (key == "telemetry_consent") {
            ok = parseBool(value, staged.telemetryConsent);
        } else {
            return fail(lineNumber, "unknown key '" + std::string(key).substr(0, 64) + "'");
        }
        if (!ok) {
            return fail(lineNumber, "invalid value for '" + std::string(key) + "'");
        }
    }
    if (seen.count("version") == 0) {
        return fail(0, "missing 'version = 1'");
    }
    out = std::move(staged);
    return true;
}

bool loadClientSettings(const std::filesystem::path& path, ClientSettings& out, std::string* error)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        if (error != nullptr) {
            *error = "missing";
        }
        return false;
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > kMaxSettingsBytes) {
        if (error != nullptr) {
            *error = ec ? "cannot read settings" : "settings exceed 64 KiB";
        }
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    std::string text(static_cast<std::size_t>(size), '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (!in && !in.eof()) {
        if (error != nullptr) {
            *error = "cannot read settings";
        }
        return false;
    }
    text.resize(static_cast<std::size_t>(in.gcount()));
    return parseClientSettings(text, out, error);
}

bool saveClientSettings(const std::filesystem::path& path, const ClientSettings& settings,
                        std::string* error)
{
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    return writeFileAtomically(path, serializeClientSettings(settings), error);
}

std::filesystem::path defaultConfigDirectory()
{
#if defined(_WIN32)
    // _dupenv_s, not getenv: MSVC deprecates getenv (C4996, an error with /WX).
    char* appData = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&appData, &length, "APPDATA") == 0 && appData != nullptr) {
        const std::filesystem::path base(appData);
        std::free(appData);
        if (!base.empty()) {
            return base / "GameEngine";
        }
    }
#else
    if (const char* config = std::getenv("XDG_CONFIG_HOME");
        config != nullptr && config[0] == '/') {
        return std::filesystem::path(config) / "GameEngine";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] == '/') {
        return std::filesystem::path(home) / ".config" / "GameEngine";
    }
#endif
    return std::filesystem::temp_directory_path() / "GameEngine-config";
}

} // namespace ge::ui
