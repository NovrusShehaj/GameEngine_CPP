// examples/first_game/main.cpp
// "Coin Run": the game docs/FIRST_GAME.md builds step by step (M8-05).
//
// Drive the blue cube with WASD or the arrow keys and collect all eight gold
// coins. The score is in the window title. Escape quits.
//
//   first_game                       play
//   first_game --autoplay [--frames N] [--screenshot FILE.png]
//       the cube drives itself to every coin, then the program exits 0 if it
//       collected all of them within N fixed steps (default 3000) and 1 if
//       not: how CI checks that this tutorial still builds and runs.
#include "core/Scene.h"
#include "core/application.h"
#include "core/input.h"
#include "core/log.h"
#include "core/version.h"
#include "ecs/ECSManager.h"
#include "render/scene_renderer.h"
#include "render/screenshot.h"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

namespace
{

constexpr int kCoins = 8;
constexpr double kCoinRing = 6.0;     // coins sit on a circle of this radius (m)
constexpr double kPickupRadius = 0.9; // how close the cube must get (m)
constexpr double kSpeed = 5.0;        // cube speed (m/s)

struct Options {
    bool autoplay = false;
    long frames = 3000;
    std::string screenshot; // a PNG of the last frame, if set
};

// Step 3: the coins spin, so they read as pickups.
struct Coin {
    bool collected = false;
};

class CoinRun final : public ge::Application
{
public:
    explicit CoinRun(const Options& options)
        : Application(makeConfig(options)), m_options(options), m_scene(m_ecs)
    {
        // Step 1: a renderer for the window's framebuffer.
        ge::render::SceneRendererConfig config;
        config.width = window().framebufferWidth();
        config.height = window().framebufferHeight();
        config.msaaSamples = 4;
        m_renderer = std::make_unique<ge::render::SceneRenderer>(rhiDevice(), jobSystem(), config);
        buildWorld();
        updateTitle();
    }

    int collected() const
    {
        return m_collected;
    }

protected:
    // Fixed-step game logic (60 Hz by default).
    void update(double step) override
    {
        ++m_steps;
        // Step 2: move the player.
        const glm::dvec2 direction = m_options.autoplay ? steerToNextCoin() : keyboardDirection();
        ge::Transform* player = m_scene.transform(m_player);
        glm::dvec3 position = player->position();
        position.x += direction.x * kSpeed * step;
        position.z += direction.y * kSpeed * step;
        player->setPosition(position);

        // Step 3: spin the coins and collect the ones the cube touches.
        m_spin += step * 2.5;
        for (const ge::Entity coin : m_coins) {
            Coin* state = m_ecs.tryGetComponent<Coin>(coin);
            ge::Transform* transform = m_scene.transform(coin);
            if (state == nullptr || state->collected || transform == nullptr) {
                continue;
            }
            transform->setRotation(glm::angleAxis(static_cast<float>(m_spin), glm::vec3(0, 1, 0)));
            const glm::dvec3 offset = transform->position() - position;
            if (std::hypot(offset.x, offset.z) < kPickupRadius) {
                state->collected = true;
                if (auto* r = m_ecs.tryGetComponent<ge::render::RenderableComponent>(coin)) {
                    r->visible = false; // the coin disappears
                }
                ++m_collected;
                updateTitle();
            }
        }

        // Step 4: the camera follows the cube from behind and above.
        m_scene.camera().setPosition(position + glm::dvec3(0.0, 7.0, 9.0));
        m_scene.camera().setTarget(position);

        if (m_options.autoplay && (m_collected == kCoins || m_steps >= m_options.frames)) {
            m_quitting = true;
            if (m_options.screenshot.empty()) {
                quit(); // otherwise render() saves the frame first
            }
        }
    }

    void render(double /*alpha*/) override
    {
        if (window().framebufferWidth() == 0 || window().framebufferHeight() == 0) {
            return; // minimized
        }
        m_extractor.extract(m_scene, m_frame);
        m_renderer->renderFrame(m_frame, nullptr);
        if (!m_options.screenshot.empty() && m_quitting) {
            ge::render::Screenshot::savePng(rhiDevice(), nullptr, window().framebufferWidth(),
                                            window().framebufferHeight(), m_options.screenshot);
            quit();
        }
    }

    void onEvent(ge::Event& event) override
    {
        if (event.type() == ge::EventType::KeyPress &&
            static_cast<ge::KeyPressEvent&>(event).key == ge::Key::Escape) {
            quit();
        } else if (event.type() == ge::EventType::WindowFramebufferResize) {
            auto& resize = static_cast<ge::FramebufferResizeEvent&>(event);
            const auto width = static_cast<std::uint32_t>(resize.width);
            const auto height = static_cast<std::uint32_t>(resize.height);
            m_scene.camera().setViewportSize(width, height);
            m_renderer->resize(width, height);
        }
    }

private:
    static Config makeConfig(const Options& options)
    {
        Config config;
        config.title = "Coin Run";
        config.width = 1280;
        config.height = 720;
        // An autoplay run is automation: it needs no frame pacing, and with
        // vsync on a compositor that throttles the window, 3000 fixed steps can
        // take minutes and trip the test timeout. The editor's script runs make
        // the same choice.
        config.vsync = !options.autoplay;
        return config;
    }

    // Step 1: the world: a floor, a sun, the player and a ring of coins.
    void buildWorld()
    {
        auto material = [](const char* name, glm::vec4 color, float metallic, float roughness) {
            auto m = std::make_shared<ge::render::Material>(name);
            m->baseColorFactor = color;
            m->metallicFactor = metallic;
            m->roughnessFactor = roughness;
            return m;
        };
        auto renderable = [&](ge::Entity entity, std::shared_ptr<ge::render::Mesh> mesh,
                              std::shared_ptr<ge::render::Material> m) {
            m_ecs.addComponent<ge::render::RenderableComponent>(
                entity,
                ge::render::RenderableComponent{std::move(mesh), {std::move(m)}, true, true});
        };

        const ge::Entity floor = m_scene.createEntity("floor");
        m_scene.transform(floor)->setPosition(glm::dvec3(0.0, -0.5, 0.0));
        renderable(floor, ge::render::MeshBuilder::createPlane(rhiDevice(), 10.0f, 10.0f, 4.0f),
                   material("Floor", {0.18f, 0.24f, 0.16f, 1.0f}, 0.0f, 0.85f));

        m_player = m_scene.createEntity("player");
        renderable(m_player, ge::render::MeshBuilder::createCube(rhiDevice(), 0.5f, true),
                   material("Player", {0.2f, 0.45f, 0.95f, 1.0f}, 0.1f, 0.4f));

        const auto coinMesh =
            ge::render::MeshBuilder::createSphere(rhiDevice(), 0.3f, 24, 12, true);
        const auto gold = material("Gold", {1.0f, 0.78f, 0.25f, 1.0f}, 1.0f, 0.25f);
        for (int i = 0; i < kCoins; ++i) {
            const double angle = 2.0 * std::numbers::pi * i / kCoins;
            const ge::Entity coin = m_scene.createEntity("coin_" + std::to_string(i));
            m_scene.transform(coin)->setPosition(
                glm::dvec3(std::cos(angle) * kCoinRing, 0.2, std::sin(angle) * kCoinRing));
            renderable(coin, coinMesh, gold);
            m_ecs.addComponent<Coin>(coin, Coin{});
            m_coins.push_back(coin);
        }

        const ge::Entity sun = m_scene.createEntity("sun");
        ge::render::LightComponent light;
        light.type = ge::render::LightType::Directional;
        light.direction = glm::normalize(glm::vec3(-0.4f, -0.85f, -0.3f));
        light.intensity = 2.5f;
        light.castsShadows = true;
        m_ecs.addComponent<ge::render::LightComponent>(sun, light);

        m_scene.camera().farPlane = 120.0f;
        m_scene.camera().setViewportSize(window().framebufferWidth(), window().framebufferHeight());
    }

    // Step 2: WASD or arrows -> a direction on the floor (x right, z towards you).
    glm::dvec2 keyboardDirection()
    {
        glm::dvec2 d{0.0};
        const ge::Input& keys = input();
        d.x -= keys.isKeyDown(ge::Key::A) || keys.isKeyDown(ge::Key::Left) ? 1.0 : 0.0;
        d.x += keys.isKeyDown(ge::Key::D) || keys.isKeyDown(ge::Key::Right) ? 1.0 : 0.0;
        d.y -= keys.isKeyDown(ge::Key::W) || keys.isKeyDown(ge::Key::Up) ? 1.0 : 0.0;
        d.y += keys.isKeyDown(ge::Key::S) || keys.isKeyDown(ge::Key::Down) ? 1.0 : 0.0;
        return glm::length(d) > 0.0 ? glm::normalize(d) : d;
    }

    // Autoplay: head for the nearest coin still on the board.
    glm::dvec2 steerToNextCoin()
    {
        const glm::dvec3 from = m_scene.transform(m_player)->position();
        glm::dvec2 best{0.0};
        double bestDistance = 1.0e9;
        for (const ge::Entity coin : m_coins) {
            const Coin* state = m_ecs.tryGetComponent<Coin>(coin);
            if (state == nullptr || state->collected) {
                continue;
            }
            const glm::dvec3 to = m_scene.transform(coin)->position() - from;
            const double distance = std::hypot(to.x, to.z);
            if (distance < bestDistance) {
                bestDistance = distance;
                best = glm::dvec2(to.x, to.z) / std::max(distance, 1.0e-6);
            }
        }
        return best;
    }

    void updateTitle()
    {
        window().setTitle(m_collected == kCoins
                              ? "Coin Run - all " + std::to_string(kCoins) + " coins!"
                              : "Coin Run - " + std::to_string(m_collected) + " / " +
                                    std::to_string(kCoins) + " coins");
    }

    Options m_options;
    ge::ECSManager m_ecs;
    ge::Scene m_scene;
    std::unique_ptr<ge::render::SceneRenderer> m_renderer;
    ge::render::RenderWorldExtractor m_extractor;
    ge::render::RenderWorld m_frame;
    ge::Entity m_player{};
    std::vector<ge::Entity> m_coins;
    int m_collected = 0;
    long m_steps = 0;
    double m_spin = 0.0;
    bool m_quitting = false;
};

} // namespace

int main(int argc, char** argv)
{
    // The headers this game was compiled with must match the SDK library.
    if (!ge::sdkCompatible()) {
        std::fprintf(stderr, "SDK mismatch: library %s, headers %s\n", ge::sdkVersionString(),
                     GE_VERSION_STRING);
        return 1;
    }
    Options options;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--autoplay") == 0) {
            options.autoplay = true;
        } else if (std::strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            options.frames = std::strtol(argv[++i], nullptr, 10);
        } else if (std::strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            options.screenshot = argv[++i];
        } else {
            std::fprintf(stderr,
                         "usage: first_game [--autoplay [--frames N] [--screenshot FILE]]\n");
            return 2;
        }
    }
    try {
        CoinRun game(options);
        game.run();
        std::printf("Collected %d of %d coins\n", game.collected(), kCoins);
        return !options.autoplay || game.collected() == kCoins ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "first_game: %s\n", e.what());
        return 1;
    }
}
