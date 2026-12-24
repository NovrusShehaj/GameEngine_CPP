// engine/include/animation/animation_player.h
// AnimationPlayer: clip blending, state machines, additive layers, root motion,
// IK and animation events (M5-04).
//
// One player drives one skeleton instance. It owns:
//  - a *base layer*: a weighted blend of clips, or a state machine that picks
//    one clip and cross-fades between states;
//  - any number of *additive layers*: a clip added on top of the base with a
//    weight, which is how a lean, an aim offset or a hit reaction is layered
//    over locomotion;
//  - *root motion*: the delta the clip wants to move the character by, which
//    gameplay applies to the character controller instead of the animation
//    moving the mesh;
//  - *IK*: two-bone (arms, legs) and aim (head, weapon) corrections applied
//    after the pose is sampled;
//  - *events*: named float tracks whose crossings are reported, which is how
//    footsteps and weapon sounds are triggered.
//
// The pose is produced as model-space joint matrices, which is exactly what a
// GPU skinning shader consumes.
#pragma once

#include "animation/skeleton.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ge::animation
{

// A weighted clip in a blend.
struct BlendEntry {
    ClipPtr clip;
    float weight = 1.0f;
    // Playback position in seconds. Advanced by the player each update.
    float time = 0.0f;
    float speed = 1.0f;
    bool loop = true;
};

// A state in a state machine. Each state plays one clip.
struct AnimationState {
    std::string name;
    ClipPtr clip;
    float speed = 1.0f;
    bool loop = true;
    // Cross-fade duration into this state, in seconds.
    float blendInTime = 0.15f;
};

// A transition between two states.
struct AnimationTransition {
    std::string from; // empty means "any state"
    std::string to;
    // The condition is a named bool the caller sets each frame. When several
    // transitions from a state are true, the first declared wins, so the order
    // of `transitions` is the priority order.
    std::string condition;
    float blendTime = 0.15f;
    // When true, the transition can interrupt itself (a re-trigger).
    bool allowSelf = false;
};

// A two-bone IK chain (an arm or a leg).
struct TwoBoneIK {
    std::string startJoint;
    std::string midJoint;
    std::string endJoint;
    // Target position in model space.
    glm::vec3 target{0.0f};
    // Pole vector: which way the mid joint should point.
    glm::vec3 poleVector{0.0f, 0.0f, 1.0f};
    float weight = 0.0f;
    bool enabled = false;
};

// An aim IK chain (head look, weapon aim).
struct AimIK {
    std::string joint;
    glm::vec3 target{0.0f};
    glm::vec3 forwardAxis{0.0f, 0.0f, 1.0f};
    glm::vec3 upAxis{0.0f, 1.0f, 0.0f};
    float weight = 0.0f;
    bool enabled = false;
};

// An animation event that fired this update.
struct AnimationEvent {
    std::string track;
    float clipTime = 0.0f;
    bool rising = true;
};

// Root motion produced by the current pose.
struct RootMotion {
    glm::vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    // True while `translation` holds motion that has not been consumed.
    bool hasMotion = false;
};

struct AnimationPlayerConfig {
    // Joint the root motion is read from. Empty uses joint 0.
    std::string rootJoint;
    // When true, the root joint's translation is removed from the pose and
    // reported through rootMotion() instead, so the mesh does not drift away
    // from the character controller.
    bool extractRootMotion = false;
    // Maximum number of joint matrices the player will produce.
    std::size_t maxJoints = 256;
};

class AnimationPlayer
{
public:
    AnimationPlayer(SkeletonPtr skeleton, const AnimationPlayerConfig& config = {});
    ~AnimationPlayer();

    AnimationPlayer(const AnimationPlayer&) = delete;
    AnimationPlayer& operator=(const AnimationPlayer&) = delete;
    AnimationPlayer(AnimationPlayer&&) = delete;
    AnimationPlayer& operator=(AnimationPlayer&&) = delete;

    const SkeletonPtr& skeleton() const noexcept
    {
        return m_skeleton;
    }

    // --- Base layer: direct blend -----------------------------------------
    // Replaces the base blend with a single looping clip.
    void play(ClipPtr clip, float speed = 1.0f, bool loop = true);
    // Replaces the base blend with a weighted set. Weights are normalized.
    void setBlend(std::vector<BlendEntry> entries);
    void clear();
    // The current base blend, for inspection.
    const std::vector<BlendEntry>& blend() const noexcept
    {
        return m_blend;
    }

    // --- Base layer: state machine ----------------------------------------
    void addState(AnimationState state);
    void addTransition(AnimationTransition transition);
    // Sets a condition the transitions are evaluated against.
    void setCondition(std::string name, bool value);
    bool condition(std::string_view name) const;
    // Enters a state immediately, bypassing conditions.
    bool setState(std::string_view name, float blendTime = -1.0f);
    const std::string& currentState() const noexcept
    {
        return m_currentState;
    }
    // The state being blended away from, or empty.
    const std::string& previousState() const noexcept
    {
        return m_previousState;
    }
    // 0..1 progress through the current cross-fade.
    float transitionProgress() const noexcept
    {
        return m_transitionDuration > 0.0f
                   ? glm::clamp(m_transitionElapsed / m_transitionDuration, 0.0f, 1.0f)
                   : 1.0f;
    }

    // --- Additive layers ---------------------------------------------------
    // Adds a clip on top of the base. `weight` in [0, 1]. The layer is sampled
    // and added as a delta from the clip's first frame, which is what makes an
    // additive clip independent of the base pose.
    std::size_t addAdditiveLayer(ClipPtr clip, float weight = 1.0f);
    void setAdditiveWeight(std::size_t layer, float weight);
    void removeAdditiveLayer(std::size_t layer);
    std::size_t additiveLayerCount() const noexcept
    {
        return m_additiveLayers.size();
    }

    // --- IK ---------------------------------------------------------------
    void setTwoBoneIK(const TwoBoneIK& ik);
    void setAimIK(const AimIK& ik);
    void clearIK();

    // --- Update -----------------------------------------------------------
    // Advances every clip and produces the pose. `deltaSeconds` is the frame's
    // fixed step.
    void update(float deltaSeconds);

    // Model-space joint matrices for GPU skinning, jointCount() of them. Each
    // is jointModel * inverseBind, ready for a shader.
    const std::vector<glm::mat4>& jointMatrices() const noexcept
    {
        return m_jointMatrices;
    }
    // Model-space joint transforms (before the inverse-bind multiply), which is
    // what IK and attachment points read.
    const std::vector<JointTransform>& jointTransforms() const noexcept
    {
        return m_jointTransforms;
    }
    std::size_t jointCount() const noexcept
    {
        return m_skeleton ? m_skeleton->jointCount() : 0;
    }
    // Model-space transform of one joint, for attaching a weapon or a muzzle.
    bool jointTransform(std::string_view name, JointTransform& outTransform) const;

    // --- Root motion ------------------------------------------------------
    const RootMotion& rootMotion() const noexcept
    {
        return m_rootMotion;
    }
    // Clears the accumulated root motion. Gameplay calls this after applying it
    // to the character controller.
    void consumeRootMotion();

    // --- Events -----------------------------------------------------------
    // Events that fired during the last update.
    const std::vector<AnimationEvent>& events() const noexcept
    {
        return m_events;
    }

    // --- Diagnostics ------------------------------------------------------
    const std::string& lastError() const noexcept
    {
        return m_lastError;
    }
    // Total time the player has been updating, for tests.
    float elapsed() const noexcept
    {
        return m_elapsed;
    }

private:
    struct Impl;

    // Samples `entries` (advancing their clips) into `outPose`. Their root
    // displacement this update, scaled by `motionWeight`, is added to the
    // frame's root motion.
    void sampleBlend(std::vector<BlendEntry>& entries, std::vector<JointTransform>& outPose,
                     float deltaSeconds, float motionWeight);
    // Switches the state machine to `name`, keeping the outgoing clips playing
    // so they can be faded out over `duration`.
    void beginTransition(const std::string& name, const AnimationState& state, float duration);
    void advanceWithRootMotion(BlendEntry& entry, float deltaSeconds, float motionWeight);
    glm::vec3 rootTranslationAt(const Clip& clip, float time);
    int rootJointIndex() const;
    void sampleStateMachine(std::vector<JointTransform>& outPose, float deltaSeconds);
    void applyAdditiveLayers(std::vector<JointTransform>& pose, float deltaSeconds);
    void applyIK(std::vector<JointTransform>& pose);
    void computeModelSpace(const std::vector<JointTransform>& localPose);
    void extractRootMotionFromPose(std::vector<JointTransform>& localPose);
    void evaluateEvents(float deltaSeconds);
    void advanceClip(BlendEntry& entry, float deltaSeconds);

    SkeletonPtr m_skeleton;
    AnimationPlayerConfig m_config;
    std::unique_ptr<Impl> m_impl;

    std::vector<BlendEntry> m_blend;
    // The previous state's clips during a transition, faded out as m_blend
    // fades in.
    std::vector<BlendEntry> m_outgoingBlend;
    // Root displacement sampled this update, before it is added to
    // m_rootMotion.
    glm::vec3 m_frameRootDelta{0.0f};

    std::unordered_map<std::string, AnimationState> m_states;
    std::vector<AnimationTransition> m_transitions;
    std::unordered_map<std::string, bool> m_conditions;
    std::string m_currentState;
    std::string m_previousState;
    float m_transitionElapsed = 0.0f;
    float m_transitionDuration = 0.0f;

    struct AdditiveLayer {
        BlendEntry entry;
        float weight = 0.0f;
        // The clip's first frame, which the delta is taken from.
        std::vector<JointTransform> referencePose;
        bool referenceCaptured = false;
    };
    std::vector<AdditiveLayer> m_additiveLayers;

    std::vector<TwoBoneIK> m_twoBoneIKs;
    std::vector<AimIK> m_aimIKs;

    std::vector<JointTransform> m_jointTransforms;
    std::vector<glm::mat4> m_jointMatrices;
    std::vector<glm::mat4> m_inverseBindMatrices;

    RootMotion m_rootMotion;
    std::vector<AnimationEvent> m_events;
    // Per event track, the previous sample value, for edge detection.
    std::unordered_map<std::string, float> m_previousEventValues;

    float m_elapsed = 0.0f;
    std::string m_lastError;
};

} // namespace ge::animation
