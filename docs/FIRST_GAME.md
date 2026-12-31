# Make your first game: Coin Run

In about 250 lines you build a small 3D game: drive a cube around a field and
collect eight spinning gold coins. Along the way you meet the pieces every game
built on this engine uses: the `Application` loop, the ECS scene, meshes and
materials, lights, the camera, keyboard input and the renderer.

![Coin Run](images/first-game.png)

The finished game is `examples/first_game/` in the engine source and
`share/GameEngine/examples/first_game/` in an installed SDK. The engine's own Linux graphical CI builds it and plays it to the end
(`m8_first_game_tutorial`); a window unavailable in another build does not count
as a run. See the current qualification ledger in the production plan.

## 0. What you need

- An installed GameEngine SDK 0.4 (`cmake --install <build> --prefix <sdk>`,
  or an unpacked release package). This page calls its location `<sdk>`.
- A C++20 compiler (GCC 13+, Clang 17+ or MSVC 2022), CMake 3.25+ and Ninja.
- The SDK's development packages: GLM, OpenSSL 3, GLFW 3.3+, FreeType, and an
  OpenGL 4.6 driver (`docs/INTEGRATION.md` lists the package names).

## 1. A project that finds the SDK

Make a directory with two files. `CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.25)
project(FirstGame LANGUAGES CXX)
find_package(GameEngine 0.4 CONFIG REQUIRED)
add_executable(first_game main.cpp)
target_link_libraries(first_game PRIVATE GameEngine::engine)
```

`GameEngine::engine` brings the include paths, the C++20 requirement and every
library the engine needs. Build with:

```sh
cmake -S . -B build -G Ninja -DCMAKE_PREFIX_PATH=<sdk>
cmake --build build
./build/first_game
```

## 2. The application and a window

A game is a subclass of `ge::Application`. The base class opens the window,
creates the GPU device and runs the loop: `update()` at a fixed 60 Hz for game
logic, `render()` once per displayed frame.

```cpp
class CoinRun final : public ge::Application
{
public:
    CoinRun() : Application(makeConfig()), m_scene(m_ecs)
    {
        ge::render::SceneRendererConfig config;
        config.width = window().framebufferWidth();
        config.height = window().framebufferHeight();
        config.msaaSamples = 4;
        m_renderer = std::make_unique<ge::render::SceneRenderer>(rhiDevice(), jobSystem(), config);
        buildWorld();
    }

protected:
    void update(double step) override { /* steps 3-5 */ }
    void render(double) override
    {
        m_extractor.extract(m_scene, m_frame);   // snapshot the scene for the GPU
        m_renderer->renderFrame(m_frame, nullptr);
    }

private:
    static Config makeConfig()
    {
        Config config;
        config.title = "Coin Run";
        config.width = 1280;
        config.height = 720;
        return config;
    }

    ge::ECSManager m_ecs;                     // entities and components
    ge::Scene m_scene;                        // transforms, names, the camera
    std::unique_ptr<ge::render::SceneRenderer> m_renderer;
    ge::render::RenderWorldExtractor m_extractor;
    ge::render::RenderWorld m_frame;
};

int main()
{
    CoinRun game;
    game.run();
}
```

`ge::sdkCompatible()` (from `core/version.h`) tells you whether the headers you
compiled against match the library you linked; the example checks it first.

## 3. A world: floor, player, coins and a sun

Everything visible is an entity with a `Transform` (in the `Scene`) and a
`RenderableComponent` (a mesh and its materials). `MeshBuilder` makes simple
shapes; a `Material` is a PBR colour, metalness and roughness.

```cpp
void buildWorld()
{
    auto material = [](const char* name, glm::vec4 color, float metallic, float roughness) {
        auto m = std::make_shared<ge::render::Material>(name);
        m->baseColorFactor = color;
        m->metallicFactor = metallic;
        m->roughnessFactor = roughness;
        return m;
    };

    const ge::Entity floor = m_scene.createEntity("floor");
    m_scene.transform(floor)->setPosition(glm::dvec3(0.0, -0.5, 0.0));
    m_ecs.addComponent<ge::render::RenderableComponent>(floor, {
        ge::render::MeshBuilder::createPlane(rhiDevice(), 10.0f, 10.0f, 4.0f),
        {material("Floor", {0.18f, 0.24f, 0.16f, 1.0f}, 0.0f, 0.85f)}, true, true});

    m_player = m_scene.createEntity("player");   // a blue cube, same pattern

    for (int i = 0; i < kCoins; ++i) {             // eight gold spheres on a circle
        const double angle = 2.0 * std::numbers::pi * i / kCoins;
        const ge::Entity coin = m_scene.createEntity("coin_" + std::to_string(i));
        m_scene.transform(coin)->setPosition(glm::dvec3(std::cos(angle) * 6.0, 0.2,
                                                        std::sin(angle) * 6.0));
        // ... a RenderableComponent with a sphere mesh and a metallic gold material
        m_ecs.addComponent<Coin>(coin, Coin{});
        m_coins.push_back(coin);
    }

    ge::render::LightComponent sun;                // shadows come free
    sun.type = ge::render::LightType::Directional;
    sun.direction = glm::normalize(glm::vec3(-0.4f, -0.85f, -0.3f));
    sun.intensity = 2.5f;
    sun.castsShadows = true;
    m_ecs.addComponent<ge::render::LightComponent>(m_scene.createEntity("sun"), sun);
}
```

`Coin` is your own component: any struct works. Here it just remembers whether
the coin was collected: `struct Coin { bool collected = false; };`.

Positions are `glm::dvec3` (double precision): the renderer makes them
camera-relative, so large worlds do not lose precision.

## 4. Moving the player

`input()` holds this frame's keyboard and mouse state. Turn it into a direction
on the floor and move the cube by speed × time step:

```cpp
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

void update(double step) override
{
    const glm::dvec2 direction = keyboardDirection();
    ge::Transform* player = m_scene.transform(m_player);
    glm::dvec3 position = player->position();
    position.x += direction.x * kSpeed * step;
    position.z += direction.y * kSpeed * step;
    player->setPosition(position);
    // ...
}
```

`update()` runs at a fixed step whatever the frame rate, so movement speed does
not depend on the GPU. For rebindable controls, gamepads and analog sticks use
`ge::InputMapping` (`core/input_mapping.h`) instead of raw keys.

## 5. Collecting coins, and the score

Each step, spin the coins and collect the ones the cube touches. Hiding a coin
is one flag on its `RenderableComponent`:

```cpp
for (const ge::Entity coin : m_coins) {
    Coin* state = m_ecs.tryGetComponent<Coin>(coin);
    ge::Transform* transform = m_scene.transform(coin);
    if (state == nullptr || state->collected) {
        continue;
    }
    transform->setRotation(glm::angleAxis(static_cast<float>(m_spin), glm::vec3(0, 1, 0)));
    const glm::dvec3 offset = transform->position() - position;
    if (std::hypot(offset.x, offset.z) < kPickupRadius) {
        state->collected = true;
        m_ecs.tryGetComponent<ge::render::RenderableComponent>(coin)->visible = false;
        ++m_collected;
        window().setTitle("Coin Run - " + std::to_string(m_collected) + " / 8 coins");
    }
}
```

## 6. A camera that follows

The scene's camera is just a position and a target:

```cpp
m_scene.camera().setPosition(position + glm::dvec3(0.0, 7.0, 9.0));
m_scene.camera().setTarget(position);
```

Also tell it, and the renderer, when the window is resized (`onEvent` with
`EventType::WindowFramebufferResize`), and quit on Escape. The example shows
both in `onEvent()`.

## 7. Build and play

```sh
cmake --build build && ./build/first_game
```

Drive with WASD or the arrow keys; the title counts your coins. When you are
done, Escape quits. `./build/first_game --autoplay` drives itself to every coin
and exits 0 when all are collected: the same check the engine's CI runs.

## Next steps

- Change `kCoins` to 12 and the ring radius to 8: the loop places them.
- Make coins bob up and down (set `position.y` from a sine of `m_spin`).
- Add a second, red "hazard" sphere that resets the score when touched.
- Load a level made in `geeditor` instead of building the world in code
  ([LEVEL_AUTHORING.md](LEVEL_AUTHORING.md)), or go multiplayer
  ([NETWORKING.md](NETWORKING.md)). The API reference
  (`share/GameEngine/api/index.html`, or `-DGAMEENGINE_BUILD_API_DOCS=ON`)
  documents every class used here.

## About this tutorial's verification

The graphical Linux test builds this example and plays it to the end, and the
Linux release check (`scripts/check_package.py --require-tutorial` under Xvfb)
requires playing it against a relocated, installed SDK. Windows archive
startup and headless execution are separate from graphical tutorial proof. The milestone's exit gate also asks for a newcomer to
finish it unaided; that review has not happened yet (plan section 8.9). If you
are that newcomer, please note your platform, the SDK version, how long it
took, and anything that confused you.
