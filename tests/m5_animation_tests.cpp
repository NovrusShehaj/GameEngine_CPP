// tests/m5_animation_tests.cpp
// M5-04: skeletal animation — skinning matrices, blending, state machines,
// additive layers, root motion, two-bone and aim IK, animation events.
//
// Every test builds its own skeleton and clips from data, so the suite needs no
// art assets and runs headless (D-10).
#include "animation/animation_player.h"
#include "animation/skeleton.h"

#include "testing_framework.h"

#include <cmath>

using namespace ge;
using namespace ge::animation;

namespace
{

// A three-joint chain: root -> spine -> head, plus two arm joints off the spine
// so the IK tests have a chain to bend.
//
//   0 root (0,0,0)
//   └─ 1 spine (0,1,0)
//      ├─ 2 head (0,0.5,0)
//      └─ 3 shoulder (0.3,0.2,0)
//          └─ 4 elbow (0.4,0,0)
//              └─ 5 hand (0.4,0,0)
SkeletonData makeTestSkeletonData()
{
    SkeletonData data;
    data.jointNames = {"root", "spine", "head", "shoulder", "elbow", "hand"};
    data.jointParents = {-1, 0, 1, 1, 3, 4};
    data.restPoses.resize(6);
    data.restPoses[0].translation = glm::vec3(0.0f, 0.0f, 0.0f);
    data.restPoses[1].translation = glm::vec3(0.0f, 1.0f, 0.0f);
    data.restPoses[2].translation = glm::vec3(0.0f, 0.5f, 0.0f);
    data.restPoses[3].translation = glm::vec3(0.3f, 0.2f, 0.0f);
    data.restPoses[4].translation = glm::vec3(0.4f, 0.0f, 0.0f);
    data.restPoses[5].translation = glm::vec3(0.4f, 0.0f, 0.0f);
    return data;
}

SkeletonPtr makeTestSkeleton()
{
    std::string error;
    SkeletonPtr skeleton = buildSkeleton(makeTestSkeletonData(), &error);
    if (!skeleton) {
        std::printf("  skeleton build failed: %s\n", error.c_str());
    }
    return skeleton;
}

// A clip that rotates the spine from 0 to `angle` over `duration` seconds, with
// every other joint held at rest.
ClipData makeSpineClipData(const Skeleton& skeleton, const std::string& name, float angle,
                           float duration, float sampleRate = 30.0f)
{
    const SkeletonData& skelData = skeleton.data();
    ClipData data;
    data.name = name;
    data.duration = duration;
    data.sampleRate = sampleRate;
    data.jointCount = skelData.jointCount();
    data.sampleCount = static_cast<std::size_t>(duration * sampleRate) + 1;

    data.translations.resize(data.jointCount * data.sampleCount);
    data.rotations.resize(data.jointCount * data.sampleCount);
    data.scales.resize(data.jointCount * data.sampleCount);

    for (std::size_t joint = 0; joint < data.jointCount; ++joint) {
        for (std::size_t sample = 0; sample < data.sampleCount; ++sample) {
            const std::size_t index = joint * data.sampleCount + sample;
            const float t = static_cast<float>(sample) /
                            static_cast<float>(data.sampleCount - 1);
            data.translations[index] = skelData.restPoses[joint].translation;
            data.scales[index] = skelData.restPoses[joint].scale;
            if (joint == 1) {
                // The spine rotates about Z from 0 to `angle`.
                data.rotations[index] = glm::angleAxis(angle * t, glm::vec3(0.0f, 0.0f, 1.0f));
            } else {
                data.rotations[index] = skelData.restPoses[joint].rotation;
            }
        }
    }
    return data;
}

// A clip that translates the root joint along +X over its duration, for root
// motion tests.
ClipData makeRootMotionClipData(const Skeleton& skeleton, float distance, float duration)
{
    const SkeletonData& skelData = skeleton.data();
    ClipData data;
    data.name = "rootmotion";
    data.duration = duration;
    data.sampleRate = 30.0f;
    data.jointCount = skelData.jointCount();
    data.sampleCount = static_cast<std::size_t>(duration * data.sampleRate) + 1;
    data.translations.resize(data.jointCount * data.sampleCount);
    data.rotations.resize(data.jointCount * data.sampleCount);
    data.scales.resize(data.jointCount * data.sampleCount);
    for (std::size_t joint = 0; joint < data.jointCount; ++joint) {
        for (std::size_t sample = 0; sample < data.sampleCount; ++sample) {
            const std::size_t index = joint * data.sampleCount + sample;
            const float t = static_cast<float>(sample) /
                            static_cast<float>(data.sampleCount - 1);
            data.translations[index] = skelData.restPoses[joint].translation;
            if (joint == 0) {
                data.translations[index].x += distance * t;
            }
            data.rotations[index] = skelData.restPoses[joint].rotation;
            data.scales[index] = skelData.restPoses[joint].scale;
        }
    }
    return data;
}

ClipPtr makeClip(const ClipData& data, const Skeleton& skeleton)
{
    std::string error;
    ClipPtr clip = buildClip(data, skeleton, &error);
    if (!clip) {
        std::printf("  clip build failed: %s\n", error.c_str());
    }
    return clip;
}


// Advances a player to the last frame of a non-looping clip, which is where the
// clip's full effect is visible. A looping clip wraps, so `update(duration)`
// lands back near the start rather than at the end pose.
void advanceToEnd(AnimationPlayer& player, float duration)
{
    player.update(duration * 0.999f);
}

} // namespace

// ---------------------------------------------------------------------------
// Skeleton and clip construction
// ---------------------------------------------------------------------------
TEST_CASE("m5-04 a valid skeleton builds and exposes its hierarchy")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    CHECK(skeleton->jointCount() == 6);
    CHECK(skeleton->findJoint("root") == 0);
    CHECK(skeleton->findJoint("hand") == 5);
    CHECK(skeleton->findJoint("nope") == -1);
    CHECK(skeleton->ozzSkeleton() != nullptr);
}

TEST_CASE("m5-04 an invalid skeleton is rejected with a reason")
{
    std::string error;

    // No joints at all.
    CHECK(buildSkeleton(SkeletonData{}, &error) == nullptr);
    CHECK(!error.empty());

    // Two roots.
    SkeletonData twoRoots = makeTestSkeletonData();
    twoRoots.jointParents[2] = -1;
    error.clear();
    CHECK(buildSkeleton(std::move(twoRoots), &error) == nullptr);
    CHECK(!error.empty());

    // A parent that does not precede its child.
    SkeletonData forwardRef = makeTestSkeletonData();
    forwardRef.jointParents[1] = 3;
    error.clear();
    CHECK(buildSkeleton(std::move(forwardRef), &error) == nullptr);
    CHECK(!error.empty());

    // Mismatched array sizes.
    SkeletonData mismatched = makeTestSkeletonData();
    mismatched.jointNames.pop_back();
    error.clear();
    CHECK(buildSkeleton(std::move(mismatched), &error) == nullptr);
}

TEST_CASE("m5-04 a clip builds and validates against its skeleton")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);

    ClipPtr clip = makeClip(makeSpineClipData(*skeleton, "wave", 1.0f, 1.0f), *skeleton);
    REQUIRE(clip != nullptr);
    CHECK(clip->name() == "wave");
    CHECK(std::abs(clip->duration() - 1.0f) < 1e-5f);
    CHECK(clip->ozzAnimation() != nullptr);

    // A clip whose joint count does not match the skeleton is rejected.
    ClipData wrongJoints = makeSpineClipData(*skeleton, "bad", 1.0f, 1.0f);
    wrongJoints.jointCount = 3;
    wrongJoints.translations.resize(3 * wrongJoints.sampleCount);
    wrongJoints.rotations.resize(3 * wrongJoints.sampleCount);
    wrongJoints.scales.resize(3 * wrongJoints.sampleCount);
    std::string error;
    CHECK(buildClip(std::move(wrongJoints), *skeleton, &error) == nullptr);
    CHECK(!error.empty());
}

// ---------------------------------------------------------------------------
// Skinning matrices
// ---------------------------------------------------------------------------
TEST_CASE("m5-04 the rest pose produces identity skinning matrices")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    AnimationPlayer player(skeleton);
    REQUIRE(player.jointCount() == 6);

    // No clip: the player holds the rest pose.
    player.update(1.0f / 60.0f);

    // At rest, jointModel * inverseBind is the identity for every joint, which
    // is the property that makes a skinned mesh render undeformed.
    for (std::size_t i = 0; i < player.jointMatrices().size(); ++i) {
        const glm::mat4& m = player.jointMatrices()[i];
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) {
                const float expected = (column == row) ? 1.0f : 0.0f;
                CHECK(std::abs(m[column][row] - expected) < 1e-4f);
            }
        }
    }
}

TEST_CASE("m5-04 a posed skeleton produces non-identity matrices for the moved joint")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr clip = makeClip(makeSpineClipData(*skeleton, "bend", 1.2f, 1.0f), *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    player.play(clip, 1.0f, false);
    // Sample at the end of the clip, where the spine is fully rotated.
    advanceToEnd(player, clip->duration());

    // The spine itself rotated, so its skinning matrix is not identity.
    const glm::mat4& spineMatrix = player.jointMatrices()[1];
    const glm::mat4 identity(1.0f);
    bool differs = false;
    for (int c = 0; c < 4 && !differs; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (std::abs(spineMatrix[c][r] - identity[c][r]) > 1e-3f) {
                differs = true;
                break;
            }
        }
    }
    CHECK(differs);

    // The head, as a child of the spine, moved too.
    JointTransform head;
    REQUIRE(player.jointTransform("head", head));
    // The head's model position is no longer straight above the root: the spine
    // rotation swung it sideways.
    CHECK(std::abs(head.translation.x) > 0.05f);
}

TEST_CASE("m5-04 jointTransform reports model-space positions along the chain")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    AnimationPlayer player(skeleton);
    player.update(1.0f / 60.0f);

    JointTransform root;
    JointTransform spine;
    JointTransform head;
    REQUIRE(player.jointTransform("root", root));
    REQUIRE(player.jointTransform("spine", spine));
    REQUIRE(player.jointTransform("head", head));

    // Rest pose: root at the origin, spine 1 m up, head 1.5 m up.
    CHECK(std::abs(root.translation.y) < 1e-4f);
    CHECK(std::abs(spine.translation.y - 1.0f) < 1e-3f);
    CHECK(std::abs(head.translation.y - 1.5f) < 1e-3f);

    // An unknown joint is reported as absent rather than silently returning the
    // root.
    JointTransform missing;
    CHECK(!player.jointTransform("nope", missing));
}

// ---------------------------------------------------------------------------
// Playback
// ---------------------------------------------------------------------------
TEST_CASE("m5-04 playing a clip advances its time and loops")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr clip = makeClip(makeSpineClipData(*skeleton, "bend", 1.0f, 1.0f), *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    player.play(clip, 1.0f, true);
    REQUIRE(player.blend().size() == 1);

    player.update(0.25f);
    CHECK(std::abs(player.blend()[0].time - 0.25f) < 1e-4f);

    // Looping wraps at the duration rather than running off the end.
    player.update(1.0f);
    CHECK(player.blend()[0].time >= 0.0f);
    CHECK(player.blend()[0].time < clip->duration());
}

TEST_CASE("m5-04 a non-looping clip clamps at its end")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr clip = makeClip(makeSpineClipData(*skeleton, "bend", 1.0f, 1.0f), *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    player.play(clip, 1.0f, false);
    player.update(5.0f);
    CHECK(std::abs(player.blend()[0].time - clip->duration()) < 1e-4f);
}

TEST_CASE("m5-04 clip speed scales playback")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr clip = makeClip(makeSpineClipData(*skeleton, "bend", 1.0f, 1.0f), *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    player.play(clip, 2.0f, true);
    player.update(0.25f);
    // At 2x speed, a quarter second of real time is half a second of clip.
    CHECK(std::abs(player.blend()[0].time - 0.5f) < 1e-4f);
}

TEST_CASE("m5-04 a negative delta time does not move the clip backwards past zero")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr clip = makeClip(makeSpineClipData(*skeleton, "bend", 1.0f, 1.0f), *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    player.play(clip, 1.0f, true);
    player.update(-1.0f);
    CHECK(player.blend()[0].time >= 0.0f);
    CHECK(player.blend()[0].time < clip->duration());
}

// ---------------------------------------------------------------------------
// Blending
// ---------------------------------------------------------------------------
TEST_CASE("m5-04 a two-clip blend at 50/50 lands between the two poses")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    // Clip A bends the spine +0.8 rad, clip B bends it -0.8 rad.
    ClipPtr clipA = makeClip(makeSpineClipData(*skeleton, "left", 0.8f, 1.0f), *skeleton);
    ClipPtr clipB = makeClip(makeSpineClipData(*skeleton, "right", -0.8f, 1.0f), *skeleton);
    REQUIRE(clipA != nullptr);
    REQUIRE(clipB != nullptr);

    auto headXForBlend = [&](float weightA) {
        AnimationPlayer player(skeleton);
        std::vector<BlendEntry> entries(2);
        entries[0].clip = clipA;
        entries[0].weight = weightA;
        entries[0].time = 0.0f;
        entries[0].loop = false;
        entries[1].clip = clipB;
        entries[1].weight = 1.0f - weightA;
        entries[1].time = 0.0f;
        entries[1].loop = false;
        player.setBlend(entries);
        // A full clip duration puts both clips at their end pose.
        advanceToEnd(player, clipA->duration());
        JointTransform head;
        player.jointTransform("head", head);
        return head.translation.x;
    };

    const float allA = headXForBlend(1.0f);
    const float allB = headXForBlend(0.0f);
    const float half = headXForBlend(0.5f);

    // The two extremes lean opposite ways (a +Z rotation swings the head toward
    // -X, so clip A's angle gives the negative value).
    CHECK(std::abs(allA) > 0.05f);
    CHECK(std::abs(allB) > 0.05f);
    CHECK(allA * allB < 0.0f);
    // And the half blend sits between them, near the midpoint.
    CHECK(std::abs(half - (allA + allB) * 0.5f) < 0.05f);
}

TEST_CASE("m5-04 blend weights are normalized")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr clipA = makeClip(makeSpineClipData(*skeleton, "left", 0.8f, 1.0f), *skeleton);
    REQUIRE(clipA != nullptr);

    // Two entries with the same clip and arbitrary weights must produce the
    // same pose as one entry: the weights are normalized, not summed.
    AnimationPlayer single(skeleton);
    single.play(clipA, 1.0f, false);
    advanceToEnd(single, clipA->duration());
    JointTransform singleHead;
    single.jointTransform("head", singleHead);

    AnimationPlayer doubled(skeleton);
    std::vector<BlendEntry> entries(2);
    entries[0].clip = clipA;
    entries[0].weight = 7.0f;
    entries[0].loop = false;
    entries[1].clip = clipA;
    entries[1].weight = 3.0f;
    entries[1].loop = false;
    doubled.setBlend(entries);
    advanceToEnd(doubled, clipA->duration());
    JointTransform doubledHead;
    doubled.jointTransform("head", doubledHead);

    CHECK(std::abs(singleHead.translation.x - doubledHead.translation.x) < 1e-3f);
    CHECK(std::abs(singleHead.translation.y - doubledHead.translation.y) < 1e-3f);
}

TEST_CASE("m5-04 a zero-weight blend falls back to the rest pose")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr clip = makeClip(makeSpineClipData(*skeleton, "bend", 1.0f, 1.0f), *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    std::vector<BlendEntry> entries(1);
    entries[0].clip = clip;
    entries[0].weight = 0.0f;
    entries[0].loop = false;
    player.setBlend(entries);
    advanceToEnd(player, clip->duration());

    // The head is back on the rest axis.
    JointTransform head;
    player.jointTransform("head", head);
    CHECK(std::abs(head.translation.x) < 1e-3f);
}

// ---------------------------------------------------------------------------
// State machine
// ---------------------------------------------------------------------------
TEST_CASE("m5-04 a state machine enters a state and follows a condition")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr idle = makeClip(makeSpineClipData(*skeleton, "idle", 0.0f, 1.0f), *skeleton);
    ClipPtr run = makeClip(makeSpineClipData(*skeleton, "run", 0.6f, 1.0f), *skeleton);
    REQUIRE(idle != nullptr);
    REQUIRE(run != nullptr);

    AnimationPlayer player(skeleton);
    AnimationState idleState;
    idleState.name = "Idle";
    idleState.clip = idle;
    player.addState(idleState);

    AnimationState runState;
    runState.name = "Run";
    runState.clip = run;
    runState.blendInTime = 0.1f;
    player.addState(runState);

    AnimationTransition toRun;
    toRun.from = "Idle";
    toRun.to = "Run";
    toRun.condition = "moving";
    toRun.blendTime = 0.1f;
    player.addTransition(toRun);

    AnimationTransition toIdle;
    toIdle.from = "Run";
    toIdle.to = "Idle";
    toIdle.condition = "idle";
    player.addTransition(toIdle);

    REQUIRE(player.setState("Idle"));
    CHECK(player.currentState() == "Idle");

    // Not moving: stays idle.
    player.setCondition("moving", false);
    player.update(0.1f);
    CHECK(player.currentState() == "Idle");

    // Moving: transitions to Run.
    player.setCondition("moving", true);
    player.update(0.05f);
    CHECK(player.currentState() == "Run");
    CHECK(player.previousState() == "Idle");
    // The cross-fade is in progress.
    CHECK(player.transitionProgress() < 1.0f);

    // After the blend time the transition completes.
    player.update(0.2f);
    CHECK(player.transitionProgress() >= 1.0f);
    CHECK(player.previousState().empty());

    // And back to Idle.
    player.setCondition("idle", true);
    player.update(0.05f);
    CHECK(player.currentState() == "Idle");
}

TEST_CASE("m5-04 a transition from any state fires regardless of the current one")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr idle = makeClip(makeSpineClipData(*skeleton, "idle", 0.0f, 1.0f), *skeleton);
    ClipPtr dead = makeClip(makeSpineClipData(*skeleton, "dead", 1.0f, 1.0f), *skeleton);
    REQUIRE(idle != nullptr);
    REQUIRE(dead != nullptr);

    AnimationPlayer player(skeleton);
    AnimationState idleState;
    idleState.name = "Idle";
    idleState.clip = idle;
    player.addState(idleState);
    AnimationState deadState;
    deadState.name = "Dead";
    deadState.clip = dead;
    player.addState(deadState);

    // An empty `from` means "from anywhere".
    AnimationTransition die;
    die.from = "";
    die.to = "Dead";
    die.condition = "died";
    player.addTransition(die);

    REQUIRE(player.setState("Idle"));
    player.setCondition("died", true);
    player.update(0.05f);
    CHECK(player.currentState() == "Dead");
}

TEST_CASE("m5-04 a self-transition is refused unless it is allowed")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr clip = makeClip(makeSpineClipData(*skeleton, "attack", 0.5f, 1.0f), *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    AnimationState attack;
    attack.name = "Attack";
    attack.clip = clip;
    player.addState(attack);

    AnimationTransition restart;
    restart.from = "Attack";
    restart.to = "Attack";
    restart.condition = "attack";
    player.addTransition(restart);

    REQUIRE(player.setState("Attack"));
    player.update(0.3f);
    const float timeBefore = player.blend()[0].time;

    // Without allowSelf, the transition is ignored and the clip keeps playing.
    player.setCondition("attack", true);
    player.update(0.1f);
    CHECK(player.blend()[0].time > timeBefore);

    // With allowSelf it restarts from zero.
    AnimationPlayer restarting(skeleton);
    restarting.addState(attack);
    restart.allowSelf = true;
    restarting.addTransition(restart);
    REQUIRE(restarting.setState("Attack"));
    restarting.update(0.3f);
    const float beforeRestart = restarting.blend()[0].time;
    restarting.setCondition("attack", true);
    restarting.update(0.01f);
    // The clip restarted: its time is now near zero, well before where it was.
    CHECK(restarting.blend()[0].time < beforeRestart * 0.5f);
}

TEST_CASE("m5-04 setState on an unknown state fails without changing the current one")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr clip = makeClip(makeSpineClipData(*skeleton, "idle", 0.0f, 1.0f), *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    AnimationState idle;
    idle.name = "Idle";
    idle.clip = clip;
    player.addState(idle);
    REQUIRE(player.setState("Idle"));

    CHECK(!player.setState("Nope"));
    CHECK(player.currentState() == "Idle");
    CHECK(!player.lastError().empty());
}

// ---------------------------------------------------------------------------
// Additive layers
// ---------------------------------------------------------------------------
TEST_CASE("m5-04 an additive layer adds on top of the base pose")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    // The base holds the rest pose; the additive clip bends the spine.
    ClipPtr bend = makeClip(makeSpineClipData(*skeleton, "bend", 0.8f, 1.0f), *skeleton);
    REQUIRE(bend != nullptr);

    AnimationPlayer baseOnly(skeleton);
    baseOnly.update(0.5f);
    JointTransform baseHead;
    baseOnly.jointTransform("head", baseHead);

    AnimationPlayer withLayer(skeleton);
    const std::size_t layer = withLayer.addAdditiveLayer(bend, 1.0f);
    CHECK(layer == 0);
    CHECK(withLayer.additiveLayerCount() == 1);
    // The additive clip is looping, so sample it at a point where it is
    // genuinely bent rather than at its start.
    withLayer.update(bend->duration() * 0.75f);
    JointTransform layeredHead;
    withLayer.jointTransform("head", layeredHead);

    // The additive layer moved the head off the base pose.
    CHECK(std::abs(layeredHead.translation.x - baseHead.translation.x) > 0.05f);
}

TEST_CASE("m5-04 an additive layer at zero weight changes nothing")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr bend = makeClip(makeSpineClipData(*skeleton, "bend", 0.8f, 1.0f), *skeleton);
    REQUIRE(bend != nullptr);

    AnimationPlayer baseOnly(skeleton);
    baseOnly.update(1.0f);
    JointTransform baseHead;
    baseOnly.jointTransform("head", baseHead);

    AnimationPlayer withLayer(skeleton);
    withLayer.addAdditiveLayer(bend, 0.0f);
    withLayer.update(bend->duration() * 0.75f);
    JointTransform layeredHead;
    withLayer.jointTransform("head", layeredHead);

    CHECK(std::abs(layeredHead.translation.x - baseHead.translation.x) < 1e-3f);
    CHECK(std::abs(layeredHead.translation.y - baseHead.translation.y) < 1e-3f);
}

TEST_CASE("m5-04 an additive layer's weight can be changed and it can be removed")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr bend = makeClip(makeSpineClipData(*skeleton, "bend", 0.8f, 1.0f), *skeleton);
    REQUIRE(bend != nullptr);

    AnimationPlayer player(skeleton);
    player.addAdditiveLayer(bend, 0.0f);
    player.update(bend->duration() * 0.75f);
    JointTransform atZero;
    player.jointTransform("head", atZero);

    player.setAdditiveWeight(0, 1.0f);
    player.update(0.01f);
    JointTransform atOne;
    player.jointTransform("head", atOne);
    CHECK(std::abs(atOne.translation.x - atZero.translation.x) > 0.05f);

    player.removeAdditiveLayer(0);
    CHECK(player.additiveLayerCount() == 0);
}

// ---------------------------------------------------------------------------
// Root motion
// ---------------------------------------------------------------------------
TEST_CASE("m5-04 root motion is extracted and removed from the pose")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr clip = makeClip(makeRootMotionClipData(*skeleton, 2.0f, 1.0f), *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayerConfig config;
    config.extractRootMotion = true;
    config.rootJoint = "root";
    AnimationPlayer player(skeleton, config);
    player.play(clip, 1.0f, false);

    // Advance to the end of the clip: the root should have moved 2 m.
    player.update(1.0f);

    // The pose's root is anchored at the origin, so the mesh does not drift.
    JointTransform root;
    REQUIRE(player.jointTransform("root", root));
    CHECK(std::abs(root.translation.x) < 1e-3f);

    // The motion is reported instead.
    CHECK(player.rootMotion().hasMotion);
    CHECK(player.rootMotion().translation.x > 1.5f);

    // Consuming it clears it.
    player.consumeRootMotion();
    CHECK(!player.rootMotion().hasMotion);
    CHECK(std::abs(player.rootMotion().translation.x) < 1e-5f);
}

TEST_CASE("m5-04 root motion is not extracted unless it is enabled")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr clip = makeClip(makeRootMotionClipData(*skeleton, 2.0f, 1.0f), *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    player.play(clip, 1.0f, false);
    player.update(1.0f);

    // Without extraction the root stays where the clip put it.
    JointTransform root;
    REQUIRE(player.jointTransform("root", root));
    CHECK(root.translation.x > 1.5f);
    CHECK(!player.rootMotion().hasMotion);
}

// ---------------------------------------------------------------------------
// IK
// ---------------------------------------------------------------------------
TEST_CASE("m5-04 two-bone IK bends the arm toward its target")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    AnimationPlayer player(skeleton);
    player.update(1.0f / 60.0f);

    JointTransform handBefore;
    REQUIRE(player.jointTransform("hand", handBefore));

    // The arm rest pose points along +X from the shoulder. Ask the hand to
    // reach up and forward.
    TwoBoneIK ik;
    ik.startJoint = "shoulder";
    ik.midJoint = "elbow";
    ik.endJoint = "hand";
    // The chain is shoulder (0.3, 1.2, 0) -> elbow (0.7, 1.2, 0) -> hand
    // (1.1, 1.2, 0): 0.8 m of reach. Put the target inside that reach.
    ik.target = glm::vec3(0.3f, 1.7f, 0.3f);
    ik.poleVector = glm::vec3(0.0f, 0.0f, 1.0f);
    ik.weight = 1.0f;
    ik.enabled = true;
    player.setTwoBoneIK(ik);
    player.update(1.0f / 60.0f);

    JointTransform handAfter;
    REQUIRE(player.jointTransform("hand", handAfter));

    // The hand moved toward the target.
    const float beforeDistance = glm::length(handBefore.translation - ik.target);
    const float afterDistance = glm::length(handAfter.translation - ik.target);
    CHECK(afterDistance < beforeDistance);
    CHECK(afterDistance < 0.4f);
}

TEST_CASE("m5-04 two-bone IK at zero weight leaves the pose alone")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);

    AnimationPlayer plain(skeleton);
    plain.update(1.0f / 60.0f);
    JointTransform plainHand;
    plain.jointTransform("hand", plainHand);

    AnimationPlayer withIK(skeleton);
    TwoBoneIK ik;
    ik.startJoint = "shoulder";
    ik.midJoint = "elbow";
    ik.endJoint = "hand";
    ik.target = glm::vec3(0.3f, 1.2f, 0.4f);
    ik.weight = 0.0f;
    ik.enabled = true;
    withIK.setTwoBoneIK(ik);
    withIK.update(1.0f / 60.0f);
    JointTransform ikHand;
    withIK.jointTransform("hand", ikHand);

    CHECK(std::abs(ikHand.translation.x - plainHand.translation.x) < 1e-3f);
    CHECK(std::abs(ikHand.translation.y - plainHand.translation.y) < 1e-3f);
}

TEST_CASE("m5-04 two-bone IK with an unknown joint is ignored")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    AnimationPlayer player(skeleton);
    player.update(1.0f / 60.0f);
    JointTransform before;
    player.jointTransform("hand", before);

    TwoBoneIK ik;
    ik.startJoint = "nope";
    ik.midJoint = "alsoNope";
    ik.endJoint = "hand";
    ik.target = glm::vec3(0.0f, 5.0f, 0.0f);
    ik.weight = 1.0f;
    ik.enabled = true;
    player.setTwoBoneIK(ik);
    player.update(1.0f / 60.0f);

    JointTransform after;
    player.jointTransform("hand", after);
    CHECK(std::abs(after.translation.x - before.translation.x) < 1e-3f);
}

TEST_CASE("m5-04 aim IK turns the head toward its target")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    AnimationPlayer player(skeleton);
    player.update(1.0f / 60.0f);

    // The head's rest forward is +Y (it sits on top of the spine). Aim it at a
    // target off to the side.
    AimIK ik;
    ik.joint = "head";
    ik.target = glm::vec3(5.0f, 1.5f, 0.0f);
    ik.forwardAxis = glm::vec3(0.0f, 1.0f, 0.0f);
    ik.weight = 1.0f;
    ik.enabled = true;
    player.setAimIK(ik);
    player.update(1.0f / 60.0f);

    // The head's local rotation is no longer identity: it turned.
    JointTransform head;
    REQUIRE(player.jointTransform("head", head));
    const float angle = glm::angle(head.rotation);
    CHECK(angle > 0.1f);
}

TEST_CASE("m5-04 clearIK removes every chain")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    AnimationPlayer player(skeleton);
    TwoBoneIK twoBone;
    twoBone.startJoint = "shoulder";
    twoBone.midJoint = "elbow";
    twoBone.endJoint = "hand";
    twoBone.enabled = true;
    twoBone.weight = 1.0f;
    player.setTwoBoneIK(twoBone);
    AimIK aim;
    aim.joint = "head";
    aim.enabled = true;
    aim.weight = 1.0f;
    player.setAimIK(aim);

    player.update(1.0f / 60.0f);
    JointTransform withIK;
    player.jointTransform("head", withIK);

    player.clearIK();
    player.update(1.0f / 60.0f);
    JointTransform withoutIK;
    player.jointTransform("head", withoutIK);

    // With no IK the head is back at rest (identity local rotation).
    CHECK(std::abs(glm::angle(withoutIK.rotation)) < 1e-3f);
}

// ---------------------------------------------------------------------------
// Animation events
// ---------------------------------------------------------------------------
TEST_CASE("m5-04 an event track fires on its rising edge")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);

    ClipData data = makeSpineClipData(*skeleton, "walk", 0.0f, 1.0f);
    // A footstep track: low at the start, high in the middle, low at the end.
    ClipData::EventTrack footstep;
    footstep.name = "footstep";
    footstep.threshold = 0.5f;
    footstep.values.resize(data.sampleCount, 0.0f);
    for (std::size_t i = data.sampleCount / 3; i < (data.sampleCount * 2) / 3; ++i) {
        footstep.values[i] = 1.0f;
    }
    data.eventTracks.push_back(footstep);

    ClipPtr clip = makeClip(data, *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    player.play(clip, 1.0f, false);

    // Step through the clip and collect the events.
    bool sawRising = false;
    bool sawFalling = false;
    for (int i = 0; i < 60; ++i) {
        player.update(1.0f / 60.0f);
        for (const AnimationEvent& event : player.events()) {
            if (event.track == "footstep" && event.rising) {
                sawRising = true;
            }
            if (event.track == "footstep" && !event.rising) {
                sawFalling = true;
            }
        }
    }
    CHECK(sawRising);
    CHECK(sawFalling);
}

TEST_CASE("m5-04 an event that never crosses its threshold never fires")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipData data = makeSpineClipData(*skeleton, "still", 0.0f, 1.0f);
    ClipData::EventTrack track;
    track.name = "never";
    track.threshold = 0.9f;
    track.values.resize(data.sampleCount, 0.0f);
    data.eventTracks.push_back(track);

    ClipPtr clip = makeClip(data, *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    player.play(clip, 1.0f, false);
    bool fired = false;
    for (int i = 0; i < 60; ++i) {
        player.update(1.0f / 60.0f);
        fired = fired || !player.events().empty();
    }
    CHECK(!fired);
}

// ---------------------------------------------------------------------------
// Robustness
// ---------------------------------------------------------------------------
TEST_CASE("m5-04 a player with no skeleton is inert rather than crashing")
{
    AnimationPlayer player(nullptr);
    player.update(1.0f / 60.0f);
    CHECK(player.jointCount() == 0);
    CHECK(player.jointMatrices().empty());
    CHECK(!player.lastError().empty());

    JointTransform transform;
    CHECK(!player.jointTransform("root", transform));
}

TEST_CASE("m5-04 playing a null clip is refused")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    AnimationPlayer player(skeleton);
    player.play(nullptr);
    CHECK(player.blend().empty());
    CHECK(!player.lastError().empty());
}

TEST_CASE("m5-04 clear resets the player to the rest pose")
{
    SkeletonPtr skeleton = makeTestSkeleton();
    REQUIRE(skeleton != nullptr);
    ClipPtr clip = makeClip(makeSpineClipData(*skeleton, "bend", 1.0f, 1.0f), *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    player.play(clip, 1.0f, true);
    player.update(1.0f);
    player.clear();
    CHECK(player.blend().empty());
    CHECK(player.additiveLayerCount() == 0);
    CHECK(player.currentState().empty());

    player.update(1.0f / 60.0f);
    JointTransform head;
    player.jointTransform("head", head);
    CHECK(std::abs(head.translation.x) < 1e-3f);
}
