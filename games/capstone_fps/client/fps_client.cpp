// games/capstone_fps/client/fps_client.cpp
#include "fps_client.h"

#include "core/atomic_file.h"
#include "core/log.h"
#include "physics/physics_world.h"
#include "render/screenshot.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <numbers>
#include <sstream>
#include <utility>

namespace capstone
{
namespace
{

constexpr float kMaxPitch = 1.55f;

ge::Application::Config windowConfig(const ClientOptions& o)
{
    ge::Application::Config c;
    c.title = o.mode == ClientMode::Demo ? "gefps - replay" : "gefps - Capstone A";
    c.width = o.width;
    c.height = o.height;
    // A benchmark measures what the GPU can do, not the display's refresh.
    // Every automated run is unthrottled too: with a swap interval of 1,
    // Mesa's Wayland EGL waits for a frame callback that a compositor never
    // sends to a window it is not presenting (another workspace), and the
    // swap blocks forever.
    const bool automated =
        o.benchmarkSeconds > 0.0 || o.frames > 0 || o.timeout > 0.0 || !o.screenshot.empty();
    c.vsync = o.vsync && !automated;
    c.fixedStep = 1.0 / 128.0;
    return c;
}

ge::InputDeviceState devices(const ge::Input& input)
{
    ge::InputDeviceState d;
    for (std::size_t i = 0; i < ge::Input::kKeyCount; ++i) {
        d.keys[i] = input.isKeyDown(static_cast<ge::Key>(i));
    }
    for (std::size_t i = 0; i < ge::Input::kMouseButtonCount; ++i) {
        d.mouseButtons[i] = input.isMouseButtonDown(static_cast<ge::MouseButton>(i));
    }
    const auto [dx, dy] = input.isCursorCaptured() ? input.rawMouseDelta() : input.mouseDelta();
    d.mouseDeltaX = dx;
    d.mouseDeltaY = dy;
    return d;
}

std::string name(std::uint32_t id, bool bot)
{
    return std::string(bot ? "Bot " : "Player ") + std::to_string(id);
}

float eyeHeightFor(float crouch)
{
    static const ge::physics::CharacterConfig c = ge::gameplay::fpsCharacterConfig();
    return c.standingEyeHeight + (c.crouchedEyeHeight - c.standingEyeHeight) * crouch;
}

std::string eventText(const ge::gameplay::MatchEvent& e)
{
    using Kind = ge::gameplay::MatchEvent::Kind;
    switch (e.kind) {
    case Kind::Kill:
        return "kill " + std::to_string(e.a) + ' ' + std::to_string(e.b) + ' ' +
               ge::gameplay::fpsWeapon(static_cast<ge::gameplay::WeaponId>(e.value)).name + ' ' +
               std::to_string(e.detail);
    case Kind::Plant:
        return "plant " + std::to_string(e.a);
    case Kind::Defuse:
        return "defuse " + std::to_string(e.a);
    case Kind::Detonate:
        return "detonate";
    case Kind::RoundEnd:
        return "round " + std::to_string(e.a) + ' ' + std::to_string(e.detail) + ' ' +
               std::to_string(e.value);
    case Kind::MatchEnd:
        return "match " + std::to_string(e.a);
    default:
        return {};
    }
}

} // namespace

FpsApp::FpsApp(ClientOptions options)
    : Application(windowConfig(options)), m_options(std::move(options)),
      m_start(std::chrono::steady_clock::now())
{
    m_content = std::make_unique<Content>(m_options.content);
    m_view = std::make_unique<FpsView>(
        rhiDevice(), jobSystem(), *m_content, m_options.settings.quality,
        std::max(window().framebufferWidth(), 1u), std::max(window().framebufferHeight(), 1u));
    if (m_options.renderWidth != 0) {
        m_view->setRenderSize(m_options.renderWidth, m_options.renderHeight);
    }
    m_hud = std::make_unique<FpsHud>(rhiDevice(), m_view->renderer().shaders(), &window());

    // M5-03 input: the default shooter mapping, with E kept for "use" and the
    // two weapon slots on 1 and 2.
    m_input = ge::makeDefaultShooterMapping();
    m_input.unbindAction("WeaponNext");
    m_input.unbindAction("WeaponPrev");
    m_input.bindAction("Buy", {ge::InputSource::key(ge::Key::B)});
    m_input.bindAction("NetGraph", {ge::InputSource::key(ge::Key::F3)});
    m_input.bindAction("FreeCamera", {ge::InputSource::key(ge::Key::F)});
    m_input.bindAction("NextTarget", {ge::InputSource::mouse(ge::MouseButton::Left)}, "Spectate");
    m_input.bindAction("PrevTarget", {ge::InputSource::mouse(ge::MouseButton::Right)}, "Spectate");
    m_defaultInput = m_input;
    loadBindings();
    applySettings();

    if (m_options.mode == ClientMode::Demo) {
        m_demo = std::make_unique<ge::net::DemoPlayer>(m_options.demo, m_content->loader());
        loadMap(m_demo->header().mapPath);
        m_input.pushContext("Spectate");
    } else {
        ge::net::ClientConfig cfg;
        cfg.credentials = m_options.credentials;
        cfg.loadMap = m_content->loader();
        m_client = std::make_unique<ge::net::NetworkClient>(
            ge::net::makeEnetTransport("0.0.0.0", 0), std::move(cfg));
        if (!m_client->connect(m_options.host, m_options.port)) {
            throw std::runtime_error("cannot resolve " + m_options.host);
        }
        if (m_options.autoplay) {
            m_bot = std::make_unique<ge::net::ClientBot>(0xF95u + m_options.credentials.account);
        }
        if (m_options.mode == ClientMode::Spectate) {
            m_input.pushContext("Spectate");
        }
    }
    m_menu = m_options.openSettings && m_options.mode != ClientMode::Demo && !m_options.autoplay;
    input().requestCursorCapture(m_options.mode == ClientMode::Play && !m_options.autoplay &&
                                 !m_menu);
}

FpsApp::~FpsApp()
{
    const std::filesystem::path telemetry = telemetryPath();
    if (m_telemetry.consent() && !telemetry.empty()) {
        try {
            std::error_code ec;
            std::filesystem::create_directories(telemetry.parent_path(), ec);
            m_telemetry.write(telemetry);
        } catch (const std::exception& e) {
            std::fprintf(stderr, "telemetry: %s\n", e.what());
        }
    }
    m_hud.reset();
    m_view.reset();
}

// --- Settings (M8-02 consent, M8-04 accessibility and controls) -----------------

std::filesystem::path FpsApp::telemetryPath() const
{
    if (!m_options.telemetryFile.empty()) {
        return m_options.telemetryFile;
    }
    if (m_options.settingsDirectory.empty()) {
        return {};
    }
    return m_options.settingsDirectory / "telemetry" / "gefps-performance.json";
}

void FpsApp::applySettings()
{
    const ge::ui::ClientSettings& s = m_options.settings;
    m_hud->accessibility = s.accessibility;
    m_hud->language = s.language;
    m_view->setReduceFlashes(s.accessibility.reduceFlashes);
    m_input.setLookSensitivity(s.sensitivity);
    m_input.setInvertLookY(s.invertY);
    const bool consent = s.telemetryConsent || !m_options.telemetryFile.empty();
    if (m_telemetry.consent() && !consent && m_options.telemetryFile.empty()) {
        // Revoking consent also deletes what was kept locally.
        std::error_code ec;
        std::filesystem::remove(telemetryPath(), ec);
    }
    m_telemetry.setConsent(consent);
    if (!s.toggleCrouch) {
        m_crouchLatched = false;
    }
    if (!s.toggleWalk) {
        m_walkLatched = false;
    }
}

void FpsApp::saveSettings()
{
    m_settingsMenu.status.clear();
    if (m_options.settingsDirectory.empty()) {
        return;
    }
    std::string error;
    if (!ge::ui::saveClientSettings(m_options.settingsDirectory / "gefps.cfg", m_options.settings,
                                    &error)) {
        m_settingsMenu.status = error;
    }
}

void FpsApp::loadBindings()
{
    if (m_options.settingsDirectory.empty()) {
        return;
    }
    const auto path = m_options.settingsDirectory / "gefps-bindings.cfg";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return;
    }
    if (std::filesystem::file_size(path, ec) > std::uintmax_t{64} * 1024) {
        std::fprintf(stderr, "gefps: ignoring oversized bindings file\n");
        return;
    }
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    ge::InputMapping loaded;
    std::string error;
    if (!loaded.deserialize(text.str(), &error)) {
        std::fprintf(stderr, "gefps: ignoring bindings (%s)\n", error.c_str());
        return;
    }
    // Controls added after the file was written keep their defaults.
    const auto hasAction = [&](const std::string& name) {
        for (const auto& b : loaded.actionBindings()) {
            if (b.action == name) {
                return true;
            }
        }
        return false;
    };
    for (const auto& b : m_defaultInput.actionBindings()) {
        if (!hasAction(b.action)) {
            loaded.bindAction(b.action, b.sources, b.context);
        }
    }
    m_input = std::move(loaded);
}

void FpsApp::saveBindings()
{
    if (m_options.settingsDirectory.empty()) {
        return;
    }
    std::string error;
    std::error_code ec;
    std::filesystem::create_directories(m_options.settingsDirectory, ec);
    if (!ge::writeFileAtomically(m_options.settingsDirectory / "gefps-bindings.cfg",
                                 m_input.serialize(), &error)) {
        m_settingsMenu.status = error;
    }
}

void FpsApp::captureRebind()
{
    const ge::Input& in = input();
    if (in.wasKeyPressed(ge::Key::Escape)) {
        m_rebindName.clear();
        m_settingsMenu.rebinding.clear();
        return;
    }
    ge::InputSource source;
    for (std::size_t k = 0; k < ge::Input::kKeyCount && !source.valid(); ++k) {
        if (in.wasKeyPressed(static_cast<ge::Key>(k))) {
            source = ge::InputSource::key(static_cast<ge::Key>(k));
        }
    }
    for (std::size_t b = 0; b < ge::Input::kMouseButtonCount && !source.valid(); ++b) {
        if (in.wasMouseButtonPressed(static_cast<ge::MouseButton>(b))) {
            source = ge::InputSource::mouse(static_cast<ge::MouseButton>(b));
        }
    }
    if (!source.valid()) {
        return;
    }
    const float sensitivity = m_input.lookSensitivity();
    const bool invert = m_input.invertLookY();
    m_input.rebindKeyboardMouse(m_rebindName, m_rebindSlot, source);
    m_input.setLookSensitivity(sensitivity);
    m_input.setInvertLookY(invert);
    m_rebindName.clear();
    m_settingsMenu.rebinding.clear();
    saveBindings();
}

double FpsApp::now() const
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - m_start).count();
}

void FpsApp::loadMap(const std::string& path)
{
    std::string error;
    if (!m_view->loadMap(path, &error)) {
        throw std::runtime_error("cannot load map " + path + ": " + error);
    }
    m_mapPath = path;
    if (const auto* map = m_view->map()) {
        const auto& spawn = map->spawns[ge::gameplay::kAttackers].front();
        m_freePosition = spawn.feet + glm::vec3(0.0f, 6.0f, 0.0f);
    }
    GE_LOG_INFO("gefps: map " << path);
}

void FpsApp::update(double /*stepDelta*/)
{
    // Simulation runs on real time in render(): commands are paced by the
    // network client against the server, not by this frame clock.
}

void FpsApp::onEvent(ge::Event& event)
{
    if (event.type() == ge::EventType::WindowClose) {
        quit();
    }
}

void FpsApp::sampleLook()
{
    if (m_menu || m_buyMenu || m_options.autoplay) {
        return;
    }
    const glm::vec2 d = m_input.lookDelta();
    m_yaw -= d.x;
    m_pitch = std::clamp(m_pitch - d.y, -kMaxPitch, kMaxPitch);
    const float twoPi = 2.0f * std::numbers::pi_v<float>;
    m_yaw = std::fmod(m_yaw + twoPi, twoPi);
}

ge::net::InputCommand FpsApp::sampleCommand()
{
    ge::net::InputCommand c;
    c.yaw = ge::net::yawUnits(m_yaw);
    c.pitch = ge::net::pitchUnits(m_pitch);
    if (m_menu || m_buyMenu) {
        return c;
    }
    c.forward = static_cast<std::int8_t>(
        std::lround(std::clamp(m_input.axis("MoveForward"), -1.0f, 1.0f) * 127.0f));
    c.side = static_cast<std::int8_t>(
        std::lround(std::clamp(m_input.axis("MoveRight"), -1.0f, 1.0f) * 127.0f));
    const auto held = [&](const char* a) { return m_input.action(a).held; };
    // Sprint is bound to the walk modifier: competitive movement walks quietly.
    static constexpr std::array<std::pair<const char*, std::uint16_t>, 8> kButtons{{
        {"Fire", ge::net::button::fire},
        {"Jump", ge::net::button::jump},
        {"Crouch", ge::net::button::crouch},
        {"Sprint", ge::net::button::walk},
        {"Reload", ge::net::button::reload},
        {"Interact", ge::net::button::use},
        {"Weapon1", ge::net::button::primary},
        {"Weapon2", ge::net::button::secondary},
    }};
    unsigned buttons = 0;
    for (const auto& [action, bit] : kButtons) {
        bool on = held(action);
        if (bit == ge::net::button::crouch && m_options.settings.toggleCrouch) {
            on = m_crouchLatched;
        } else if (bit == ge::net::button::walk && m_options.settings.toggleWalk) {
            on = m_walkLatched;
        }
        if (on) {
            buttons |= static_cast<unsigned>(bit);
        }
    }
    c.buttons = static_cast<std::uint16_t>(buttons);
    return c;
}

void FpsApp::handleEvent(const std::string& text)
{
    std::istringstream in(text);
    std::string kind;
    in >> kind;
    const double t = now();
    const auto pushFeed = [&](std::string line, std::uint8_t team) {
        m_hudState.feed.push_back({std::move(line), t, team});
        while (m_hudState.feed.size() > 6) {
            m_hudState.feed.pop_front();
        }
    };
    const auto teamOf = [&](std::uint32_t id) -> std::uint8_t {
        for (const ScoreRow& r : m_hudState.rows) {
            if (r.id == id) {
                return r.team;
            }
        }
        return 0;
    };
    const auto botOf = [&](std::uint32_t id) {
        return std::any_of(m_hudState.rows.begin(), m_hudState.rows.end(),
                           [&](const ScoreRow& r) { return r.id == id && r.bot; });
    };
    if (kind == "kill") {
        std::uint32_t a = 0;
        std::uint32_t b = 0;
        std::string weapon;
        unsigned hs = 0;
        in >> a >> b >> weapon >> hs;
        const std::string killer = a != 0 ? name(a, botOf(a)) : std::string(tr("World"));
        pushFeed(killer + "  [" + weapon + (hs != 0 ? tr(", headshot") : "") + "]  " +
                     name(b, botOf(b)),
                 teamOf(a != 0 ? a : b));
    } else if (kind == "hit") {
        m_hudState.hitTime = t;
    } else if (kind == "hurt") {
        m_hudState.hurtTime = t;
    } else if (kind == "round") {
        unsigned winner = 0;
        unsigned reason = 0;
        in >> winner >> reason;
        static const char* reasons[] = {"", "elimination", "time", "the bomb", "defuse"};
        m_hudState.centre =
            std::string(winner == ge::gameplay::kAttackers ? tr("Attackers") : tr("Defenders")) +
            tr(" win the round (") + tr(reasons[std::min(reason, 4u)]) + ")";
        m_hudState.centreTime = t;
    } else if (kind == "notice") {
        // A server mod's announcement (M8-07): shown verbatim, not translated.
        std::string message;
        std::getline(in >> std::ws, message);
        m_hudState.centre = message;
        m_hudState.centreTime = t;
        m_hudState.feed.push_back({message, t, 0});
        while (m_hudState.feed.size() > 6) {
            m_hudState.feed.pop_front();
        }
    } else if (kind == "plant") {
        m_hudState.centre = tr("Bomb planted");
        m_hudState.centreTime = t;
    } else if (kind == "defuse") {
        m_hudState.centre = tr("Bomb defused");
        m_hudState.centreTime = t;
    } else if (kind == "match") {
        unsigned winner = 0;
        in >> winner;
        m_hudState.centre =
            std::string(winner == ge::gameplay::kAttackers ? tr("Attackers") : tr("Defenders")) +
            tr(" win the match");
        m_hudState.centreTime = t;
    } else if (kind == "bought") {
        std::string item;
        in >> item;
        pushFeed(std::string(tr("Bought ")) + item, m_hudState.team);
    }
}

void FpsApp::tickNetwork(double t, double /*frameSeconds*/)
{
    ge::net::NetworkClient& c = *m_client;
    c.poll(t);
    if (!c.failure().empty()) {
        m_hudState.status = std::string(tr("Disconnected: ")) + c.failure();
    } else if (c.disconnected()) {
        m_hudState.status = tr("Disconnected");
    } else if (!c.ready()) {
        m_hudState.status = std::string(tr("Connecting to ")) + m_options.host + ":" +
                            std::to_string(m_options.port) + "...";
    } else if (!c.inGame()) {
        m_hudState.status = tr("Joining...");
    }
    if (c.ready() && !m_joined) {
        m_joined = m_options.mode == ClientMode::Spectate ? c.requestSpectate() : c.requestJoin();
    }
    if (c.world().sequence != m_lastWorldSequence) {
        m_lastWorldSequence = c.world().sequence;
        m_lastSnapshotTime = t;
    }
    if (m_options.suspendFor > 0.0 && m_suspendUntil < 0.0 && c.inGame()) {
        m_suspendUntil = t + m_options.suspendFor;
        GE_LOG_INFO("gefps: acting minimized for " << m_options.suspendFor << " s");
    }
    if (c.inGame() && c.welcome().mapName != m_mapPath) {
        loadMap(c.welcome().mapName);
        m_lookInitialized = false;
    }
    if (c.inGame() && !c.spectator()) {
        if (!m_lookInitialized && c.world().sequence != 0) {
            m_yaw = c.predicted().yaw;
            m_pitch = 0.0f;
            m_lookInitialized = true;
            m_eyeCurr = m_eyePrev = ge::gameplay::pawnEye(c.predicted());
        }
        if (m_bot) {
            m_bot->update(c, t);
            m_yaw = c.predicted().yaw;
            m_pitch = c.predicted().pitch;
        } else {
            const unsigned due = c.commandsDue(t);
            for (unsigned i = 0; i < due; ++i) {
                c.sendCommand(sampleCommand(), t);
            }
        }
        if (c.lastSequence() != m_lastSequence) {
            m_lastSequence = c.lastSequence();
            m_eyePrev = m_eyeCurr;
            m_eyeCurr = ge::gameplay::pawnEye(c.predicted());
            m_eyeTime = t;
        }
        for (const ge::gameplay::PawnShot& s : c.takePredictedShots()) {
            m_view->shot(s.origin, s.direction, s.range, true);
        }
    }
    for (const std::string& e : c.takeEvents()) {
        handleEvent(e);
    }
}

void FpsApp::tickDemo(double /*t*/, double frameSeconds)
{
    ge::net::DemoPlayer& d = *m_demo;
    const unsigned rate = d.header().config.tickRate;
    if (input().wasKeyPressed(ge::Key::Space)) {
        m_demoPaused = !m_demoPaused;
    }
    if (input().wasKeyPressed(ge::Key::Up)) {
        m_demoSpeed = std::min(m_demoSpeed * 2.0, 8.0);
    }
    if (input().wasKeyPressed(ge::Key::Down)) {
        m_demoSpeed = std::max(m_demoSpeed * 0.5, 0.125);
    }
    if (input().wasKeyPressed(ge::Key::Left)) {
        d.seek(d.tick() > 5 * rate ? d.tick() - 5 * rate : 0);
        m_demoAccumulator = 0.0;
    }
    if (input().wasKeyPressed(ge::Key::Right)) {
        d.seek(d.tick() + 5 * rate);
        m_demoAccumulator = 0.0;
    }
    if (!m_demoPaused && !d.atEnd()) {
        m_demoAccumulator += frameSeconds * m_demoSpeed * rate;
        unsigned steps = 0;
        while (m_demoAccumulator >= 1.0 && steps < 256 && d.advance()) {
            m_demoAccumulator -= 1.0;
            ++steps;
            for (const auto& e : d.events()) {
                if (const std::string text = eventText(e); !text.empty()) {
                    handleEvent(text);
                }
            }
        }
        if (d.atEnd()) {
            m_demoAccumulator = 0.0;
        }
    }
}

void FpsApp::gatherNetworkPawns(double t, std::vector<PawnView>& out)
{
    const ge::net::NetworkClient& c = *m_client;
    const std::uint32_t self = c.spectator() ? 0 : c.playerId();
    const float alpha = static_cast<float>(
        std::clamp((t - m_eyeTime) * static_cast<double>(c.welcome().tickRate), 0.0, 1.0));
    for (std::uint32_t id : c.pawnIds()) {
        const auto e = c.world().entities.find(id);
        if (e == c.world().entities.end()) {
            continue;
        }
        PawnView v;
        v.id = id;
        v.team = e->second.team;
        if (const auto score = c.world().entities.find(ge::net::kScoreEntityBase + id);
            score != c.world().entities.end()) {
            if (const auto s = ge::net::netScore(score->second)) {
                v.bot = s->bot;
            }
        }
        if (const auto vitals = ge::net::netVitals(e->second)) {
            v.health = vitals->health;
        }
        if (id == self) {
            const ge::gameplay::PawnState& p = c.predicted();
            v.self = true;
            v.alive = p.alive;
            v.pose.feet = ge::gameplay::pawnFeet(p);
            v.pose.yaw = m_yaw;
            v.pose.pitch = m_pitch;
            v.pose.speedFraction = ge::gameplay::speedFraction(p);
            v.pose.crouchAmount = ge::gameplay::crouchAmount(p);
            v.pose.phase = p.animPhase;
            v.weapon = p.weapon().id;
            v.shots = p.shots;
            v.eye = glm::mix(m_eyePrev, m_eyeCurr, alpha);
        } else {
            const auto remote = c.remotePawn(id, t);
            if (!remote) {
                continue;
            }
            v.alive = remote->alive;
            v.pose = ge::net::poseInput(*remote);
            v.weapon = static_cast<ge::gameplay::WeaponId>(remote->weapon);
            v.shots = static_cast<std::uint32_t>(remote->shots);
            v.eye = remote->feet + glm::vec3(0.0f, eyeHeightFor(remote->crouch), 0.0f);
        }
        out.push_back(v);
    }
}

void FpsApp::gatherDemoPawns(std::vector<PawnView>& out)
{
    const ge::gameplay::CompetitiveMatch& m = m_demo->match();
    for (const auto& [id, p] : m.state().players) {
        PawnView v;
        v.id = id;
        v.team = p.team;
        v.bot = p.bot;
        v.alive = p.pawn.alive;
        v.pose.feet = ge::gameplay::pawnFeet(p.pawn);
        v.pose.yaw = p.pawn.yaw;
        v.pose.pitch = p.pawn.pitch;
        v.pose.speedFraction = ge::gameplay::speedFraction(p.pawn);
        v.pose.crouchAmount = ge::gameplay::crouchAmount(p.pawn);
        v.pose.phase = p.pawn.animPhase;
        v.weapon = p.pawn.weapon().id;
        v.shots = p.pawn.shots;
        v.eye = ge::gameplay::pawnEye(p.pawn);
        v.health = static_cast<int>(std::ceil(p.health.health));
        out.push_back(v);
    }
}

void FpsApp::chooseCamera(const std::vector<PawnView>& pawns, double /*t*/, double frameSeconds)
{
    m_camera = CameraState{};
    const PawnView* self = nullptr;
    for (const PawnView& p : pawns) {
        if (p.self) {
            self = &p;
        }
    }
    const bool playing = m_options.mode == ClientMode::Play && self != nullptr;
    if (playing && self->alive) {
        m_camera.firstPerson = true;
        m_camera.eye = self->eye;
        const float punch = m_client->predicted().aimPunch;
        m_camera.yaw = m_yaw;
        m_camera.pitch = std::clamp(m_pitch + punch, -kMaxPitch, kMaxPitch);
        m_camera.weapon = self->weapon;
        m_camera.recoil = punch;
        m_camera.viewer = self->id;
        m_hudState.follow.clear();
        return;
    }
    if (input().wasKeyPressed(ge::Key::F) && !playing) {
        m_freeCamera = !m_freeCamera;
    }
    if (input().wasKeyPressed(ge::Key::V)) {
        m_chaseCamera = !m_chaseCamera;
    }
    // A dead player spectates living teammates only; spectators and replays
    // see everyone.
    std::vector<const PawnView*> targets;
    for (const PawnView& p : pawns) {
        if (p.alive && (!playing || p.team == self->team)) {
            targets.push_back(&p);
        }
    }
    if (m_freeCamera && !playing) {
        sampleLook();
        const glm::vec3 fwd(-std::sin(m_yaw) * std::cos(m_pitch), std::sin(m_pitch),
                            -std::cos(m_yaw) * std::cos(m_pitch));
        const glm::vec3 right(std::cos(m_yaw), 0.0f, -std::sin(m_yaw));
        const float speed = (input().isKeyDown(ge::Key::LeftShift) ? 24.0f : 8.0f) *
                            static_cast<float>(frameSeconds);
        m_freePosition += fwd * (m_input.axis("MoveForward") * speed) +
                          right * (m_input.axis("MoveRight") * speed);
        if (input().isKeyDown(ge::Key::Space)) {
            m_freePosition.y += speed;
        }
        if (input().isKeyDown(ge::Key::LeftControl)) {
            m_freePosition.y -= speed;
        }
        m_camera.eye = m_freePosition;
        m_camera.yaw = m_yaw;
        m_camera.pitch = m_pitch;
        m_hudState.follow = tr("Free camera");
        return;
    }
    if (targets.empty()) {
        m_camera.eye = m_freePosition;
        m_camera.yaw = m_yaw;
        m_camera.pitch = -0.4f;
        m_hudState.follow.clear();
        return;
    }
    auto current = std::find_if(targets.begin(), targets.end(),
                                [&](const PawnView* p) { return p->id == m_follow; });
    if (current == targets.end()) {
        current = targets.begin();
    }
    std::size_t index = static_cast<std::size_t>(current - targets.begin());
    if (input().wasMouseButtonPressed(ge::MouseButton::Left)) {
        index = (index + 1) % targets.size();
    } else if (input().wasMouseButtonPressed(ge::MouseButton::Right)) {
        index = (index + targets.size() - 1) % targets.size();
    }
    const PawnView& t = *targets[index];
    m_follow = t.id;
    m_camera.yaw = t.pose.yaw;
    m_camera.pitch = t.pose.pitch;
    if (m_chaseCamera) {
        // Third person: behind and above the player, pulled in against walls.
        const float pitch = std::clamp(t.pose.pitch, -0.5f, 0.35f) - 0.18f;
        const glm::vec3 back(std::sin(t.pose.yaw) * std::cos(pitch), -std::sin(pitch),
                             std::cos(t.pose.yaw) * std::cos(pitch));
        float distance = 2.8f;
        if (const ge::physics::PhysicsWorld* world = m_view->physics()) {
            ge::physics::QueryFilter filter;
            filter.layers = ge::physics::layerBit(ge::physics::ObjectLayer::Static);
            const glm::vec3 pivot = t.eye + glm::vec3(0.0f, 0.25f, 0.0f);
            const auto hit = world->rayCast(glm::dvec3(pivot), back, distance, filter);
            if (hit.hit) {
                distance = std::max(0.3f, hit.fraction * distance - 0.25f);
            }
        }
        m_camera.eye = t.eye + glm::vec3(0.0f, 0.25f, 0.0f) + back * distance;
        m_camera.pitch = pitch;
        m_camera.firstPerson = false;
        m_camera.viewer = 0;
    } else {
        m_camera.firstPerson = true;
        m_camera.eye = t.eye;
        m_camera.weapon = t.weapon;
        m_camera.viewer = t.id;
    }
    m_yaw = t.pose.yaw;
    m_pitch = t.pose.pitch;
    m_freePosition = t.eye;
    char buf[96];
    char health[32] = "";
    if (t.health >= 0) {
        std::snprintf(health, sizeof health, tr(" (%d hp)"), t.health);
    }
    std::snprintf(buf, sizeof buf, tr("Following %s %u%s"), t.bot ? tr("Bot") : tr("Player"), t.id,
                  health);
    m_hudState.follow = buf;
}

void FpsApp::fillHud(const std::vector<PawnView>& pawns, double t)
{
    HudState& h = m_hudState;
    h.demo = m_options.mode == ClientMode::Demo;
    h.rows.clear();
    if (h.demo) {
        const ge::gameplay::CompetitiveMatch& m = m_demo->match();
        const ge::gameplay::MatchState& s = m.state();
        const unsigned rate = m.config().tickRate;
        h.inGame = true;
        h.spectator = false;
        h.tickRate = rate;
        h.phase = s.phase;
        h.round = static_cast<int>(s.round);
        h.attackers = static_cast<int>(s.score[ge::gameplay::kAttackers]);
        h.defenders = static_cast<int>(s.score[ge::gameplay::kDefenders]);
        const std::uint32_t inPhase = s.tick - s.phaseTick;
        const std::uint32_t limit = s.phase == ge::gameplay::MatchPhase::Buy ? m.config().buyTicks
                                    : s.phase == ge::gameplay::MatchPhase::RoundEnd
                                        ? m.config().roundEndTicks
                                        : m.config().roundTicks;
        h.secondsLeft = static_cast<double>(limit > inPhase ? limit - inPhase : 0) / rate;
        h.planted = s.bomb.planted;
        h.bombSecondsLeft =
            s.bomb.planted
                ? static_cast<double>(m.config().bombTicks -
                                      std::min(m.config().bombTicks, s.tick - s.bomb.plantTick)) /
                      rate
                : 0.0;
        h.objectiveProgress = s.bomb.actor != 0
                                  ? static_cast<float>(s.bomb.progress) /
                                        static_cast<float>(s.bomb.planted ? m.config().defuseTicks
                                                                          : m.config().plantTicks)
                                  : 0.0f;
        for (const auto& [id, p] : s.players) {
            h.rows.push_back({id, p.team, p.kills, p.deaths, p.pawn.alive, p.bot, false});
        }
        h.demoTick = m_demo->tick();
        h.demoLastTick = std::max(m_demo->lastTick(), m_demo->tick());
        h.demoSpeed = m_demoSpeed;
        h.demoPaused = m_demoPaused;
        return;
    }
    const ge::net::NetworkClient& c = *m_client;
    h.inGame = c.inGame() && c.world().sequence != 0;
    h.spectator = c.spectator();
    h.tickRate = c.welcome().tickRate;
    h.rttMs = c.rtt() * 1000.0;
    h.interpMs = c.interpolationDelay() * 1000.0;
    h.predictionErrors = c.stats().predictionErrors;
    h.corrections = c.stats().corrections;
    h.snapshots = c.stats().snapshots;
    h.drawCalls = m_view->renderer().lastFrameStats().totalDrawCalls;
    if (const auto m = c.match()) {
        const unsigned rate = std::max(c.welcome().tickRate, 1u);
        h.phase = static_cast<ge::gameplay::MatchPhase>(m->phase);
        h.round = m->round;
        h.attackers = m->attackers;
        h.defenders = m->defenders;
        const ge::gameplay::MatchConfig cfg = ge::gameplay::MatchConfig::standard(rate);
        // Phase lengths are server settings; the standard ones are shown, and
        // the server's phase tick keeps the clock honest across rounds.
        const double limit = h.phase == ge::gameplay::MatchPhase::Buy        ? cfg.buyTicks
                             : h.phase == ge::gameplay::MatchPhase::RoundEnd ? cfg.roundEndTicks
                                                                             : cfg.roundTicks;
        h.secondsLeft = std::max(0.0, (limit - m->phaseTicks) / rate);
        h.planted = m->planted;
        h.bombSecondsLeft =
            std::max(0.0, (static_cast<double>(cfg.bombTicks) - m->bombTicks) / rate);
        h.objectiveProgress =
            m->actor != 0 ? std::min(1.0f, static_cast<float>(m->progress) /
                                               static_cast<float>(m->planted ? cfg.defuseTicks
                                                                             : cfg.plantTicks))
                          : 0.0f;
    }
    for (const auto& [id, e] : c.world().entities) {
        if (id < ge::net::kScoreEntityBase || id >= ge::net::kMatchEntityId) {
            continue;
        }
        if (const auto s = ge::net::netScore(e)) {
            const std::uint32_t player = id - ge::net::kScoreEntityBase;
            h.rows.push_back({player, static_cast<std::uint8_t>(s->team), s->kills, s->deaths,
                              s->alive, s->bot, player == c.playerId()});
        }
    }
    if (!c.spectator() && c.playerId() != 0) {
        const ge::gameplay::PawnState& p = c.predicted();
        const auto own = c.world().entities.find(c.playerId());
        h.team = own != c.world().entities.end() ? own->second.team : 0;
        h.alive = p.alive;
        if (own != c.world().entities.end()) {
            if (const auto v = ge::net::netVitals(own->second)) {
                h.health = v->health;
                h.armor = v->armor;
                h.money = v->money;
            }
        }
        const ge::gameplay::WeaponSlot& w = p.weapon();
        h.weapon = ge::gameplay::fpsWeapon(w.id).desc.name;
        h.ammo = w.state.ammoInMagazine;
        h.reserve = w.state.ammoReserve;
        h.reloading = w.state.reloading;
    }
    (void)pawns;
    (void)t;
}

bool FpsApp::isSuspended() const
{
    return now() < m_suspendUntil || Application::isSuspended();
}

void FpsApp::suspendedFrame()
{
    // Minimized: render() does not run, but the server disconnects a client
    // that goes quiet for 15 s, so keep the connection serviced. Nothing can
    // be held while the window is hidden, so every command is neutral.
    const double t = now();
    const double frameSeconds = std::clamp(t - m_lastFrame, 0.0, 0.25);
    m_lastFrame = t;
    m_input.update(ge::InputDeviceState{}, static_cast<float>(frameSeconds));
    if (m_client) {
        tickNetwork(t, frameSeconds);
    }
}

void FpsApp::render(double /*alpha*/)
{
    const double t = now();
    const double frameSeconds = std::clamp(t - m_lastFrame, 0.0, 0.25);
    m_lastFrame = t;
    const std::uint32_t fbw = window().framebufferWidth();
    const std::uint32_t fbh = window().framebufferHeight();
    if (fbw == 0 || fbh == 0) {
        return;
    }
    m_view->resize(fbw, fbh);
    m_input.update(devices(input()), static_cast<float>(frameSeconds));

    // --- Menus ----------------------------------------------------------
    if (m_input.action("NetGraph").pressed) {
        m_netGraph = !m_netGraph;
    }
    if (m_options.settings.toggleCrouch && m_input.action("Crouch").pressed) {
        m_crouchLatched = !m_crouchLatched;
    }
    if (m_options.settings.toggleWalk && m_input.action("Sprint").pressed) {
        m_walkLatched = !m_walkLatched;
    }
    if (!m_rebindName.empty()) {
        captureRebind(); // every key goes to the binding being changed
    } else if (m_options.mode != ClientMode::Demo && !m_options.autoplay) {
        if (m_input.action("Pause").pressed) {
            if (m_buyMenu) {
                m_buyMenu = false;
            } else {
                m_menu = !m_menu;
            }
        }
        const bool playing = m_options.mode == ClientMode::Play;
        if (playing && m_input.action("Buy").pressed) {
            m_buyMenu = !m_buyMenu;
        }
        // A spectator never captures the cursor (it clicks between players).
        const bool wantCapture = playing && !m_menu && !m_buyMenu;
        if (input().isCursorCaptured() != wantCapture) {
            input().requestCursorCapture(wantCapture);
        }
    }
    m_scoreboard = m_input.action("Scoreboard").held;

    // --- Simulation sources --------------------------------------------------
    using Clock = std::chrono::steady_clock;
    const auto sectionStart = Clock::now();
    if (m_renderEnd.time_since_epoch().count() != 0) {
        // Swap, event polling and the engine loop between two render() calls.
        m_sections.outside +=
            std::chrono::duration<double, std::milli>(sectionStart - m_renderEnd).count();
    }
    if (m_client) {
        sampleLook();
        tickNetwork(t, frameSeconds);
    } else {
        tickDemo(t, frameSeconds);
    }
    const auto networkEnd = Clock::now();

    std::vector<PawnView> pawns;
    std::optional<glm::vec3> bomb;
    if (m_client) {
        if (m_client->inGame()) {
            gatherNetworkPawns(t, pawns);
            if (const auto m = m_client->match(); m && m->planted && !m->defused) {
                bomb = m->bomb;
            }
        }
    } else {
        gatherDemoPawns(pawns);
        const auto& b = m_demo->match().state().bomb;
        if (b.planted && !b.defused) {
            bomb = b.position;
        }
    }
    chooseCamera(pawns, t, frameSeconds);
    fillHud(pawns, t);
    m_hudState.scoreboard = m_scoreboard;
    m_hudState.buyMenu = m_buyMenu;
    m_hudState.menu = m_menu || m_buyMenu;
    m_hudState.netGraph = m_netGraph;
    m_hudState.fps = frameSeconds > 0.0 ? 1.0 / frameSeconds : 0.0;
    m_hudState.frameMs = frameSeconds * 1000.0;
    m_telemetry.record(frameSeconds * 1000.0);
    if (m_menu && m_options.mode == ClientMode::Demo) {
        m_hudState.centre = tr("Paused (Escape to resume)");
        m_hudState.centreTime = t;
    }

    m_view->update(frameSeconds);
    if (!m_mapPath.empty()) {
        m_view->render(pawns, m_camera, bomb, t);
    }
    const auto sceneEnd = Clock::now();
    std::vector<std::string> purchases;
    SettingsMenu* menu = nullptr;
    if (m_menu) {
        m_settingsMenu.settings = &m_options.settings;
        m_settingsMenu.input = &m_input;
        menu = &m_settingsMenu;
    }
    m_hud->draw(m_hudState, window().width(), window().height(), static_cast<float>(frameSeconds),
                t, purchases, menu);
    if (menu != nullptr) {
        if (menu->changed) {
            ge::ui::validateAccessibility(m_options.settings.accessibility);
            applySettings();
            saveSettings();
        }
        if (!menu->rebindName.empty()) {
            m_rebindName = menu->rebindName;
            m_rebindSlot = menu->rebindSlot;
        }
        if (menu->resetControls) {
            const float sensitivity = m_input.lookSensitivity();
            m_input = m_defaultInput;
            m_input.setLookSensitivity(sensitivity);
            m_input.setInvertLookY(m_options.settings.invertY);
            saveBindings();
        }
        if (menu->resume) {
            m_menu = false;
        }
        if (menu->quit) {
            quit();
        }
    }
    m_hud->render(rhiDevice().immediateCommandList(), fbw, fbh);
    m_renderEnd = Clock::now();
    using Ms = std::chrono::duration<double, std::milli>;
    m_sections.network += Ms(networkEnd - sectionStart).count();
    m_sections.scene += Ms(sceneEnd - networkEnd).count();
    m_sections.hud += Ms(m_renderEnd - sceneEnd).count();
    ++m_sections.frames;
    if (m_client) {
        for (const std::string& item : purchases) {
            m_client->rpc("buy " + item);
        }
    }

    // --- Measurement and automation ------------------------------------------
    ++m_frameCount;
    const bool ready = m_hudState.inGame && !m_mapPath.empty() && m_view->pendingAssets() == 0;
    static double readySince = -1.0;
    if (ready && readySince < 0.0) {
        readySince = t;
    }
    if (m_options.benchmarkSeconds > 0.0 && readySince >= 0.0) {
        const double elapsed = t - readySince;
        if (elapsed > m_options.benchmarkWarmup) {
            m_frameTimes.push_back(frameSeconds);
        }
        if (elapsed > m_options.benchmarkWarmup + m_options.benchmarkSeconds) {
            finishBenchmark();
            quit();
        }
    }
    if (!m_options.screenshot.empty() && !m_screenshotTaken && readySince >= 0.0 &&
        t - readySince >= m_options.screenshotAt) {
        m_screenshotTaken =
            ge::render::Screenshot::savePng(rhiDevice(), nullptr, fbw, fbh, m_options.screenshot);
        GE_LOG_INFO("gefps: screenshot " << m_options.screenshot.string()
                                         << (m_screenshotTaken ? " written" : " failed"));
    }
    if ((m_options.frames > 0 && static_cast<long long>(m_frameCount) >= m_options.frames) ||
        (m_options.timeout > 0.0 && t > m_options.timeout)) {
        // A dropped session can still look connected here (the transport has
        // not timed out yet), so it must also still be receiving snapshots.
        if (m_options.suspendFor > 0.0 &&
            (m_suspendUntil < 0.0 || !m_client || m_client->disconnected() ||
             !m_client->failure().empty() || t - m_lastSnapshotTime > 1.0)) {
            GE_LOG_ERROR("gefps: the connection did not survive the hidden period");
            m_exitCode = 3;
        }
        quit();
    }
    if (m_client && m_client->disconnected() && m_options.benchmarkSeconds > 0.0) {
        m_exitCode = 2;
        quit();
    }
}

void FpsApp::finishBenchmark()
{
    if (m_frameTimes.empty()) {
        m_exitCode = 2;
        return;
    }
    std::vector<double> sorted = m_frameTimes;
    std::sort(sorted.begin(), sorted.end());
    double total = 0.0;
    for (double f : m_frameTimes) {
        total += f;
    }
    const auto percentile = [&](double p) {
        const std::size_t i = std::min(
            sorted.size() - 1, static_cast<std::size_t>(p * static_cast<double>(sorted.size())));
        return sorted[i];
    };
    const double meanFps = static_cast<double>(m_frameTimes.size()) / total;
    const auto& caps = rhiDevice().capabilities();
    std::ostringstream json;
    json << "{\n  \"frames\": " << m_frameTimes.size() << ",\n  \"seconds\": " << total
         << ",\n  \"mean_fps\": " << meanFps
         << ",\n  \"p50_frame_ms\": " << percentile(0.5) * 1000.0
         << ",\n  \"p99_frame_ms\": " << percentile(0.99) * 1000.0
         << ",\n  \"one_percent_low_fps\": " << 1.0 / percentile(0.99)
         << ",\n  \"max_frame_ms\": " << sorted.back() * 1000.0 << ",\n  \"render_width\": "
         << (m_options.renderWidth != 0 ? m_options.renderWidth : window().framebufferWidth())
         << ",\n  \"render_height\": "
         << (m_options.renderHeight != 0 ? m_options.renderHeight : window().framebufferHeight())
         << ",\n  \"window_width\": " << window().framebufferWidth()
         << ",\n  \"window_height\": " << window().framebufferHeight() << ",\n  \"quality\": \""
         << ge::ui::qualityName(m_options.settings.quality)
         << "\",\n  \"vsync\": false,\n  \"autoplay\": " << (m_options.autoplay ? "true" : "false")
         << ",\n  \"mode\": \""
         << (m_options.mode == ClientMode::Demo       ? "demo"
             : m_options.mode == ClientMode::Spectate ? "spectate"
                                                      : "play")
         << "\",\n  \"map\": \"" << m_mapPath << "\",\n  \"gl_vendor\": \"" << caps.vendor
         << "\",\n  \"gl_renderer\": \"" << caps.renderer << "\",\n  \"gl_version\": \""
         << caps.version << "\",\n  \"draw_calls_last_frame\": "
         << m_view->renderer().lastFrameStats().totalDrawCalls
         << ",\n  \"gpu_ms_last_frame\": " << m_view->renderer().lastFrameStats().totalGpuMs
         << ",\n  \"cpu_ms_mean\": {\"network_and_input\": "
         << m_sections.network / static_cast<double>(std::max<std::uint64_t>(m_sections.frames, 1))
         << ", \"scene_submit\": "
         << m_sections.scene / static_cast<double>(std::max<std::uint64_t>(m_sections.frames, 1))
         << ", \"hud\": "
         << m_sections.hud / static_cast<double>(std::max<std::uint64_t>(m_sections.frames, 1))
         << ", \"swap_and_loop\": "
         << m_sections.outside / static_cast<double>(std::max<std::uint64_t>(m_sections.frames, 1))
         << "}" << ",\n  \"passes_last_frame\": {";
    bool firstPass = true;
    for (const auto& pass : m_view->renderer().lastFrameStats().passTimings) {
        json << (firstPass ? "" : ", ") << "\"" << pass.name << "\": " << pass.gpuMilliseconds;
        firstPass = false;
    }
    json << "}\n}\n";
    if (!m_options.benchmarkJson.empty()) {
        std::ofstream(m_options.benchmarkJson) << json.str();
    }
    std::printf("%s", json.str().c_str());
    std::fflush(stdout);
}

} // namespace capstone
