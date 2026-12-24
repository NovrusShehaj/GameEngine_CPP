// tests/m5_review_tests.cpp
// Regressions found in review of the M5 branch that run without a GPU:
// gameplay (player transform, AI kills, holstered weapons), hot reload,
// animation (root motion, transitions), physics (collider centre, collision
// masks), audio resampling, input binding round trips and the save fallback.
#include "animation/animation_player.h"
#include "animation/skeleton.h"
#include "audio/audio.h"
#include "core/input_mapping.h"
#include "gameplay/game_mode.h"
#include "gameplay/game_module.h"
#include "gameplay/health.h"
#include "gameplay/save_system.h"
#include "gameplay/weapons.h"
#include "physics/physics_world.h"
#include "scene/components.h"
#include "testing_framework.h"

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define GE_REVIEW_PID _getpid()
#else
#include <unistd.h>
#define GE_REVIEW_PID getpid()
#endif

using namespace ge;
using namespace ge::gameplay;
using ge::physics::BodyDesc;

namespace
{

struct ScratchDir {
    std::filesystem::path dir;
    explicit ScratchDir(const std::string& tag)
    {
        dir = std::filesystem::temp_directory_path() /
              ("ge_m5_review_" + tag + "_" + std::to_string(GE_REVIEW_PID));
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
    }
    ~ScratchDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    ScratchDir(const ScratchDir&) = delete;
    ScratchDir& operator=(const ScratchDir&) = delete;
    ScratchDir(ScratchDir&&) = delete;
    ScratchDir& operator=(ScratchDir&&) = delete;
};

// A floor at y = 0 and a game mode over it.
struct GameFixture {
    ECSManager ecs;
    Scene scene{ecs};
    physics::PhysicsWorld world;
    std::unique_ptr<GameMode> mode;

    explicit GameFixture(const GameModeConfig& config = {})
    {
        BodyDesc floor;
        floor.shape = physics::ShapeDesc::box(glm::vec3(50.0f, 0.5f, 50.0f));
        floor.motion = physics::MotionType::Static;
        floor.layer = physics::ObjectLayer::Static;
        floor.position = glm::dvec3(0.0, -0.5, 0.0);
        world.createBody(floor);
        mode = std::make_unique<GameMode>(scene, world, config);
    }

    Entity makeEnemy(const glm::dvec3& position)
    {
        const Entity entity = scene.createEntity("Enemy");
        HealthComponent health;
        health.health = 100.0f;
        health.maxHealth = 100.0f;
        health.team = Team::Enemy;
        ecs.addComponent<HealthComponent>(entity, health);
        scene.transform(entity)->setPosition(position);
        scene.updateTransforms();
        return entity;
    }

    float playerHealth()
    {
        const HealthComponent* health = ecs.tryGetComponent<HealthComponent>(mode->player().entity);
        return health != nullptr ? health->health : -1.0f;
    }
};

// An AI rifle that never misses.
WeaponDesc accurateRifle(float damage)
{
    WeaponDesc weapon = makeRifle();
    weapon.damage = damage;
    weapon.damageAtMaxRange = 1.0f;
    weapon.spreadRadians = 0.0f;
    return weapon;
}

} // namespace

// ---------------------------------------------------------------------------
// Gameplay
// ---------------------------------------------------------------------------
TEST_CASE("the player entity stands where the character controller is")
{
    GameModeConfig config;
    config.playerSpawn = glm::dvec3(6.0, 0.1, -2.0);
    GameFixture fixture(config);
    REQUIRE(fixture.mode->start());
    const Transform* transform = fixture.scene.transform(fixture.mode->player().entity);
    REQUIRE(transform != nullptr);
    // At its spawn point straight away, not at the origin.
    CHECK(glm::length(transform->worldPosition() - glm::dvec3(6.0, 0.1, -2.0)) < 0.05);

    // And it follows the controller afterwards.
    fixture.mode->player().controller->teleport(glm::dvec3(-4.0, 0.1, 3.0));
    fixture.mode->update(1.0f / 60.0f, nullptr);
    CHECK(glm::length(transform->worldPosition() - glm::dvec3(-4.0, 0.1, 3.0)) < 0.1);
}

TEST_CASE("an AI agent aims at the player where the player actually is")
{
    // The player is away from the origin, and a wall hides the origin from
    // the agent but not the player. An agent that looks for the player at the
    // origin (a stale Transform) never sees anyone to shoot.
    GameModeConfig config;
    config.playerSpawn = glm::dvec3(6.0, 0.1, 0.0);
    GameFixture fixture(config);
    BodyDesc wall;
    wall.shape = physics::ShapeDesc::box(glm::vec3(1.5f, 1.5f, 0.2f));
    wall.motion = physics::MotionType::Static;
    wall.layer = physics::ObjectLayer::Static;
    wall.position = glm::dvec3(2.5, 1.5, -4.0);
    fixture.world.createBody(wall);
    REQUIRE(fixture.mode->start());
    const Entity enemy = fixture.makeEnemy(glm::dvec3(6.0, 0.0, -8.0));
    REQUIRE(fixture.mode->addAiAgent(enemy, Team::Enemy, accurateRifle(5.0f)));

    const float before = fixture.playerHealth();
    for (int i = 0; i < 180; ++i) {
        fixture.mode->update(1.0f / 60.0f, nullptr);
    }
    CHECK(fixture.playerHealth() < before);
}

TEST_CASE("a player killed by an AI agent ends the game")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());
    const Entity enemy = fixture.makeEnemy(glm::dvec3(0.0, 0.0, -8.0));
    REQUIRE(fixture.mode->addAiAgent(enemy, Team::Enemy, accurateRifle(1000.0f)));

    for (int i = 0; i < 300 && fixture.mode->state() == GameState::Playing; ++i) {
        fixture.mode->update(1.0f / 60.0f, nullptr);
    }
    REQUIRE(fixture.playerHealth() <= 0.0f);
    // The death went through the game mode: counted, and the game is over,
    // so the dead player cannot keep moving and firing.
    CHECK(fixture.mode->deaths() == 1);
    CHECK(fixture.mode->state() == GameState::GameOver);
}

TEST_CASE("a holstered weapon's cooldown and reload keep running")
{
    GameFixture fixture;
    REQUIRE(fixture.mode->start());
    REQUIRE(fixture.mode->player().weapons.size() >= 2);
    const InputMapping input; // no bindings: nothing pressed

    // Fire the rifle (starts its cooldown), then holster it.
    REQUIRE(!fixture.mode->playerFire().empty());
    REQUIRE(fixture.mode->player().weapons[0].cooldownRemaining > 0.0f);
    REQUIRE(fixture.mode->selectWeapon(1));
    for (int i = 0; i < 30; ++i) {
        fixture.mode->update(1.0f / 60.0f, &input);
    }
    CHECK(fixture.mode->player().weapons[0].cooldownRemaining <= 0.0f);

    // Start a reload on the rifle, then holster it for longer than the reload.
    REQUIRE(fixture.mode->selectWeapon(0));
    REQUIRE(startReload(fixture.mode->player().weapons[0]));
    REQUIRE(fixture.mode->selectWeapon(1));
    const float reload = fixture.mode->player().weapons[0].desc.reloadSeconds;
    const int steps = static_cast<int>(std::ceil(reload * 60.0f)) + 10;
    for (int i = 0; i < steps; ++i) {
        fixture.mode->update(1.0f / 60.0f, &input);
    }
    const WeaponState& rifle = fixture.mode->player().weapons[0];
    CHECK(!rifle.reloading);
    CHECK(rifle.ammoInMagazine == rifle.desc.magazineSize);
}

// ---------------------------------------------------------------------------
// Hot reload
// ---------------------------------------------------------------------------
#if defined(GE_TEST_MODULE_A) && defined(GE_TEST_MODULE_B)
namespace
{
std::vector<std::uint8_t> stateOf(GameModuleHost& host)
{
    return host.module() != nullptr ? host.module()->saveState() : std::vector<std::uint8_t>{};
}

// Replaces `target` the way a linker does: a new file, not a rewrite in place.
void replaceFile(const std::filesystem::path& source, const std::filesystem::path& target)
{
    std::error_code ec;
    std::filesystem::remove(target, ec);
    std::filesystem::copy_file(source, target, ec);
}
} // namespace

TEST_CASE("a module rebuilt at the same path reloads its new code and keeps its state")
{
    ScratchDir scratch("module_reload");
    const std::filesystem::path live =
        scratch.dir /
        ("game_module" + std::filesystem::path(GE_TEST_MODULE_A).extension().string());
    replaceFile(GE_TEST_MODULE_A, live);

    GameModuleHost host;
    REQUIRE(host.load(live));
    REQUIRE(std::string(host.module()->name()) == "module-a");
    CHECK(stateOf(host) == std::vector<std::uint8_t>{'a'});

    // The build replaces the library at the same path. The old image must not
    // come back: GCC's STB_GNU_UNIQUE symbols keep it mapped after dlclose.
    replaceFile(GE_TEST_MODULE_B, live);
    REQUIRE(host.reload());
    CHECK(std::string(host.module()->name()) == "module-b");
    // Module b restored a's state.
    CHECK(stateOf(host) == (std::vector<std::uint8_t>{'b', 'a'}));
    CHECK(host.loadCount() == 2u);
}

TEST_CASE("a failed reload keeps the running module and its state")
{
    ScratchDir scratch("module_failed_reload");
    const std::filesystem::path live =
        scratch.dir /
        ("game_module" + std::filesystem::path(GE_TEST_MODULE_A).extension().string());
    replaceFile(GE_TEST_MODULE_A, live);

    GameModuleHost host;
    REQUIRE(host.load(live));

    // A half-written library: the reload fails and nothing changes.
    std::error_code ec;
    std::filesystem::remove(live, ec);
    std::ofstream(live, std::ios::binary) << "not a shared library";
    CHECK(!host.reload());
    CHECK(!host.lastError().empty());
    REQUIRE(host.isLoaded());
    CHECK(std::string(host.module()->name()) == "module-a");
    CHECK(host.loadCount() == 1u);

    // Once the build finishes, the reload carries the state that survived.
    replaceFile(GE_TEST_MODULE_B, live);
    REQUIRE(host.reload());
    CHECK(std::string(host.module()->name()) == "module-b");
    CHECK(stateOf(host) == (std::vector<std::uint8_t>{'b', 'a'}));
}
#endif

// ---------------------------------------------------------------------------
// Animation
// ---------------------------------------------------------------------------
namespace
{
animation::SkeletonPtr makeSkeleton()
{
    animation::SkeletonData data;
    data.jointNames = {"root", "spine"};
    data.jointParents = {-1, 0};
    data.restPoses.resize(2);
    data.restPoses[1].translation = glm::vec3(0.0f, 1.0f, 0.0f);
    std::string error;
    return animation::buildSkeleton(data, &error);
}

// A clip that moves the root `distance` along +X over `duration`, and puts the
// spine at `spineX` on X for its whole length.
animation::ClipPtr makeClip(const animation::Skeleton& skeleton, float distance, float duration,
                            float spineX)
{
    const animation::SkeletonData& skel = skeleton.data();
    animation::ClipData data;
    data.name = "clip";
    data.duration = duration;
    data.sampleRate = 30.0f;
    data.jointCount = skel.jointCount();
    data.sampleCount = static_cast<std::size_t>(duration * data.sampleRate) + 1;
    data.translations.resize(data.jointCount * data.sampleCount);
    data.rotations.resize(data.jointCount * data.sampleCount);
    data.scales.resize(data.jointCount * data.sampleCount);
    for (std::size_t joint = 0; joint < data.jointCount; ++joint) {
        for (std::size_t sample = 0; sample < data.sampleCount; ++sample) {
            const std::size_t index = joint * data.sampleCount + sample;
            const float t = static_cast<float>(sample) / static_cast<float>(data.sampleCount - 1);
            data.translations[index] = skel.restPoses[joint].translation;
            if (joint == 0) {
                data.translations[index].x += distance * t;
            } else {
                data.translations[index].x = spineX;
            }
            data.rotations[index] = skel.restPoses[joint].rotation;
            data.scales[index] = skel.restPoses[joint].scale;
        }
    }
    std::string error;
    return animation::buildClip(data, skeleton, &error);
}

bool near(float a, float b, float tolerance = 1e-3f)
{
    return std::abs(a - b) < tolerance;
}
} // namespace

TEST_CASE("root motion reports the displacement since the last update")
{
    animation::SkeletonPtr skeleton = makeSkeleton();
    REQUIRE(skeleton != nullptr);
    // 2 m over 1 s.
    animation::ClipPtr clip = makeClip(*skeleton, 2.0f, 1.0f, 0.0f);
    REQUIRE(clip != nullptr);
    animation::AnimationPlayerConfig config;
    config.extractRootMotion = true;
    animation::AnimationPlayer player(skeleton, config);
    player.play(clip, 1.0f, false);

    // Two 0.1 s updates move the root 0.4 m, not 0.2 + 0.4 m.
    player.update(0.1f);
    player.update(0.1f);
    CHECK(near(player.rootMotion().translation.x, 0.4f));

    // A finished clip stops producing motion.
    player.update(1.0f);
    player.consumeRootMotion();
    player.update(0.5f);
    CHECK(near(player.rootMotion().translation.x, 0.0f));
    CHECK(!player.rootMotion().hasMotion);
}

TEST_CASE("root motion of a looping clip carries across the loop")
{
    animation::SkeletonPtr skeleton = makeSkeleton();
    REQUIRE(skeleton != nullptr);
    animation::ClipPtr clip = makeClip(*skeleton, 2.0f, 1.0f, 0.0f);
    REQUIRE(clip != nullptr);
    animation::AnimationPlayerConfig config;
    config.extractRootMotion = true;
    animation::AnimationPlayer player(skeleton, config);
    player.play(clip, 1.0f, true);

    // 0.6 s then 0.6 s: the second update wraps, and the total is 2.4 m.
    player.update(0.6f);
    player.update(0.6f);
    CHECK(near(player.rootMotion().translation.x, 2.4f, 2e-3f));
}

TEST_CASE("a state transition with a blend time cross-fades the two poses")
{
    animation::SkeletonPtr skeleton = makeSkeleton();
    REQUIRE(skeleton != nullptr);
    animation::AnimationPlayer player(skeleton);
    animation::AnimationState idle;
    idle.name = "Idle";
    idle.clip = makeClip(*skeleton, 0.0f, 1.0f, 0.0f);
    idle.loop = true;
    animation::AnimationState run;
    run.name = "Run";
    run.clip = makeClip(*skeleton, 0.0f, 1.0f, 1.0f);
    run.loop = true;
    REQUIRE(idle.clip != nullptr);
    REQUIRE(run.clip != nullptr);
    player.addState(idle);
    player.addState(run);

    REQUIRE(player.setState("Idle", 0.0f));
    player.update(0.1f);
    animation::JointTransform spine;
    REQUIRE(player.jointTransform("spine", spine));
    CHECK(near(spine.translation.x, 0.0f));

    // A 1 s blend to Run: halfway through, the spine is halfway between.
    REQUIRE(player.setState("Run", 1.0f));
    player.update(0.5f);
    REQUIRE(player.jointTransform("spine", spine));
    CHECK(near(spine.translation.x, 0.5f, 0.02f));

    // At the end of the blend it is fully Run.
    player.update(0.6f);
    REQUIRE(player.jointTransform("spine", spine));
    CHECK(near(spine.translation.x, 1.0f));
}

// ---------------------------------------------------------------------------
// Physics
// ---------------------------------------------------------------------------
TEST_CASE("writing a body back to its entity removes the collider-centre offset")
{
    ECSManager ecs;
    Scene scene(ecs);
    const Entity crate = scene.createEntity("crate");
    scene.transform(crate)->setPosition(glm::dvec3(3.0, 5.0, 0.0));
    scene.updateTransforms();
    ColliderComponent collider;
    collider.shape = ColliderShape::Box;
    collider.center = glm::vec3(0.0f, 1.0f, 0.0f);
    collider.isStatic = false;
    ecs.addComponent<ColliderComponent>(crate, collider);

    physics::PhysicsWorld world;
    REQUIRE(world.buildFromScene(scene) == 1u);
    // No step: writing back must leave the entity where it was authored.
    world.syncToScene(scene, 1.0f);
    CHECK(glm::length(scene.transform(crate)->position() - glm::dvec3(3.0, 5.0, 0.0)) < 1e-4);
}

TEST_CASE("a body's collision mask decides what it collides with")
{
    physics::PhysicsWorld world;
    BodyDesc floor;
    floor.shape = physics::ShapeDesc::box(glm::vec3(20.0f, 0.5f, 20.0f));
    floor.layer = physics::ObjectLayer::Static;
    floor.position = glm::dvec3(0.0, -0.5, 0.0);
    world.createBody(floor);

    const auto dropBox = [&world](double x, physics::LayerMask mask) {
        BodyDesc box;
        box.shape = physics::ShapeDesc::box(glm::vec3(0.25f));
        box.motion = physics::MotionType::Dynamic;
        box.layer = physics::ObjectLayer::Dynamic;
        box.collisionMask = mask;
        box.position = glm::dvec3(x, 1.0, 0.0);
        box.startActive = true;
        return world.createBody(box);
    };
    const physics::LayerMask normal = physics::defaultCollisionMask(physics::ObjectLayer::Dynamic);
    const physics::LayerMask noStatic = normal & ~physics::layerBit(physics::ObjectLayer::Static);
    const std::uint32_t resting = dropBox(-2.0, normal);
    const std::uint32_t ghost = dropBox(0.0, noStatic);
    // Set after creation, through the setter.
    const std::uint32_t changed = dropBox(2.0, normal);
    world.setObjectLayer(changed, physics::ObjectLayer::Dynamic, noStatic);

    world.stepMultiple(120);
    const auto height = [&world](std::uint32_t body) {
        glm::dvec3 position(0.0);
        glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
        world.bodyTransform(body, position, rotation);
        return position.y;
    };
    CHECK(height(resting) > 0.0);
    CHECK(height(ghost) < -2.0);
    CHECK(height(changed) < -2.0);
}

// ---------------------------------------------------------------------------
// Audio
// ---------------------------------------------------------------------------
TEST_CASE("a clip at half the output rate plays at its own speed across blocks")
{
    auto backend = std::make_unique<audio::RecordingBackend>();
    audio::RecordingBackend* raw = backend.get();
    // A 24 kHz ramp: sample i holds i / 24000.
    audio::AudioBackend::DecodedClip clip;
    clip.sampleRate = 24000;
    clip.channels = 1;
    clip.frameCount = 24000;
    clip.samples.resize(24000);
    for (std::size_t i = 0; i < clip.samples.size(); ++i) {
        clip.samples[i] = static_cast<float>(i) / 24000.0f;
    }
    const assets::AssetGuid id = assets::AssetGuid::fromPathDeterministic("ramp");
    raw->addClip(id, std::move(clip));

    audio::AudioConfig config;
    config.sampleRate = 48000;
    config.channels = 1;
    config.blockFrames = 256;
    audio::AudioSystem system(std::move(backend), config);
    system.play2D(id, 1.0f);
    system.update(1.0f / 60.0f);
    system.update(1.0f / 60.0f);

    const std::vector<float>& out = raw->recorded();
    REQUIRE(out.size() >= 512u);
    // Within a block, one output frame is half a source frame.
    const float step = out[201] - out[200];
    REQUIRE(step > 0.0f);
    // The second block continues where the first ended instead of jumping back.
    CHECK(std::abs((out[256] - out[255]) - step) < step * 0.5f);
    // And 256 output frames span 128 source frames.
    CHECK(std::abs(out[256] / out[128] - 2.0f) < 0.02f);
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
TEST_CASE("global input bindings survive a save and load")
{
    InputMapping mapping;
    mapping.bindAction("Pause", {InputSource::key(Key::Escape)}, "");
    mapping.bindAxis("Strafe", {InputSource::key(Key::D)}, {InputSource::key(Key::A)}, {}, "");
    mapping.bindAction("Jump", {InputSource::key(Key::Space)}, "Gameplay");
    const std::string saved = mapping.serialize();

    InputMapping loaded;
    std::string error;
    REQUIRE(loaded.deserialize(saved, &error));
    CHECK(loaded.serialize() == saved);

    // A global binding works with no context pushed.
    InputDeviceState devices;
    devices.keys[static_cast<std::size_t>(Key::Escape)] = true;
    devices.keys[static_cast<std::size_t>(Key::D)] = true;
    loaded.update(devices, 1.0f / 60.0f);
    CHECK(loaded.action("Pause").held);
    CHECK(loaded.axis("Strafe") > 0.5f);
}

// ---------------------------------------------------------------------------
// Saves
// ---------------------------------------------------------------------------
TEST_CASE("a save that cannot reach its destination reports failure")
{
    ScratchDir scratch("save_fallback");
    // A directory where the save should go: the rename fails, and so does the
    // fallback copy.
    const std::filesystem::path path = scratch.dir / "slot0.gesave";
    std::filesystem::create_directories(path);

    SaveGame save;
    std::string error;
    CHECK(!writeSaveFile(path, save, &error));
    CHECK(!error.empty());
    CHECK(std::filesystem::is_directory(path));
}
