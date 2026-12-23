// tests/regression_tests.cpp
// Regressions found in review of the M0-M2 branch. Each test failed before its
// fix: Euler angle axes, transform hierarchy refresh and composition, asset
// roots with a trailing separator, input edges across fixed steps, and an
// exception escaping a system update.
#include "core/Scene.h"
#include "core/asset_path.h"
#include "core/frame_clock.h"
#include "core/input.h"
#include "ecs/ECSManager.h"
#include "testing_framework.h"

#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define GE_REGRESSION_GETPID _getpid
#else
#include <unistd.h>
#define GE_REGRESSION_GETPID getpid
#endif

using namespace ge;

namespace
{

// Converts explicitly, so float operands do not trip -Wdouble-promotion.
template <typename A, typename B>
bool approx(A a, B b, double tolerance = 1e-5)
{
    return std::abs(static_cast<double>(a) - static_cast<double>(b)) <= tolerance;
}

bool approx(const glm::vec4& v, double x, double y, double z, double tolerance = 1e-5)
{
    return approx(v.x, x, tolerance) && approx(v.y, y, tolerance) && approx(v.z, z, tolerance);
}

bool approx(const WorldPosition& v, double x, double y, double z, double tolerance = 1e-5)
{
    return approx(v.x, x, tolerance) && approx(v.y, y, tolerance) && approx(v.z, z, tolerance);
}

const glm::vec4 kOrigin(0.0f, 0.0f, 0.0f, 1.0f);

// root (rotated 90 degrees about +Y) -> mid (+1 x) -> leaf (+1 x). The rotation
// makes the result depend on the order the chain is composed in.
struct Chain {
    ECSManager ecs;
    Scene scene{ecs};
    Entity root = scene.createEntity("root");
    Entity mid = scene.createEntity("mid");
    Entity leaf = scene.createEntity("leaf");

    Chain()
    {
        scene.setParent(mid, root);
        scene.setParent(leaf, mid);
        scene.transform(root)->setRotation(
            glm::angleAxis(glm::half_pi<float>(), glm::vec3(0.0f, 1.0f, 0.0f)));
        scene.transform(mid)->setPosition(WorldPosition(1.0, 0.0, 0.0));
        scene.transform(leaf)->setPosition(WorldPosition(1.0, 0.0, 0.0));
    }

    // root * mid * leaf, built directly from the local matrices.
    glm::vec4 expectedLeaf()
    {
        return scene.transform(root)->localMatrix() * scene.transform(mid)->localMatrix() *
               scene.transform(leaf)->localMatrix() * kOrigin;
    }
};

struct ScratchRoot {
    std::filesystem::path path;
    ScratchRoot(const ScratchRoot&) = delete;
    ScratchRoot& operator=(const ScratchRoot&) = delete;
    ScratchRoot(ScratchRoot&&) = delete;
    ScratchRoot& operator=(ScratchRoot&&) = delete;
    ScratchRoot()
    {
        path = std::filesystem::temp_directory_path() /
               ("ge_regression_root_" + std::to_string(GE_REGRESSION_GETPID()));
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
        std::ofstream(path / "a.txt") << "x";
    }
    ~ScratchRoot()
    {
        AssetRoot::set({});
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

class ThrowingSystem final : public System
{
public:
    void update(float /*deltaTime*/, const std::set<Entity>& /*entities*/) override
    {
        ++calls;
        if (ecs != nullptr && ecs->isAlive(victim)) {
            ecs->destroyEntity(victim); // deferred: a pass is in progress
        }
        if (throwNext) {
            throwNext = false;
            throw std::runtime_error("system failure");
        }
    }

    ECSManager* ecs = nullptr;
    Entity victim{};
    bool throwNext = false;
    int calls = 0;
};

} // namespace

// --- Transform::setEulerAngles ---------------------------------------------

TEST_CASE("setEulerAngles keeps pitch on the X axis and round-trips")
{
    Transform transform;
    transform.setEulerAngles(glm::vec3(0.5f, 0.0f, 0.0f));
    const glm::vec3 angles = transform.eulerAngles();
    CHECK(approx(angles.x, 0.5) && approx(angles.y, 0.0) && approx(angles.z, 0.0));

    // A pitch tilts the forward axis (-Z) toward +Y; a roll would leave it alone.
    const glm::vec3 forward = transform.rotation() * glm::vec3(0.0f, 0.0f, -1.0f);
    CHECK(approx(forward.y, std::sin(0.5), 1e-4));
    CHECK(approx(forward.x, 0.0));

    const glm::vec3 samples[] = {glm::vec3(0.3f, -0.7f, 1.1f), glm::vec3(-1.2f, 0.4f, -0.2f),
                                 glm::vec3(2.0f, 1.0f, -2.5f)};
    for (const glm::vec3& sample : samples) {
        transform.setEulerAngles(sample);
        const glm::vec3 back = transform.eulerAngles();
        CHECK(approx(back.x, sample.x, 1e-4) && approx(back.y, sample.y, 1e-4) &&
              approx(back.z, sample.z, 1e-4));
    }
}

// --- Scene hierarchy ---------------------------------------------------------

TEST_CASE("one updateTransforms call refreshes a whole moved subtree")
{
    Chain chain;
    chain.scene.updateTransforms();
    CHECK(approx(chain.scene.transform(chain.leaf)->worldMatrix() * kOrigin, 0.0, 0.0, -2.0));

    chain.scene.transform(chain.root)->setPosition(WorldPosition(5.0, 0.0, 0.0));
    // root, mid and leaf are all recomposed by the same call.
    CHECK(chain.scene.updateTransforms() == 3);
    CHECK(approx(chain.scene.transform(chain.leaf)->worldMatrix() * kOrigin, 5.0, 0.0, -2.0));
    CHECK(approx(chain.expectedLeaf(), 5.0, 0.0, -2.0));
    CHECK(chain.scene.updateTransforms() == 0);
}

TEST_CASE("worldMatrix between update passes composes ancestors root first")
{
    Chain chain;
    chain.scene.updateTransforms();
    chain.scene.transform(chain.root)->setPosition(WorldPosition(5.0, 0.0, 0.0));

    // No update pass yet, so this takes the on-demand composition path.
    const glm::vec4 onDemand = chain.scene.worldMatrix(chain.leaf) * kOrigin;
    const glm::vec4 expected = chain.expectedLeaf();
    CHECK(approx(onDemand, static_cast<double>(expected.x), static_cast<double>(expected.y),
                 static_cast<double>(expected.z)));
    CHECK(approx(onDemand, 5.0, 0.0, -2.0));
}

TEST_CASE("worldPosition follows ancestor rotation and scale")
{
    Chain chain;
    chain.scene.updateTransforms();
    CHECK(approx(chain.scene.worldPosition(chain.leaf), 0.0, 0.0, -2.0));

    // The uncached path, queried before the next update pass.
    chain.scene.transform(chain.root)->setPosition(WorldPosition(5.0, 0.0, 0.0));
    CHECK(approx(chain.scene.worldPosition(chain.leaf), 5.0, 0.0, -2.0));

    ECSManager ecs;
    Scene scene(ecs);
    const Entity parent = scene.createEntity("parent");
    const Entity child = scene.createEntity("child");
    scene.setParent(child, parent);
    scene.transform(parent)->setScale(glm::vec3(2.0f));
    scene.transform(child)->setPosition(WorldPosition(1.0, 0.0, 0.0));
    scene.updateTransforms();
    // Matches the world matrix's translation: the parent's scale applies.
    CHECK(approx(scene.worldPosition(child), 2.0, 0.0, 0.0));
    CHECK(approx(scene.worldMatrix(child) * kOrigin, 2.0, 0.0, 0.0));
}

// --- AssetRoot -----------------------------------------------------------------

TEST_CASE("an asset root written with a trailing separator still resolves its assets")
{
    ScratchRoot scratch;
    std::filesystem::path resolved;

    AssetRoot::set(scratch.path / ""); // "<root>/"
    CHECK(AssetRoot::resolve("a.txt", resolved));
    CHECK(std::filesystem::exists(resolved));
    // Traversal is still rejected with the trailing separator in place.
    CHECK(!AssetRoot::resolve("../a.txt", resolved));
    CHECK(!AssetRoot::resolve("x/../../a.txt", resolved));

    AssetRoot::set(scratch.path);
    CHECK(AssetRoot::resolve("a.txt", resolved));
}

// --- Input across fixed steps ----------------------------------------------------

TEST_CASE("a press in a frame that runs no fixed update reaches the next update once")
{
    Input input;
    input.onKeyPress(Key::Space);
    input.newFrame();                        // this frame ran no fixed update
    CHECK(!input.wasKeyPressed(Key::Space)); // the frame view has moved on

    {
        const Input::FixedStepScope step(input);
        CHECK(input.wasKeyPressed(Key::Space));
    }
    {
        // A second update in the same frame must not see the press again.
        const Input::FixedStepScope step(input);
        CHECK(!input.wasKeyPressed(Key::Space));
    }
    CHECK(input.isKeyDown(Key::Space));
    CHECK(!input.inFixedStep());
}

TEST_CASE("a fixed step sees taps, motion and text accumulated since the previous step")
{
    Input input;
    input.onMouseMove(10.0, 0.0);
    input.newFrame();
    input.onMouseMove(25.0, 5.0);
    input.onKeyPress(Key::A);
    input.onKeyRelease(Key::A);
    input.onTextInput('h');
    input.onTextInput('i');
    input.onMouseScroll(0.0, 1.5);
    input.newFrame();

    {
        const Input::FixedStepScope step(input);
        CHECK(input.mouseDelta().first == 25.0 && input.mouseDelta().second == 5.0);
        CHECK(input.wasKeyPressed(Key::A) && input.wasKeyReleased(Key::A));
        CHECK(!input.isKeyDown(Key::A));
        CHECK(input.textInput() == "hi");
        CHECK(input.scrollDelta().second == 1.5);
    }
    {
        const Input::FixedStepScope step(input);
        CHECK(input.mouseDelta().first == 0.0 && input.mouseDelta().second == 0.0);
        CHECK(!input.wasKeyPressed(Key::A) && input.textInput().empty());
    }
}

TEST_CASE("frame queries outside a fixed step keep their per-frame meaning")
{
    Input input;
    input.onKeyPress(Key::Enter);
    {
        const Input::FixedStepScope step(input); // consumes the fixed-step copy only
        CHECK(input.wasKeyPressed(Key::Enter));
    }
    CHECK(input.wasKeyPressed(Key::Enter)); // still this frame's press
    input.newFrame();
    CHECK(!input.wasKeyPressed(Key::Enter));

    // Focus loss clears both views.
    input.onKeyPress(Key::Escape);
    input.reset();
    const Input::FixedStepScope step(input);
    CHECK(!input.wasKeyPressed(Key::Escape));
}

TEST_CASE("captured cursor motion is reported as raw mouse motion")
{
    Input input;
    input.onMouseMove(400.0, 300.0);
    input.newFrame();
    input.setCursorCaptured(true);
    input.onMouseMove(400.0, 300.0); // first position after the capture change
    input.onMouseMove(410.0, 295.0);
    CHECK(input.rawMouseDelta().first == 10.0 && input.rawMouseDelta().second == -5.0);
    CHECK(input.mouseDelta().first == 10.0 && input.mouseDelta().second == -5.0);
    {
        const Input::FixedStepScope step(input);
        CHECK(input.rawMouseDelta().first == 10.0 && input.rawMouseDelta().second == -5.0);
    }
    input.newFrame();
    CHECK(input.rawMouseDelta().first == 0.0 && input.rawMouseDelta().second == 0.0);

    // Released: cursor motion is ordinary motion again, not raw motion.
    input.setCursorCaptured(false);
    input.onMouseMove(200.0, 100.0);
    input.onMouseMove(203.0, 104.0);
    CHECK(input.mouseDelta().first == 3.0 && input.mouseDelta().second == 4.0);
    CHECK(input.rawMouseDelta().first == 0.0 && input.rawMouseDelta().second == 0.0);
}

TEST_CASE("the cursor jump when capture changes is not reported as motion")
{
    Input input;
    input.onMouseMove(900.0, 700.0);
    input.newFrame();
    // Disabling the cursor moves it, so the first position afterwards is a jump.
    input.setCursorCaptured(true);
    input.onMouseMove(640.0, 360.0);
    CHECK(input.mouseDelta().first == 0.0 && input.mouseDelta().second == 0.0);
    CHECK(input.rawMouseDelta().first == 0.0 && input.rawMouseDelta().second == 0.0);
    input.onMouseMove(642.0, 361.0);
    CHECK(input.rawMouseDelta().first == 2.0 && input.rawMouseDelta().second == 1.0);
}

// --- ECSManager::updateSystems ------------------------------------------------------

TEST_CASE("a system that throws does not wedge the ECS")
{
    ECSManager ecs;
    ThrowingSystem* system = ecs.registerSystem<ThrowingSystem>();
    ecs.setSystemSignature<ThrowingSystem, Transform>();
    const Entity member = ecs.createEntity();
    ecs.addComponent<Transform>(member);
    const Entity victim = ecs.createEntity();
    system->ecs = &ecs;
    system->victim = victim;
    system->throwNext = true;

    bool threw = false;
    try {
        ecs.updateSystems(0.016f);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(!ecs.isUpdating());
    CHECK(ecs.isAlive(victim)); // its destroy is still queued

    ecs.updateSystems(0.016f);
    CHECK(system->calls == 2); // the pass ran instead of being refused as re-entrant
    CHECK(!ecs.isAlive(victim));
}

// --- System order and late registration -------------------------------------

namespace
{

std::vector<int> g_updateLog;

template <int N>
class OrderedSystem final : public System
{
public:
    void update(float /*deltaTime*/, const std::set<Entity>& /*entities*/) override
    {
        g_updateLog.push_back(N);
    }
};

class MemberCountingSystem final : public System
{
public:
    void update(float /*deltaTime*/, const std::set<Entity>& entities) override
    {
        lastMemberCount = entities.size();
        ++passes;
    }
    std::size_t lastMemberCount = 0;
    int passes = 0;
};

template <int N>
void registerOrdered(ECSManager& ecs)
{
    ecs.registerSystem<OrderedSystem<N>>();
    ecs.setSystemSignature<OrderedSystem<N>, Transform>();
}

} // namespace

TEST_CASE("systems update in the order they were registered")
{
    ECSManager ecs;
    const Entity entity = ecs.createEntity();
    ecs.addComponent<Transform>(entity);

    // A scrambled order, so a hash-map iteration order cannot match by luck.
    registerOrdered<5>(ecs);
    registerOrdered<2>(ecs);
    registerOrdered<7>(ecs);
    registerOrdered<0>(ecs);
    registerOrdered<3>(ecs);
    registerOrdered<6>(ecs);
    registerOrdered<1>(ecs);
    registerOrdered<4>(ecs);
    registerOrdered<2>(ecs); // a duplicate registration does not run it twice

    g_updateLog.clear();
    ecs.updateSystems(0.016f);
    CHECK((g_updateLog == std::vector<int>{5, 2, 7, 0, 3, 6, 1, 4}));
}

TEST_CASE("a signature set before its system is registered covers existing entities")
{
    ECSManager ecs;
    for (int i = 0; i < 3; ++i) {
        ecs.addComponent<Transform>(ecs.createEntity());
    }

    ecs.setSystemSignature<MemberCountingSystem, Transform>();
    MemberCountingSystem* system = ecs.registerSystem<MemberCountingSystem>();
    ecs.updateSystems(0.016f);
    CHECK(system->passes == 1);
    CHECK(system->lastMemberCount == 3);

    // Membership keeps tracking after registration.
    ecs.addComponent<Transform>(ecs.createEntity());
    ecs.updateSystems(0.016f);
    CHECK(system->lastMemberCount == 4);
}

// --- FrameClock::restart --------------------------------------------------------

TEST_CASE("a restarted clock does not count its epoch as the first frame")
{
    // A steady clock reports seconds since an unspecified epoch: system uptime
    // on Linux. Measured from zero, the first frame clamped to maxElapsed and
    // ran eight fixed steps at once.
    FrameClock clock(1.0 / 60.0, 0.25, 8);
    clock.restart(5000.0);
    clock.beginFrame(5000.0);
    FrameClock::FrameStep step = clock.endFrame();
    CHECK(step.steps == 0);
    CHECK(clock.discardedSteps() == 0);

    clock.beginFrame(5000.0 + 1.0 / 60.0 + 1e-9);
    step = clock.endFrame();
    CHECK(step.steps == 1);
    CHECK(clock.discardedSteps() == 0);

    // Restarting also drops banked time, so a second run() starts clean.
    clock.beginFrame(5000.0 + 1.5 / 60.0);
    clock.restart(6000.0);
    clock.beginFrame(6000.0);
    CHECK(clock.endFrame().steps == 0);
}
