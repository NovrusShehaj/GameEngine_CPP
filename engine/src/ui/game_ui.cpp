// engine/src/ui/game_ui.cpp
// GameUI over RmlUi (M5-07): documents, HUD, menus, settings, localization.
#include "ui/game_ui.h"

#include "core/input.h"
#include "core/log.h"
#include "render/shader_system.h"
#include "ui/rmlui_render_interface.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Context.h>
#include <RmlUi/Core/ElementDocument.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ge::ui
{
namespace
{

// RmlUi's key identifiers are its own enum; the engine's Key values are stable
// and mostly ASCII-aligned, so the translation is explicit for the special keys
// and a direct cast for printable ones.
Rml::Input::KeyIdentifier toRmlKey(Key key)
{
    switch (key) {
    case Key::Space:
        return Rml::Input::KI_SPACE;
    case Key::Enter:
        return Rml::Input::KI_RETURN;
    case Key::Tab:
        return Rml::Input::KI_TAB;
    case Key::Backspace:
        return Rml::Input::KI_BACK;
    case Key::Escape:
        return Rml::Input::KI_ESCAPE;
    case Key::Delete:
        return Rml::Input::KI_DELETE;
    case Key::Right:
        return Rml::Input::KI_RIGHT;
    case Key::Left:
        return Rml::Input::KI_LEFT;
    case Key::Down:
        return Rml::Input::KI_DOWN;
    case Key::Up:
        return Rml::Input::KI_UP;
    case Key::PageUp:
        return Rml::Input::KI_PRIOR;
    case Key::PageDown:
        return Rml::Input::KI_NEXT;
    case Key::Home:
        return Rml::Input::KI_HOME;
    case Key::End:
        return Rml::Input::KI_END;
    case Key::LeftShift:
        return Rml::Input::KI_LSHIFT;
    case Key::RightShift:
        return Rml::Input::KI_RSHIFT;
    case Key::LeftControl:
        return Rml::Input::KI_LCONTROL;
    case Key::RightControl:
        return Rml::Input::KI_RCONTROL;
    case Key::LeftAlt:
        return Rml::Input::KI_LMENU;
    case Key::RightAlt:
        return Rml::Input::KI_RMENU;
    default:
        break;
    }
    // Printable keys map to their ASCII code, which is what RmlUi expects for
    // A-Z and 0-9.
    const auto code = static_cast<std::uint16_t>(key);
    if (code < 128) {
        return static_cast<Rml::Input::KeyIdentifier>(code);
    }
    return Rml::Input::KI_UNKNOWN;
}

} // namespace

// ---------------------------------------------------------------------------
// Settings validation
// ---------------------------------------------------------------------------
bool validateSettings(GameSettings& settings, std::string* outWarning)
{
    bool valid = true;
    std::ostringstream warnings;

    GraphicsSettings& graphics = settings.graphics;
    // Resolution: clamp to something a GPU can actually allocate.
    if (graphics.resolutionWidth < 320 || graphics.resolutionWidth > 7680) {
        graphics.resolutionWidth = std::clamp(graphics.resolutionWidth, 320u, 7680u);
        valid = false;
        warnings << "resolution width clamped; ";
    }
    if (graphics.resolutionHeight < 200 || graphics.resolutionHeight > 4320) {
        graphics.resolutionHeight = std::clamp(graphics.resolutionHeight, 200u, 4320u);
        valid = false;
        warnings << "resolution height clamped; ";
    }
    // MSAA must be one of the supported sample counts.
    if (graphics.msaaSamples != 0 && graphics.msaaSamples != 2 && graphics.msaaSamples != 4 &&
        graphics.msaaSamples != 8) {
        graphics.msaaSamples = 4;
        valid = false;
        warnings << "unsupported MSAA sample count; ";
    }
    graphics.shadowQuality = std::clamp(graphics.shadowQuality, 0, 3);
    graphics.antiAliasing = std::clamp(graphics.antiAliasing, 0, 2);
    if (!std::isfinite(graphics.renderScale) || graphics.renderScale < 0.25f ||
        graphics.renderScale > 2.0f) {
        graphics.renderScale = std::clamp(std::isfinite(graphics.renderScale)
                                              ? graphics.renderScale
                                              : 1.0f,
                                          0.25f, 2.0f);
        valid = false;
        warnings << "render scale clamped; ";
    }
    if (!std::isfinite(graphics.fieldOfView) || graphics.fieldOfView < 60.0f ||
        graphics.fieldOfView > 120.0f) {
        graphics.fieldOfView = std::clamp(std::isfinite(graphics.fieldOfView)
                                              ? graphics.fieldOfView
                                              : 90.0f,
                                          60.0f, 120.0f);
        valid = false;
        warnings << "field of view clamped; ";
    }

    AudioSettings& audio = settings.audio;
    auto clampVolume = [&warnings, &valid](float& value, const char* name) {
        if (!std::isfinite(value) || value < 0.0f || value > 1.0f) {
            value = std::clamp(std::isfinite(value) ? value : 1.0f, 0.0f, 1.0f);
            valid = false;
            warnings << name << " clamped; ";
        }
    };
    clampVolume(audio.masterVolume, "master volume");
    clampVolume(audio.sfxVolume, "sfx volume");
    clampVolume(audio.musicVolume, "music volume");
    clampVolume(audio.voiceVolume, "voice volume");
    clampVolume(audio.ambientVolume, "ambient volume");
    clampVolume(audio.uiVolume, "ui volume");

    InputSettings& input = settings.input;
    if (!std::isfinite(input.mouseSensitivity) || input.mouseSensitivity < 0.05f ||
        input.mouseSensitivity > 10.0f) {
        input.mouseSensitivity =
            std::clamp(std::isfinite(input.mouseSensitivity) ? input.mouseSensitivity : 1.0f,
                       0.05f, 10.0f);
        valid = false;
        warnings << "mouse sensitivity clamped; ";
    }
    if (!std::isfinite(input.gamepadSensitivity) || input.gamepadSensitivity < 0.05f ||
        input.gamepadSensitivity > 10.0f) {
        input.gamepadSensitivity =
            std::clamp(std::isfinite(input.gamepadSensitivity) ? input.gamepadSensitivity : 1.0f,
                       0.05f, 10.0f);
        valid = false;
        warnings << "gamepad sensitivity clamped; ";
    }
    if (!std::isfinite(input.gamepadDeadzone) || input.gamepadDeadzone < 0.0f ||
        input.gamepadDeadzone > 0.9f) {
        input.gamepadDeadzone =
            std::clamp(std::isfinite(input.gamepadDeadzone) ? input.gamepadDeadzone : 0.18f,
                       0.0f, 0.9f);
        valid = false;
        warnings << "gamepad deadzone clamped; ";
    }

    if (outWarning != nullptr) {
        *outWarning = warnings.str();
    }
    return valid;
}

void applyQualityPreset(GraphicsSettings& graphics, QualityPreset preset)
{
    graphics.preset = preset;
    switch (preset) {
    case QualityPreset::Low:
        graphics.msaaSamples = 0;
        graphics.shadows = false;
        graphics.shadowQuality = 0;
        graphics.ambientOcclusion = false;
        graphics.bloom = false;
        graphics.antiAliasing = 0;
        graphics.renderScale = 0.75f;
        break;
    case QualityPreset::Medium:
        graphics.msaaSamples = 2;
        graphics.shadows = true;
        graphics.shadowQuality = 1;
        graphics.ambientOcclusion = false;
        graphics.bloom = true;
        graphics.antiAliasing = 1;
        graphics.renderScale = 1.0f;
        break;
    case QualityPreset::High:
        graphics.msaaSamples = 4;
        graphics.shadows = true;
        graphics.shadowQuality = 2;
        graphics.ambientOcclusion = true;
        graphics.bloom = true;
        graphics.antiAliasing = 1;
        graphics.renderScale = 1.0f;
        break;
    case QualityPreset::Ultra:
        graphics.msaaSamples = 8;
        graphics.shadows = true;
        graphics.shadowQuality = 3;
        graphics.ambientOcclusion = true;
        graphics.bloom = true;
        graphics.antiAliasing = 2;
        graphics.renderScale = 1.0f;
        break;
    case QualityPreset::Count:
    default:
        break;
    }
}

// ---------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------
struct GameUI::Impl {
    Rml::Context* context = nullptr;
    std::unique_ptr<RmlRenderInterface> renderInterface;
    std::map<std::string, Rml::ElementDocument*> documents;
};

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------
GameUI::GameUI(rhi::IDevice& device, const GameUiConfig& config)
    : m_config(config), m_impl(std::make_unique<Impl>())
{
    m_config.width = std::max(m_config.width, 1u);
    m_config.height = std::max(m_config.height, 1u);

    // RmlUi needs a render interface before a context can be created. The
    // ShaderSystem is created here because the UI owns its own pipeline.
    static render::ShaderSystem* sharedShaders = nullptr;
    if (sharedShaders == nullptr) {
        sharedShaders = new render::ShaderSystem(device);
    }
    m_impl->renderInterface =
        std::make_unique<RmlRenderInterface>(device, *sharedShaders);
    m_impl->renderInterface->setViewport(m_config.width, m_config.height);

    m_impl->context = Rml::CreateContext(
        "game", Rml::Vector2i(static_cast<int>(m_config.width),
                                static_cast<int>(m_config.height)),
        m_impl->renderInterface.get());
    if (m_impl->context == nullptr) {
        m_lastError = "RmlUi failed to create a context";
        GE_LOG_ERROR("GameUI: " << m_lastError);
        return;
    }

    // Fonts. A missing font is a warning, not a failure: RmlUi falls back to its
    // built-in face, and a game with no fonts is still playable.
    for (const std::string& fontFile : m_config.fontFiles) {
        const std::string path = resolvePath(fontFile);
        if (!Rml::LoadFontFace(path)) {
            GE_LOG_WARN("GameUI: could not load font '" << path << "'");
        }
    }

    m_localization.setLocale(m_config.language);
    m_settings.language = m_config.language;
}

GameUI::~GameUI()
{
    if (m_impl && m_impl->context != nullptr) {
        Rml::RemoveContext("game");
        m_impl->context = nullptr;
    }
}

std::string GameUI::resolvePath(std::string_view name) const
{
    if (m_config.documentRoot.empty()) {
        return std::string(name);
    }
    return (std::filesystem::path(m_config.documentRoot) / std::string(name)).string();
}

// ---------------------------------------------------------------------------
// Documents
// ---------------------------------------------------------------------------
bool GameUI::loadDocumentInternal(std::string_view name, bool show)
{
    if (m_impl->context == nullptr) {
        m_lastError = "no RmlUi context";
        return false;
    }
    const std::string key(name);
    const auto existing = m_impl->documents.find(key);
    if (existing != m_impl->documents.end()) {
        if (show) {
            existing->second->Show();
        }
        m_documents[key] = show;
        return true;
    }

    const std::string path = resolvePath(name);
    Rml::ElementDocument* document = m_impl->context->LoadDocument(path);
    if (document == nullptr) {
        m_lastError = "could not load document '" + path + "'";
        GE_LOG_ERROR("GameUI: " << m_lastError);
        return false;
    }
    if (show) {
        document->Show();
    }
    m_impl->documents[key] = document;
    m_documents[key] = show;
    return true;
}

bool GameUI::loadDocument(std::string_view name)
{
    // A HUD is shown on load; a menu is loaded hidden and shown on demand.
    const bool isHud = name.find("hud") != std::string_view::npos;
    return loadDocumentInternal(name, isHud);
}

bool GameUI::hasDocument(std::string_view name) const
{
    return m_documents.find(std::string(name)) != m_documents.end();
}

void GameUI::showDocument(std::string_view name)
{
    const auto it = m_impl->documents.find(std::string(name));
    if (it != m_impl->documents.end()) {
        it->second->Show();
        m_documents[std::string(name)] = true;
    }
}

void GameUI::hideDocument(std::string_view name)
{
    const auto it = m_impl->documents.find(std::string(name));
    if (it != m_impl->documents.end()) {
        it->second->Hide();
        m_documents[std::string(name)] = false;
    }
}

bool GameUI::isDocumentVisible(std::string_view name) const
{
    const auto it = m_documents.find(std::string(name));
    return it != m_documents.end() && it->second;
}

// ---------------------------------------------------------------------------
// HUD
// ---------------------------------------------------------------------------
void GameUI::refreshHud()
{
    // A HUD document binds to these values through RmlUi data bindings. The
    // binding is declared in the document; this only has to keep the model
    // current, which is what makes gameplay code write plain floats.
    if (m_hud.subtitleTime > 0.0f) {
        m_hud.subtitleTime = std::max(0.0f, m_hud.subtitleTime);
    } else {
        m_hud.subtitle.clear();
    }
    if (m_hud.hitMarkerTime > 0.0f) {
        m_hud.hitMarkerTime = std::max(0.0f, m_hud.hitMarkerTime);
    }
    if (m_hud.damageIndicatorTime > 0.0f) {
        m_hud.damageIndicatorTime = std::max(0.0f, m_hud.damageIndicatorTime);
    }
}

// ---------------------------------------------------------------------------
// Menus
// ---------------------------------------------------------------------------
void GameUI::openMenu(MenuScreen screen)
{
    if (screen == m_menu) {
        return;
    }
    m_menu = screen;
    m_actions.menuStateChanged = true;
}

void GameUI::closeMenu()
{
    if (m_menu == MenuScreen::None) {
        return;
    }
    m_menu = MenuScreen::None;
    m_actions.menuStateChanged = true;
}

UiActions GameUI::consumeActions()
{
    const UiActions actions = m_actions;
    m_actions = UiActions{};
    return actions;
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------
void GameUI::applySettings(const GameSettings& settings)
{
    m_settings = settings;
    if (m_settings.language != m_localization.locale()) {
        setLanguage(m_settings.language);
        m_actions.languageChanged = true;
    }
    m_actions.settingsChanged = true;
}

void GameUI::setLanguage(std::string language)
{
    if (language.empty()) {
        return;
    }
    m_settings.language = language;
    m_localization.setLocale(std::move(language));
}

bool GameUI::loadLocalization(std::string_view text, std::string* outError)
{
    return m_localization.parse(text, outError);
}

std::string GameUI::serializeSettings() const
{
    std::ostringstream out;
    out << "# GameEngine settings\n";
    out << "graphics.preset = " << static_cast<int>(m_settings.graphics.preset) << '\n';
    out << "graphics.width = " << m_settings.graphics.resolutionWidth << '\n';
    out << "graphics.height = " << m_settings.graphics.resolutionHeight << '\n';
    out << "graphics.fullscreen = " << (m_settings.graphics.fullscreen ? 1 : 0) << '\n';
    out << "graphics.vsync = " << (m_settings.graphics.vsync ? 1 : 0) << '\n';
    out << "graphics.frameRateLimit = " << m_settings.graphics.frameRateLimit << '\n';
    out << "graphics.msaa = " << m_settings.graphics.msaaSamples << '\n';
    out << "graphics.shadows = " << (m_settings.graphics.shadows ? 1 : 0) << '\n';
    out << "graphics.shadowQuality = " << m_settings.graphics.shadowQuality << '\n';
    out << "graphics.ao = " << (m_settings.graphics.ambientOcclusion ? 1 : 0) << '\n';
    out << "graphics.bloom = " << (m_settings.graphics.bloom ? 1 : 0) << '\n';
    out << "graphics.aa = " << m_settings.graphics.antiAliasing << '\n';
    out << "graphics.renderScale = " << m_settings.graphics.renderScale << '\n';
    out << "graphics.fov = " << m_settings.graphics.fieldOfView << '\n';
    out << "audio.master = " << m_settings.audio.masterVolume << '\n';
    out << "audio.sfx = " << m_settings.audio.sfxVolume << '\n';
    out << "audio.music = " << m_settings.audio.musicVolume << '\n';
    out << "audio.voice = " << m_settings.audio.voiceVolume << '\n';
    out << "audio.ambient = " << m_settings.audio.ambientVolume << '\n';
    out << "audio.ui = " << m_settings.audio.uiVolume << '\n';
    out << "audio.subtitles = " << (m_settings.audio.subtitles ? 1 : 0) << '\n';
    out << "input.mouseSensitivity = " << m_settings.input.mouseSensitivity << '\n';
    out << "input.invertLookY = " << (m_settings.input.invertLookY ? 1 : 0) << '\n';
    out << "input.gamepadSensitivity = " << m_settings.input.gamepadSensitivity << '\n';
    out << "input.gamepadDeadzone = " << m_settings.input.gamepadDeadzone << '\n';
    out << "input.toggleCrouch = " << (m_settings.input.toggleCrouch ? 1 : 0) << '\n';
    out << "input.toggleSprint = " << (m_settings.input.toggleSprint ? 1 : 0) << '\n';
    out << "language = " << m_settings.language << '\n';
    for (const auto& [action, source] : m_settings.input.bindings) {
        out << "binding." << action << " = " << source << '\n';
    }
    return out.str();
}

bool GameUI::deserializeSettings(std::string_view text, std::string* outError)
{
    std::istringstream in{std::string(text)};
    std::string line;
    std::size_t lineNumber = 0;
    GameSettings parsed = m_settings;

    auto parseFloat = [](const std::string& value, float& out) {
        try {
            out = std::stof(value);
            return true;
        } catch (...) {
            return false;
        }
    };
    auto parseInt = [](const std::string& value, int& out) {
        try {
            out = std::stoi(value);
            return true;
        } catch (...) {
            return false;
        }
    };

    while (std::getline(in, line)) {
        ++lineNumber;
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const std::size_t equals = line.find('=');
        if (equals == std::string::npos) {
            if (outError != nullptr) {
                *outError = "missing '=' at line " + std::to_string(lineNumber);
            }
            return false;
        }
        std::string key = line.substr(0, equals);
        std::string value = line.substr(equals + 1);
        // Trim.
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) {
            key.pop_back();
        }
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) {
            value.erase(value.begin());
        }

        int intValue = 0;
        float floatValue = 0.0f;
        if (key == "graphics.preset") {
            if (!parseInt(value, intValue)) {
                continue;
            }
            parsed.graphics.preset = static_cast<QualityPreset>(
                std::clamp(intValue, 0, static_cast<int>(QualityPreset::Count) - 1));
        } else if (key == "graphics.width") {
            if (parseInt(value, intValue)) {
                parsed.graphics.resolutionWidth = static_cast<std::uint32_t>(std::max(intValue, 1));
            }
        } else if (key == "graphics.height") {
            if (parseInt(value, intValue)) {
                parsed.graphics.resolutionHeight = static_cast<std::uint32_t>(std::max(intValue, 1));
            }
        } else if (key == "graphics.fullscreen") {
            parsed.graphics.fullscreen = value == "1";
        } else if (key == "graphics.vsync") {
            parsed.graphics.vsync = value == "1";
        } else if (key == "graphics.frameRateLimit") {
            if (parseInt(value, intValue)) {
                parsed.graphics.frameRateLimit = static_cast<std::uint32_t>(std::max(intValue, 0));
            }
        } else if (key == "graphics.msaa") {
            if (parseInt(value, intValue)) {
                parsed.graphics.msaaSamples = intValue;
            }
        } else if (key == "graphics.shadows") {
            parsed.graphics.shadows = value == "1";
        } else if (key == "graphics.shadowQuality") {
            if (parseInt(value, intValue)) {
                parsed.graphics.shadowQuality = intValue;
            }
        } else if (key == "graphics.ao") {
            parsed.graphics.ambientOcclusion = value == "1";
        } else if (key == "graphics.bloom") {
            parsed.graphics.bloom = value == "1";
        } else if (key == "graphics.aa") {
            if (parseInt(value, intValue)) {
                parsed.graphics.antiAliasing = intValue;
            }
        } else if (key == "graphics.renderScale") {
            if (parseFloat(value, floatValue)) {
                parsed.graphics.renderScale = floatValue;
            }
        } else if (key == "graphics.fov") {
            if (parseFloat(value, floatValue)) {
                parsed.graphics.fieldOfView = floatValue;
            }
        } else if (key == "audio.master") {
            if (parseFloat(value, floatValue)) {
                parsed.audio.masterVolume = floatValue;
            }
        } else if (key == "audio.sfx") {
            if (parseFloat(value, floatValue)) {
                parsed.audio.sfxVolume = floatValue;
            }
        } else if (key == "audio.music") {
            if (parseFloat(value, floatValue)) {
                parsed.audio.musicVolume = floatValue;
            }
        } else if (key == "audio.voice") {
            if (parseFloat(value, floatValue)) {
                parsed.audio.voiceVolume = floatValue;
            }
        } else if (key == "audio.ambient") {
            if (parseFloat(value, floatValue)) {
                parsed.audio.ambientVolume = floatValue;
            }
        } else if (key == "audio.ui") {
            if (parseFloat(value, floatValue)) {
                parsed.audio.uiVolume = floatValue;
            }
        } else if (key == "audio.subtitles") {
            parsed.audio.subtitles = value == "1";
        } else if (key == "input.mouseSensitivity") {
            if (parseFloat(value, floatValue)) {
                parsed.input.mouseSensitivity = floatValue;
            }
        } else if (key == "input.invertLookY") {
            parsed.input.invertLookY = value == "1";
        } else if (key == "input.gamepadSensitivity") {
            if (parseFloat(value, floatValue)) {
                parsed.input.gamepadSensitivity = floatValue;
            }
        } else if (key == "input.gamepadDeadzone") {
            if (parseFloat(value, floatValue)) {
                parsed.input.gamepadDeadzone = floatValue;
            }
        } else if (key == "input.toggleCrouch") {
            parsed.input.toggleCrouch = value == "1";
        } else if (key == "input.toggleSprint") {
            parsed.input.toggleSprint = value == "1";
        } else if (key == "language") {
            parsed.language = value;
        } else if (key.rfind("binding.", 0) == 0) {
            parsed.input.bindings[key.substr(8)] = value;
        }
        // Unknown keys are ignored, so a newer settings file still loads in an
        // older build rather than failing outright.
    }

    validateSettings(parsed);
    applySettings(parsed);
    return true;
}

// ---------------------------------------------------------------------------
// Frame
// ---------------------------------------------------------------------------
void GameUI::update(Input& input, float deltaSeconds)
{
    (void)deltaSeconds;
    if (m_impl->context == nullptr) {
        return;
    }

    // Route input. A menu takes every key; a HUD takes none, so gameplay keeps
    // the mouse.
    if (isMenuOpen()) {
        for (std::size_t i = 0; i < Input::kKeyCount; ++i) {
            const auto key = static_cast<Key>(i);
            if (input.wasKeyPressed(key)) {
                m_impl->context->ProcessKeyDown(toRmlKey(key), 0);
            }
            if (input.wasKeyReleased(key)) {
                m_impl->context->ProcessKeyUp(toRmlKey(key), 0);
            }
        }
        const std::string& text = input.textInput();
        if (!text.empty()) {
            m_impl->context->ProcessTextInput(Rml::String(text.c_str()));
        }
        const auto [mouseX, mouseY] = input.mousePosition();
        m_impl->context->ProcessMouseMove(static_cast<int>(mouseX), static_cast<int>(mouseY), 0);
        if (input.wasMouseButtonPressed(MouseButton::Left)) {
            m_impl->context->ProcessMouseButtonDown(0, 0);
        }
        if (input.wasMouseButtonReleased(MouseButton::Left)) {
            m_impl->context->ProcessMouseButtonUp(0, 0);
        }
        const auto [scrollX, scrollY] = input.scrollDelta();
        if (scrollY != 0.0) {
            m_impl->context->ProcessMouseWheel(static_cast<float>(-scrollY), 0);
        }
        (void)scrollX;
    }

    m_impl->context->Update();
    refreshHud();
}

void GameUI::render(rhi::ICommandList& cmd, std::uint32_t viewportWidth,
                    std::uint32_t viewportHeight)
{
    if (m_impl->context == nullptr || m_impl->renderInterface == nullptr) {
        return;
    }
    setViewport(viewportWidth, viewportHeight);
    m_impl->renderInterface->beginFrame(cmd);
    m_impl->context->Render();
    m_drawCalls = m_impl->renderInterface->drawCallCount();
    m_impl->renderInterface->endFrame();
}

void GameUI::setViewport(std::uint32_t width, std::uint32_t height)
{
    if (width == 0 || height == 0) {
        return;
    }
    if (m_impl->context != nullptr) {
        m_impl->context->SetDimensions(
            Rml::Vector2i(static_cast<int>(width), static_cast<int>(height)));
    }
    if (m_impl->renderInterface) {
        m_impl->renderInterface->setViewport(width, height);
    }
}

} // namespace ge::ui
