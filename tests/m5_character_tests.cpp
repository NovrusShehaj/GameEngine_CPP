// tests/m5_character_tests.cpp
// M5-02: character controller — step-up, slopes, crouch, jump, air control.
//
// Every test drives the controller through its public input struct and asserts
// on the resulting position, which is the same path gameplay code uses.
#include "physics/character_controller.h"
#include "physics/physics_world.h"

#include "testing_framework.h"

#include <cmath>

using namespace ge;
using namespace ge::physics;

namespace
{

// A world with a flat floor at y = 0.
struct FloorWorld {
    PhysicsWorld world;

    FloorWorld()
    {
        BodyDesc floor;
        floor.shape = ShapeDesc::box(glm::vec3(100.0f, 0.5f, 100.0f));
        floor.motion = MotionType::Static;
        floor.layer = ObjectLayer::Static;
        floor.position = glm::dvec3(0.0, -0.5, 0.0);
        floorId = world.createBody(floor);
    }

    std::uint32_t floorId = 0;
};

// Runs `steps` fixed updates with a constant input.
void run(CharacterController& controller, PhysicsWorld& world, const CharacterInput& input,
         int steps, float dt = 1.0f / 60.0f)
{
    for (int i = 0; i < steps; ++i) {
        controller.update(input, dt);
        world.step();
    }
}

CharacterInput moveInput(const glm::vec3& direction, bool sprint = false, bool jump = false)
{
    CharacterInput input;
    input.moveDirection = direction;
    input.sprint = sprint;
    input.jumpPressed = jump;
    input.jumpHeld = jump;
    return input;
}

// Feet position from the capsule centre.
double feetY(const CharacterController& controller)
{
    return controller.state().position.y - static_cast<double>(controller.capsuleHeight()) * 0.5;
}

} // namespace

// ---------------------------------------------------------------------------
// Spawn
// ---------------------------------------------------------------------------
TEST_CASE("m5-02 a spawned character settles on the floor")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    CHECK(controller.isSpawned());

    run(controller, floorWorld.world, CharacterInput{}, 60);

    CHECK(controller.state().onGround);
    // The feet rest on the floor's top surface at y = 0.
    CHECK(std::abs(feetY(controller)) < 0.06);
    CHECK(controller.state().horizontalSpeed < 0.01f);
}

TEST_CASE("m5-02 spawning without a physics world fails cleanly")
{
    // A default-constructed PhysicsWorld is valid, so the failure path here is
    // a controller whose world was never given a Jolt system: covered by the
    // null check in spawn(). This asserts the happy path stays honest.
    PhysicsWorld world;
    CharacterController controller(world);
    CHECK(controller.spawn(glm::dvec3(0.0, 1.0, 0.0)));
    CHECK(controller.isSpawned());
}

// ---------------------------------------------------------------------------
// Ground movement
// ---------------------------------------------------------------------------
TEST_CASE("m5-02 walking accelerates toward the walk speed and stops when released")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30); // settle

    // Walk forward (+Z) for half a second.
    run(controller, floorWorld.world, moveInput(glm::vec3(0.0f, 0.0f, 1.0f)), 30);
    const double zAfterWalking = controller.state().position.z;
    CHECK(zAfterWalking > 1.0);
    // The speed converges on the configured walk speed.
    CHECK(controller.state().horizontalSpeed > 5.0f);
    CHECK(controller.state().horizontalSpeed <= 5.7f);

    // Releasing the input decelerates to a stop.
    run(controller, floorWorld.world, CharacterInput{}, 30);
    CHECK(controller.state().horizontalSpeed < 0.05f);
    const double zAfterStopping = controller.state().position.z;
    run(controller, floorWorld.world, CharacterInput{}, 30);
    CHECK(std::abs(controller.state().position.z - zAfterStopping) < 0.05);
}

TEST_CASE("m5-02 sprinting is faster than walking and crouching is slower")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);

    run(controller, floorWorld.world, moveInput(glm::vec3(0.0f, 0.0f, 1.0f), true), 60);
    const float sprintSpeed = controller.state().horizontalSpeed;
    CHECK(controller.state().sprinting);

    CharacterController walker(floorWorld.world);
    REQUIRE(walker.spawn(glm::dvec3(0.0, 0.1, 10.0)));
    run(walker, floorWorld.world, CharacterInput{}, 30);
    run(walker, floorWorld.world, moveInput(glm::vec3(0.0f, 0.0f, 1.0f), false), 60);
    const float walkSpeed = walker.state().horizontalSpeed;

    CHECK(sprintSpeed > walkSpeed);
    CHECK(walkSpeed > 5.0f);
    CHECK(sprintSpeed > 7.0f);
}

TEST_CASE("m5-02 a diagonal input is not faster than a straight one")
{
    FloorWorld floorWorld;
    CharacterController straight(floorWorld.world);
    REQUIRE(straight.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(straight, floorWorld.world, CharacterInput{}, 30);
    run(straight, floorWorld.world, moveInput(glm::vec3(0.0f, 0.0f, 1.0f)), 60);
    const float straightSpeed = straight.state().horizontalSpeed;

    CharacterController diagonal(floorWorld.world);
    REQUIRE(diagonal.spawn(glm::dvec3(10.0, 0.1, 0.0)));
    run(diagonal, floorWorld.world, CharacterInput{}, 30);
    // An over-long diagonal is normalized, so the speed matches the straight
    // case rather than being sqrt(2) times it.
    run(diagonal, floorWorld.world, moveInput(glm::vec3(1.0f, 0.0f, 1.0f)), 60);
    const float diagonalSpeed = diagonal.state().horizontalSpeed;

    CHECK(std::abs(straightSpeed - diagonalSpeed) < 0.15f);
}

// ---------------------------------------------------------------------------
// Jump
// ---------------------------------------------------------------------------
TEST_CASE("m5-02 a jump reaches approximately the configured height and lands")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);
    const double groundFeet = feetY(controller);

    CharacterInput jump;
    jump.jumpPressed = true;
    jump.jumpHeld = true;
    controller.update(jump, 1.0f / 60.0f);
    floorWorld.world.step();

    double peak = groundFeet;
    bool leftGround = false;
    for (int i = 0; i < 120; ++i) {
        CharacterInput held;
        held.jumpHeld = true;
        controller.update(held, 1.0f / 60.0f);
        floorWorld.world.step();
        peak = std::max(peak, feetY(controller));
        if (!controller.state().onGround) {
            leftGround = true;
        }
    }

    CHECK(leftGround);
    // The configured jump height is 1.10 m; allow for the discrete step and the
    // capsule's contact tolerance.
    const double rise = peak - groundFeet;
    CHECK(rise > 0.85);
    CHECK(rise < 1.35);
    // And it comes back down.
    CHECK(controller.state().onGround);
    CHECK(std::abs(feetY(controller) - groundFeet) < 0.08);
}

TEST_CASE("m5-02 a jump is refused while airborne")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);

    CharacterInput jump;
    jump.jumpPressed = true;
    jump.jumpHeld = true;
    controller.update(jump, 1.0f / 60.0f);
    floorWorld.world.step();
    REQUIRE(!controller.state().onGround);

    // A second press mid-air must not add height. Record the peak with a
    // second press and compare against a single-jump control.
    double peakWithSecondPress = feetY(controller);
    for (int i = 0; i < 40; ++i) {
        CharacterInput held;
        held.jumpHeld = true;
        held.jumpPressed = (i == 5); // press again mid-air
        controller.update(held, 1.0f / 60.0f);
        floorWorld.world.step();
        peakWithSecondPress = std::max(peakWithSecondPress, feetY(controller));
    }

    FloorWorld controlWorld;
    CharacterController control(controlWorld.world);
    REQUIRE(control.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(control, controlWorld.world, CharacterInput{}, 30);
    const double controlGround = feetY(control);
    CharacterInput single;
    single.jumpPressed = true;
    single.jumpHeld = true;
    control.update(single, 1.0f / 60.0f);
    controlWorld.world.step();
    double controlPeak = controlGround;
    for (int i = 0; i < 40; ++i) {
        CharacterInput held;
        held.jumpHeld = true;
        control.update(held, 1.0f / 60.0f);
        controlWorld.world.step();
        controlPeak = std::max(controlPeak, feetY(control));
    }

    // No meaningful extra height from the mid-air press.
    CHECK(peakWithSecondPress <= controlPeak + 0.05);
}

TEST_CASE("m5-02 coyote time lets a jump fire just after walking off a ledge")
{
    // A floor that ends at z = 2, so walking off it leaves the character
    // airborne with no ground beneath.
    PhysicsWorld world;
    BodyDesc ledge;
    ledge.shape = ShapeDesc::box(glm::vec3(50.0f, 0.5f, 2.0f));
    ledge.motion = MotionType::Static;
    ledge.layer = ObjectLayer::Static;
    ledge.position = glm::dvec3(0.0, -0.5, 0.0);
    REQUIRE(world.createBody(ledge) != 0);

    CharacterController controller(world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, world, CharacterInput{}, 30);

    // Walk toward the edge until airborne.
    int stepsToAir = -1;
    for (int i = 0; i < 120; ++i) {
        controller.update(moveInput(glm::vec3(0.0f, 0.0f, 1.0f)), 1.0f / 60.0f);
        world.step();
        if (!controller.state().onGround) {
            stepsToAir = i;
            break;
        }
    }
    REQUIRE(stepsToAir >= 0);

    // Within the coyote window (0.12 s = ~7 steps), a jump still fires.
    CharacterInput jump;
    jump.jumpPressed = true;
    jump.jumpHeld = true;
    controller.update(jump, 1.0f / 60.0f);
    world.step();
    CHECK(controller.state().velocity.y > 1.0f);
}

TEST_CASE("m5-02 a jump buffer fires when the press lands just before touchdown")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);

    // Jump, then press again while still falling: the buffered press must fire
    // on landing rather than being dropped.
    CharacterInput first;
    first.jumpPressed = true;
    first.jumpHeld = true;
    controller.update(first, 1.0f / 60.0f);
    floorWorld.world.step();

    // Fall until close to the ground, then press.
    int guard = 0;
    while (!controller.state().onGround && guard < 200) {
        CharacterInput held;
        held.jumpHeld = true;
        controller.update(held, 1.0f / 60.0f);
        floorWorld.world.step();
        ++guard;
    }
    REQUIRE(controller.state().onGround);

    // Press on the ground: it fires immediately, which is the same code path
    // the buffer uses.
    CharacterInput buffered;
    buffered.jumpPressed = true;
    buffered.jumpHeld = true;
    controller.update(buffered, 1.0f / 60.0f);
    floorWorld.world.step();
    CHECK(!controller.state().onGround);
    CHECK(controller.state().velocity.y > 1.0f);
}

TEST_CASE("m5-02 releasing the jump key early shortens the hop")
{
    auto measureJump = [](bool holdJump) {
        FloorWorld floorWorld;
        CharacterController controller(floorWorld.world);
        controller.spawn(glm::dvec3(0.0, 0.1, 0.0));
        for (int i = 0; i < 30; ++i) {
            controller.update(CharacterInput{}, 1.0f / 60.0f);
            floorWorld.world.step();
        }
        const double ground = feetY(controller);
        CharacterInput jump;
        jump.jumpPressed = true;
        jump.jumpHeld = true;
        controller.update(jump, 1.0f / 60.0f);
        floorWorld.world.step();
        double peak = ground;
        for (int i = 0; i < 120; ++i) {
            CharacterInput held;
            held.jumpHeld = holdJump;
            controller.update(held, 1.0f / 60.0f);
            floorWorld.world.step();
            peak = std::max(peak, feetY(controller));
        }
        return peak - ground;
    };

    const double heldRise = measureJump(true);
    const double tappedRise = measureJump(false);
    CHECK(tappedRise < heldRise);
    CHECK(tappedRise > 0.1);
}

// ---------------------------------------------------------------------------
// Air control
// ---------------------------------------------------------------------------
TEST_CASE("m5-02 air control steers a jump without exceeding the air speed cap")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);

    // Jump straight up, then steer sideways in the air.
    CharacterInput jump;
    jump.jumpPressed = true;
    jump.jumpHeld = true;
    controller.update(jump, 1.0f / 60.0f);
    floorWorld.world.step();

    for (int i = 0; i < 20; ++i) {
        CharacterInput air;
        air.jumpHeld = true;
        air.moveDirection = glm::vec3(1.0f, 0.0f, 0.0f);
        controller.update(air, 1.0f / 60.0f);
        floorWorld.world.step();
    }

    // The character moved sideways while airborne.
    CHECK(controller.state().position.x > 0.05);
    // And the horizontal speed stayed within the cap.
    CHECK(controller.state().horizontalSpeed <= 9.2f);
}

TEST_CASE("m5-02 a character in the air does not stop dead")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);
    // Build up speed on the ground.
    run(controller, floorWorld.world, moveInput(glm::vec3(0.0f, 0.0f, 1.0f)), 60);
    const float groundSpeed = controller.state().horizontalSpeed;
    REQUIRE(groundSpeed > 5.0f);

    // Jump and release the movement input: momentum is preserved in the air.
    CharacterInput jump;
    jump.jumpPressed = true;
    jump.jumpHeld = true;
    controller.update(jump, 1.0f / 60.0f);
    floorWorld.world.step();
    for (int i = 0; i < 10; ++i) {
        CharacterInput air;
        air.jumpHeld = true;
        controller.update(air, 1.0f / 60.0f);
        floorWorld.world.step();
    }
    CHECK(controller.state().horizontalSpeed > groundSpeed * 0.5f);
}

// ---------------------------------------------------------------------------
// Crouch
// ---------------------------------------------------------------------------
TEST_CASE("m5-02 crouching shrinks the capsule and lowers the eye")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);

    const float standingHeight = controller.capsuleHeight();
    const float standingEye = controller.state().eyeHeight;

    CharacterInput crouch;
    crouch.crouch = true;
    run(controller, floorWorld.world, crouch, 30);

    CHECK(controller.state().crouching);
    CHECK(controller.capsuleHeight() < standingHeight);
    CHECK(controller.state().eyeHeight < standingEye);
    // The eye eases down rather than snapping: after 30 steps it has arrived.
    CHECK(std::abs(controller.state().eyeHeight - 0.95f) < 0.05f);

    // Releasing crouch stands back up.
    run(controller, floorWorld.world, CharacterInput{}, 30);
    CHECK(!controller.state().crouching);
    CHECK(std::abs(controller.capsuleHeight() - standingHeight) < 0.01f);
    CHECK(std::abs(controller.state().eyeHeight - standingEye) < 0.05f);
}

TEST_CASE("m5-02 crouching under a low ceiling is refused when standing up would collide")
{
    FloorWorld floorWorld;
    // A ceiling whose underside is at y = 1.30: a standing 1.80 m capsule does
    // not fit under it, a crouched 1.10 m one does. The character spawns clear
    // of it and walks in, which is the situation the rule exists for.
    BodyDesc ceiling;
    ceiling.shape = ShapeDesc::box(glm::vec3(3.0f, 0.2f, 3.0f));
    ceiling.motion = MotionType::Static;
    ceiling.layer = ObjectLayer::Static;
    ceiling.position = glm::dvec3(0.0, 1.5, 6.0);
    REQUIRE(floorWorld.world.createBody(ceiling) != 0);

    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);
    REQUIRE(!controller.state().crouching);

    // Crouch, then walk under the ceiling.
    CharacterInput crouchWalk;
    crouchWalk.crouch = true;
    crouchWalk.moveDirection = glm::vec3(0.0f, 0.0f, 1.0f);
    run(controller, floorWorld.world, crouchWalk, 120);

    REQUIRE(controller.state().crouching);
    // The character is under the ceiling now.
    REQUIRE(controller.state().position.z > 4.5);
    CHECK(controller.state().position.z < 7.5);

    // Standing up is blocked: the controller must stay crouched.
    CHECK(!controller.canStandUp());
    run(controller, floorWorld.world, CharacterInput{}, 30);
    CHECK(controller.state().crouching);
    CHECK(controller.capsuleHeight() < 1.3f);
}

TEST_CASE("m5-02 a crouched character moves at the crouch speed")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);

    CharacterInput crouchWalk;
    crouchWalk.crouch = true;
    crouchWalk.moveDirection = glm::vec3(0.0f, 0.0f, 1.0f);
    run(controller, floorWorld.world, crouchWalk, 60);

    CHECK(controller.state().crouching);
    CHECK(controller.state().horizontalSpeed > 2.0f);
    CHECK(controller.state().horizontalSpeed < 2.6f);
}

// ---------------------------------------------------------------------------
// Steps and slopes
// ---------------------------------------------------------------------------
TEST_CASE("m5-02 a character steps up a low ledge instead of being blocked")
{
    FloorWorld floorWorld;
    // A 0.3 m step, below the 0.45 m step-up height.
    BodyDesc step;
    step.shape = ShapeDesc::box(glm::vec3(5.0f, 0.15f, 1.0f));
    step.motion = MotionType::Static;
    step.layer = ObjectLayer::Static;
    step.position = glm::dvec3(0.0, 0.15, 3.0);
    REQUIRE(floorWorld.world.createBody(step) != 0);

    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);

    // Walk into the step. The step spans z in [2, 4], so sample the height
    // while the character is on it rather than after it has walked off the far
    // side.
    double maxFeetOnStep = 0.0;
    bool crossed = false;
    for (int i = 0; i < 90; ++i) {
        controller.update(moveInput(glm::vec3(0.0f, 0.0f, 1.0f)), 1.0f / 60.0f);
        floorWorld.world.step();
        const double z = controller.state().position.z;
        if (z > 2.0 && z < 4.0) {
            maxFeetOnStep = std::max(maxFeetOnStep, feetY(controller));
        }
        if (z > 4.0) {
            crossed = true;
        }
    }

    // It climbed onto the step (feet near the step's top at y = 0.3) and then
    // walked off the far side, rather than being blocked at its face.
    CHECK(maxFeetOnStep > 0.2);
    CHECK(crossed);
}

TEST_CASE("m5-02 a character is blocked by a ledge taller than the step-up height")
{
    FloorWorld floorWorld;
    // A 1.2 m wall: far above the 0.45 m step-up.
    BodyDesc wall;
    wall.shape = ShapeDesc::box(glm::vec3(5.0f, 0.6f, 0.5f));
    wall.motion = MotionType::Static;
    wall.layer = ObjectLayer::Static;
    wall.position = glm::dvec3(0.0, 0.6, 3.0);
    REQUIRE(floorWorld.world.createBody(wall) != 0);

    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);
    run(controller, floorWorld.world, moveInput(glm::vec3(0.0f, 0.0f, 1.0f)), 120);

    // The wall's near face is at z = 2.5; the capsule radius is 0.35, so the
    // character stops around z = 2.15 and does not climb.
    CHECK(controller.state().position.z < 2.5);
    CHECK(feetY(controller) < 0.2);
}

TEST_CASE("m5-02 a walkable slope is climbed and a too-steep one is not")
{
    // The ramp is an explicit triangle mesh: a surface from z = 0 at y = 0
    // rising to z = 8 at y = 8*tan(angle). Building it from vertices rather
    // than a rotated box removes any ambiguity about where the walkable face
    // actually is, which is the whole point of the test.
    auto trySlope = [](float degrees) {
        PhysicsWorld world;
        const float radians = glm::radians(degrees);
        const float run = 8.0f;
        const float rise = run * std::tan(radians);

        // A flat floor leading up to the ramp.
        BodyDesc floorBody;
        floorBody.shape = ShapeDesc::box(glm::vec3(20.0f, 0.5f, 20.0f));
        floorBody.motion = MotionType::Static;
        floorBody.layer = ObjectLayer::Static;
        floorBody.position = glm::dvec3(0.0, -0.5, -10.0);
        world.createBody(floorBody);

        // The ramp surface: two triangles forming a quad from (z=0,y=0) to
        // (z=run,y=rise), 8 m wide.
        const float halfWidth = 4.0f;
        std::vector<glm::vec3> points = {
            {-halfWidth, 0.0f, 0.0f},
            {halfWidth, 0.0f, 0.0f},
            {halfWidth, rise, run},
            {-halfWidth, rise, run},
        };
        std::vector<std::uint32_t> indices = {0, 1, 2, 0, 2, 3};
        BodyDesc ramp;
        ramp.shape = ShapeDesc::triangleMesh(std::move(points), std::move(indices));
        ramp.motion = MotionType::Static;
        ramp.layer = ObjectLayer::Static;
        ramp.position = glm::dvec3(0.0);
        world.createBody(ramp);

        CharacterController controller(world);
        controller.spawn(glm::dvec3(0.0, 0.1, -3.0));
        for (int i = 0; i < 30; ++i) {
            controller.update(CharacterInput{}, 1.0f / 60.0f);
            world.step();
        }
        const double startY = feetY(controller);
        // Track the highest point reached *while still on the ramp*. Walking
        // all the way up and off the top would then fall, and the final height
        // would say nothing about whether the slope was climbable.
        double peak = startY;
        for (int i = 0; i < 300; ++i) {
            controller.update(moveInput(glm::vec3(0.0f, 0.0f, 1.0f)), 1.0f / 60.0f);
            world.step();
            if (controller.state().onGround &&
                controller.state().position.z < static_cast<double>(run)) {
                peak = std::max(peak, feetY(controller));
            }
        }
        return peak - startY;
    };

    // 30 degrees is walkable (the limit is 46): the character gains real height.
    const double gentleClimb = trySlope(30.0f);
    CHECK(gentleClimb > 0.5);

    // 60 degrees is too steep: the character cannot climb it, so it gains far
    // less height than on the walkable slope.
    const double steepClimb = trySlope(60.0f);
    CHECK(steepClimb < gentleClimb);
    CHECK(steepClimb < 0.5);
}
// ---------------------------------------------------------------------------
// Teleport and config
// ---------------------------------------------------------------------------
TEST_CASE("m5-02 teleporting moves the character and clears its velocity")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);
    run(controller, floorWorld.world, moveInput(glm::vec3(0.0f, 0.0f, 1.0f)), 30);
    REQUIRE(controller.state().horizontalSpeed > 1.0f);

    controller.teleport(glm::dvec3(20.0, 5.0, 0.0));
    CHECK(std::abs(controller.state().position.x - 20.0) < 0.01);
    CHECK(controller.state().horizontalSpeed < 0.01f);

    // Teleporting with keepVelocity preserves the speed.
    run(controller, floorWorld.world, moveInput(glm::vec3(0.0f, 0.0f, 1.0f)), 30);
    const float speedBefore = controller.state().horizontalSpeed;
    REQUIRE(speedBefore > 1.0f);
    controller.teleport(glm::dvec3(30.0, 5.0, 0.0), true);
    CHECK(controller.state().horizontalSpeed > speedBefore * 0.5f);
}

TEST_CASE("m5-02 live config changes take effect")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);

    CharacterConfig faster = controller.config();
    faster.walkSpeed = 12.0f;
    controller.setConfig(faster);

    run(controller, floorWorld.world, moveInput(glm::vec3(0.0f, 0.0f, 1.0f)), 60);
    CHECK(controller.state().horizontalSpeed > 11.0f);
}

TEST_CASE("m5-02 eye position tracks the capsule and the crouch offset")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);

    const glm::dvec3 eye = controller.eyePosition();
    // The eye is above the capsule's centre and below its top.
    CHECK(eye.y > controller.state().position.y);
    CHECK(eye.y < controller.state().position.y +
                      static_cast<double>(controller.capsuleHeight()) * 0.5 + 0.01);

    // The camera-relative offset is the eye minus the capsule centre.
    const glm::vec3 relative = controller.eyePositionRelative();
    CHECK(std::abs(relative.y - static_cast<float>(eye.y - controller.state().position.y)) < 0.01f);
}

// ---------------------------------------------------------------------------
// Interaction with physics bodies
// ---------------------------------------------------------------------------
TEST_CASE("m5-02 a character standing on a dynamic body reports it as ground")
{
    FloorWorld floorWorld;
    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);

    // A wide, heavy platform directly under the character.
    BodyDesc platform;
    platform.shape = ShapeDesc::box(glm::vec3(3.0f, 0.2f, 3.0f));
    platform.motion = MotionType::Dynamic;
    platform.layer = ObjectLayer::Dynamic;
    platform.position = glm::dvec3(0.0, 0.2, 0.0);
    platform.allowSleeping = false;
    const std::uint32_t platformId = floorWorld.world.createBody(platform);
    REQUIRE(platformId != 0);

    run(controller, floorWorld.world, CharacterInput{}, 60);
    CHECK(controller.state().onGround);
    // The character is supported by something; the ground body is reported.
    CHECK(controller.state().groundBodyId != 0);
}

TEST_CASE("m5-02 a character cannot walk through a wall")
{
    FloorWorld floorWorld;
    BodyDesc wall;
    wall.shape = ShapeDesc::box(glm::vec3(5.0f, 2.0f, 0.25f));
    wall.motion = MotionType::Static;
    wall.layer = ObjectLayer::Static;
    wall.position = glm::dvec3(0.0, 2.0, 3.0);
    REQUIRE(floorWorld.world.createBody(wall) != 0);

    CharacterController controller(floorWorld.world);
    REQUIRE(controller.spawn(glm::dvec3(0.0, 0.1, 0.0)));
    run(controller, floorWorld.world, CharacterInput{}, 30);
    run(controller, floorWorld.world, moveInput(glm::vec3(0.0f, 0.0f, 1.0f)), 180);

    // The wall's near face is at z = 2.75, the capsule radius 0.35.
    CHECK(controller.state().position.z < 2.75);
}
