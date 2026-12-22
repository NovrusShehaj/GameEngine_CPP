// engine/src/animation/animation_player.cpp
// Clip blending, state machines, additive layers, root motion, IK and events
// over ozz-animation (M5-04).
//
// Pipeline per update:
//   1. Advance every clip's time (base blend or state machine).
//   2. Sample each clip into a local-space pose and blend the results.
//   3. Add the additive layers on top, as deltas from each clip's first frame.
//   4. Extract root motion from the local pose, if configured.
//   5. Convert the local pose to model space (one pass over the hierarchy,
//      which ozz's depth-first order makes possible).
//   6. Apply IK in model space, then re-derive the affected joints.
//   7. Multiply by the inverse bind pose to produce skinning matrices.
//   8. Fire animation events whose float track crossed its threshold.
#include "animation/animation_player.h"

#include "core/log.h"

#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/blending_job.h>
#include <ozz/animation/runtime/ik_aim_job.h>
#include <ozz/animation/runtime/ik_two_bone_job.h>
#include <ozz/animation/runtime/local_to_model_job.h>
#include <ozz/animation/runtime/sampling_job.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/maths/simd_math.h>
#include <ozz/base/maths/soa_transform.h>
#include <ozz/base/span.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <memory>

namespace ge::animation
{
namespace
{

// Applies a model-space rotation correction to a joint's local rotation.
//
// A joint's model rotation is parentModel * localRotation, so a correction
// expressed in model space has to be pulled back through the parent before it
// can be composed onto the local rotation. Applying it directly is only correct
// when the parent has no rotation, which is true for the root and wrong for
// every joint below it.
void applyModelSpaceCorrection(std::vector<JointTransform>& pose,
                               const std::vector<glm::mat4>& model,
                               const std::vector<std::int16_t>& parents, std::size_t joint,
                               const glm::quat& correction)
{
    const std::int16_t parent = parents[joint];
    const glm::quat parentModelRotation =
        parent >= 0 && static_cast<std::size_t>(parent) < model.size()
            ? glm::quat_cast(model[static_cast<std::size_t>(parent)])
            : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    const glm::quat localCorrection =
        glm::normalize(glm::inverse(parentModelRotation) * correction * parentModelRotation);
    pose[joint].rotation = glm::normalize(pose[joint].rotation * localCorrection);
}

// Shortest-arc rotation taking `from` to `to`. Both must be unit length. This is
// what glm::rotation computes, written out so the file does not need GLM's
// experimental extensions.
glm::quat rotationBetween(const glm::vec3& from, const glm::vec3& to)
{
    const float dot = glm::clamp(glm::dot(from, to), -1.0f, 1.0f);
    if (dot > 0.999999f) {
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    }
    if (dot < -0.999999f) {
        // Opposite vectors: any perpendicular axis gives a valid 180-degree turn.
        glm::vec3 axis = glm::cross(from, glm::vec3(1.0f, 0.0f, 0.0f));
        if (glm::length(axis) < 1.0e-5f) {
            axis = glm::cross(from, glm::vec3(0.0f, 1.0f, 0.0f));
        }
        return glm::angleAxis(glm::pi<float>(), glm::normalize(axis));
    }
    const glm::vec3 axis = glm::normalize(glm::cross(from, to));
    return glm::angleAxis(std::acos(dot), axis);
}

// Samples one clip at `ratio` into a local-space pose.
bool sampleClip(const Clip& clip, float ratio, ozz::animation::SamplingJob::Context& context,
                std::vector<ozz::math::SoaTransform>& outSoa)
{
    const auto* animation = static_cast<const ozz::animation::Animation*>(clip.ozzAnimation());
    if (animation == nullptr) {
        return false;
    }
    ozz::animation::SamplingJob job;
    job.animation = animation;
    job.context = &context;
    job.ratio = glm::clamp(ratio, 0.0f, 1.0f);
    job.output = ozz::make_span(outSoa);
    return job.Run();
}

// Converts a SoA pose to per-joint transforms.
void soaToJoints(const std::vector<ozz::math::SoaTransform>& soa,
                 std::vector<JointTransform>& outJoints)
{
    const std::size_t jointCount = outJoints.size();
    for (std::size_t i = 0; i < jointCount; ++i) {
        const std::size_t soaIndex = i / 4;
        const std::size_t lane = i % 4;
        if (soaIndex >= soa.size()) {
            break;
        }
        alignas(16) float tx[4];
        alignas(16) float ty[4];
        alignas(16) float tz[4];
        alignas(16) float rx[4];
        alignas(16) float ry[4];
        alignas(16) float rz[4];
        alignas(16) float rw[4];
        alignas(16) float sx[4];
        alignas(16) float sy[4];
        alignas(16) float sz[4];
        ozz::math::StorePtr(soa[soaIndex].translation.x, tx);
        ozz::math::StorePtr(soa[soaIndex].translation.y, ty);
        ozz::math::StorePtr(soa[soaIndex].translation.z, tz);
        ozz::math::StorePtr(soa[soaIndex].rotation.x, rx);
        ozz::math::StorePtr(soa[soaIndex].rotation.y, ry);
        ozz::math::StorePtr(soa[soaIndex].rotation.z, rz);
        ozz::math::StorePtr(soa[soaIndex].rotation.w, rw);
        ozz::math::StorePtr(soa[soaIndex].scale.x, sx);
        ozz::math::StorePtr(soa[soaIndex].scale.y, sy);
        ozz::math::StorePtr(soa[soaIndex].scale.z, sz);
        outJoints[i].translation = glm::vec3(tx[lane], ty[lane], tz[lane]);
        outJoints[i].rotation = glm::quat(rw[lane], rx[lane], ry[lane], rz[lane]);
        outJoints[i].scale = glm::vec3(sx[lane], sy[lane], sz[lane]);
    }
}

// One joint's translation from a SoA pose.
glm::vec3 jointTranslation(const std::vector<ozz::math::SoaTransform>& soa, std::size_t joint)
{
    const std::size_t soaIndex = joint / 4;
    const std::size_t lane = joint % 4;
    if (soaIndex >= soa.size()) {
        return glm::vec3(0.0f);
    }
    alignas(16) float tx[4];
    alignas(16) float ty[4];
    alignas(16) float tz[4];
    ozz::math::StorePtr(soa[soaIndex].translation.x, tx);
    ozz::math::StorePtr(soa[soaIndex].translation.y, ty);
    ozz::math::StorePtr(soa[soaIndex].translation.z, tz);
    return glm::vec3(tx[lane], ty[lane], tz[lane]);
}

// Scales a blend's weights so they sum to `total`, for merging two blends.
void scaleBlendWeights(std::vector<BlendEntry>& entries, float total)
{
    float sum = 0.0f;
    for (const BlendEntry& entry : entries) {
        sum += std::max(entry.weight, 0.0f);
    }
    for (BlendEntry& entry : entries) {
        entry.weight = sum > 1.0e-5f ? std::max(entry.weight, 0.0f) / sum * total : 0.0f;
    }
}

// Blends two local poses by weight.
void blendPoses(const std::vector<JointTransform>& a, const std::vector<JointTransform>& b,
                float weight, std::vector<JointTransform>& out)
{
    const float w = glm::clamp(weight, 0.0f, 1.0f);
    const std::size_t count = std::min({a.size(), b.size(), out.size()});
    for (std::size_t i = 0; i < count; ++i) {
        out[i].translation = glm::mix(a[i].translation, b[i].translation, w);
        out[i].rotation = glm::slerp(a[i].rotation, b[i].rotation, w);
        out[i].scale = glm::mix(a[i].scale, b[i].scale, w);
    }
}

glm::mat4 composeMatrix(const JointTransform& transform)
{
    glm::mat4 m = glm::translate(glm::mat4(1.0f), transform.translation);
    m *= glm::mat4_cast(transform.rotation);
    return glm::scale(m, transform.scale);
}

} // namespace

// ---------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------
struct AnimationPlayer::Impl {
    // One sampling context per clip, keyed by the clip pointer. ozz's context
    // caches the previous sample, which is what makes sampling cheap.
    std::unordered_map<const Clip*, std::unique_ptr<ozz::animation::SamplingJob::Context>>
        samplingContexts;
    std::vector<ozz::math::SoaTransform> soaScratch;
    std::vector<ozz::math::SoaTransform> soaScratchB;
    std::vector<ozz::math::SoaTransform> soaOutput;
    std::vector<JointTransform> poseA;
    std::vector<JointTransform> poseB;
    std::vector<JointTransform> blended;
    std::vector<JointTransform> outgoing;

    ozz::animation::SamplingJob::Context& contextFor(const Clip* clip, int maxTracks)
    {
        auto it = samplingContexts.find(clip);
        if (it == samplingContexts.end()) {
            auto context = std::make_unique<ozz::animation::SamplingJob::Context>(maxTracks);
            auto* raw = context.get();
            samplingContexts.emplace(clip, std::move(context));
            return *raw;
        }
        return *it->second;
    }
};

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------
AnimationPlayer::AnimationPlayer(SkeletonPtr skeleton, const AnimationPlayerConfig& config)
    : m_skeleton(std::move(skeleton)), m_config(config), m_impl(std::make_unique<Impl>())
{
    if (!m_skeleton) {
        m_lastError = "AnimationPlayer requires a skeleton";
        return;
    }
    const std::size_t joints = std::min(m_skeleton->jointCount(), m_config.maxJoints);
    m_jointTransforms.assign(joints, JointTransform{});
    m_jointMatrices.assign(joints, glm::mat4(1.0f));
    m_inverseBindMatrices.assign(joints, glm::mat4(1.0f));

    // The inverse bind pose is the inverse of each joint's model-space rest
    // transform. Computing it once here is what makes jointMatrices() a plain
    // multiply per frame.
    const SkeletonData& data = m_skeleton->data();
    std::vector<glm::mat4> restModel(joints, glm::mat4(1.0f));
    for (std::size_t i = 0; i < joints; ++i) {
        const std::int16_t parent = data.jointParents[i];
        const glm::mat4 local = composeMatrix(data.restPoses[i]);
        restModel[i] = parent >= 0 && static_cast<std::size_t>(parent) < i
                           ? restModel[static_cast<std::size_t>(parent)] * local
                           : local;
        m_inverseBindMatrices[i] = glm::inverse(restModel[i]);
    }

    const std::size_t soaCount = (joints + 3) / 4;
    m_impl->soaScratch.resize(soaCount);
    m_impl->soaScratchB.resize(soaCount);
    m_impl->soaOutput.resize(soaCount);
    m_impl->poseA.assign(joints, JointTransform{});
    m_impl->poseB.assign(joints, JointTransform{});
    m_impl->blended.assign(joints, JointTransform{});
    m_impl->outgoing.assign(joints, JointTransform{});
}

AnimationPlayer::~AnimationPlayer() = default;

// ---------------------------------------------------------------------------
// Base layer
// ---------------------------------------------------------------------------
void AnimationPlayer::play(ClipPtr clip, float speed, bool loop)
{
    if (!clip) {
        m_lastError = "play() requires a clip";
        return;
    }
    BlendEntry entry;
    entry.clip = std::move(clip);
    entry.weight = 1.0f;
    entry.speed = speed;
    entry.loop = loop;
    entry.time = 0.0f;
    m_blend.clear();
    m_blend.push_back(std::move(entry));
    // A direct play cancels the state machine, so the two cannot fight.
    m_currentState.clear();
    m_previousState.clear();
    m_outgoingBlend.clear();
    m_transitionDuration = 0.0f;
    m_transitionElapsed = 0.0f;
}

void AnimationPlayer::setBlend(std::vector<BlendEntry> entries)
{
    m_blend = std::move(entries);
    m_currentState.clear();
    m_previousState.clear();
    m_outgoingBlend.clear();
    m_transitionDuration = 0.0f;
    m_transitionElapsed = 0.0f;
}

void AnimationPlayer::clear()
{
    m_blend.clear();
    m_outgoingBlend.clear();
    m_currentState.clear();
    m_previousState.clear();
    m_transitionDuration = 0.0f;
    m_transitionElapsed = 0.0f;
    m_additiveLayers.clear();
    m_events.clear();
}

// ---------------------------------------------------------------------------
// State machine
// ---------------------------------------------------------------------------
void AnimationPlayer::addState(AnimationState state)
{
    if (state.name.empty()) {
        m_lastError = "state name must not be empty";
        return;
    }
    if (!state.clip) {
        m_lastError = "state '" + state.name + "' has no clip";
        return;
    }
    const std::string name = state.name;
    m_states[name] = std::move(state);
}

void AnimationPlayer::addTransition(AnimationTransition transition)
{
    m_transitions.push_back(std::move(transition));
}

void AnimationPlayer::setCondition(std::string name, bool value)
{
    m_conditions[std::move(name)] = value;
}

bool AnimationPlayer::condition(std::string_view name) const
{
    const auto it = m_conditions.find(std::string(name));
    return it != m_conditions.end() && it->second;
}

bool AnimationPlayer::setState(std::string_view name, float blendTime)
{
    const auto it = m_states.find(std::string(name));
    if (it == m_states.end()) {
        m_lastError = "unknown state '" + std::string(name) + "'";
        return false;
    }
    if (m_currentState == name) {
        return true;
    }
    beginTransition(it->first, it->second, blendTime >= 0.0f ? blendTime : it->second.blendInTime);
    return true;
}

void AnimationPlayer::beginTransition(const std::string& name, const AnimationState& state,
                                      float duration)
{
    // What is on screen now becomes the pose to fade from. Mid-transition that
    // is both sides of the current blend, weighted by how far it has got, so
    // an interrupted transition does not snap either.
    std::vector<BlendEntry> outgoing;
    if (duration > 0.0f && !m_blend.empty()) {
        const float fadeIn =
            m_transitionDuration > 0.0f && !m_outgoingBlend.empty()
                ? glm::clamp(m_transitionElapsed / m_transitionDuration, 0.0f, 1.0f)
                : 1.0f;
        outgoing = std::move(m_outgoingBlend);
        scaleBlendWeights(outgoing, 1.0f - fadeIn);
        std::vector<BlendEntry> current = std::move(m_blend);
        scaleBlendWeights(current, fadeIn);
        for (BlendEntry& entry : current) {
            outgoing.push_back(std::move(entry));
        }
    }
    m_outgoingBlend = std::move(outgoing);

    m_previousState = m_currentState;
    m_currentState = name;
    m_transitionDuration = std::max(duration, 0.0f);
    m_transitionElapsed = 0.0f;
    // Start the new state's clip from the beginning.
    m_blend.clear();
    BlendEntry entry;
    entry.clip = state.clip;
    entry.speed = state.speed;
    entry.loop = state.loop;
    entry.time = 0.0f;
    entry.weight = 1.0f;
    m_blend.push_back(std::move(entry));
}

// ---------------------------------------------------------------------------
// Additive layers
// ---------------------------------------------------------------------------
std::size_t AnimationPlayer::addAdditiveLayer(ClipPtr clip, float weight)
{
    if (!clip) {
        m_lastError = "additive layer requires a clip";
        return static_cast<std::size_t>(-1);
    }
    AdditiveLayer layer;
    layer.entry.clip = std::move(clip);
    layer.entry.weight = 1.0f;
    layer.entry.speed = 1.0f;
    layer.entry.loop = true;
    layer.entry.time = 0.0f;
    layer.weight = glm::clamp(weight, 0.0f, 1.0f);
    m_additiveLayers.push_back(std::move(layer));
    return m_additiveLayers.size() - 1;
}

void AnimationPlayer::setAdditiveWeight(std::size_t layer, float weight)
{
    if (layer < m_additiveLayers.size()) {
        m_additiveLayers[layer].weight = glm::clamp(weight, 0.0f, 1.0f);
    }
}

void AnimationPlayer::removeAdditiveLayer(std::size_t layer)
{
    if (layer < m_additiveLayers.size()) {
        m_additiveLayers.erase(m_additiveLayers.begin() + static_cast<std::ptrdiff_t>(layer));
    }
}

// ---------------------------------------------------------------------------
// IK
// ---------------------------------------------------------------------------
void AnimationPlayer::setTwoBoneIK(const TwoBoneIK& ik)
{
    for (TwoBoneIK& existing : m_twoBoneIKs) {
        if (existing.startJoint == ik.startJoint && existing.midJoint == ik.midJoint &&
            existing.endJoint == ik.endJoint) {
            existing = ik;
            return;
        }
    }
    m_twoBoneIKs.push_back(ik);
}

void AnimationPlayer::setAimIK(const AimIK& ik)
{
    for (AimIK& existing : m_aimIKs) {
        if (existing.joint == ik.joint) {
            existing = ik;
            return;
        }
    }
    m_aimIKs.push_back(ik);
}

void AnimationPlayer::clearIK()
{
    m_twoBoneIKs.clear();
    m_aimIKs.clear();
}

// ---------------------------------------------------------------------------
// Update
// ---------------------------------------------------------------------------
void AnimationPlayer::advanceClip(BlendEntry& entry, float deltaSeconds)
{
    if (!entry.clip) {
        return;
    }
    const float duration = entry.clip->duration();
    entry.time += deltaSeconds * entry.speed;
    if (duration <= 0.0f) {
        entry.time = 0.0f;
        return;
    }
    if (entry.loop) {
        // Wrap into [0, duration). A negative speed wraps backwards.
        entry.time = std::fmod(entry.time, duration);
        if (entry.time < 0.0f) {
            entry.time += duration;
        }
    } else {
        entry.time = glm::clamp(entry.time, 0.0f, duration);
    }
}

int AnimationPlayer::rootJointIndex() const
{
    return m_config.rootJoint.empty() ? 0 : m_skeleton->findJoint(m_config.rootJoint);
}

glm::vec3 AnimationPlayer::rootTranslationAt(const Clip& clip, float time)
{
    const int root = rootJointIndex();
    const float duration = clip.duration();
    if (root < 0 || duration <= 0.0f) {
        return glm::vec3(0.0f);
    }
    auto& context = m_impl->contextFor(&clip, static_cast<int>(clip.data().jointCount));
    if (!sampleClip(clip, time / duration, context, m_impl->soaScratchB)) {
        return glm::vec3(0.0f);
    }
    return jointTranslation(m_impl->soaScratchB, static_cast<std::size_t>(root));
}

void AnimationPlayer::advanceWithRootMotion(BlendEntry& entry, float deltaSeconds,
                                            float motionWeight)
{
    const float before = entry.time;
    const float unwrapped = before + deltaSeconds * entry.speed;
    advanceClip(entry, deltaSeconds);
    if (!m_config.extractRootMotion || !entry.clip || motionWeight <= 1.0e-5f) {
        return;
    }
    const Clip& clip = *entry.clip;
    const float duration = clip.duration();
    if (duration <= 0.0f) {
        return;
    }
    // The displacement since the last update, not the sampled position: a clip
    // that moves the root 1 m per second reports 0.1 m for a 0.1 s update. A
    // clamped, finished clip reports nothing.
    glm::vec3 delta = rootTranslationAt(clip, entry.time) - rootTranslationAt(clip, before);
    if (entry.loop) {
        // Each wrap adds one full cycle of motion (negative when playing
        // backwards).
        const float cycles = std::floor(unwrapped / duration);
        if (cycles != 0.0f) {
            delta += cycles * (rootTranslationAt(clip, duration) - rootTranslationAt(clip, 0.0f));
        }
    }
    m_frameRootDelta += delta * motionWeight;
}

void AnimationPlayer::sampleBlend(std::vector<BlendEntry>& entries,
                                  std::vector<JointTransform>& outPose, float deltaSeconds,
                                  float motionWeight)
{
    const std::size_t joints = outPose.size();
    if (entries.empty()) {
        // No clip: hold the rest pose.
        const SkeletonData& data = m_skeleton->data();
        for (std::size_t i = 0; i < joints; ++i) {
            outPose[i] = data.restPoses[i];
        }
        return;
    }

    // A single clip at full weight is the common case and skips the blend. A
    // zero weight is not the common case: it must fall back to the rest pose,
    // so it goes through the general path below.
    if (entries.size() == 1 && entries.front().weight > 1.0e-5f) {
        BlendEntry& entry = entries.front();
        advanceWithRootMotion(entry, deltaSeconds, motionWeight);
        const float duration = entry.clip->duration();
        const float ratio = duration > 0.0f ? entry.time / duration : 0.0f;
        auto& context =
            m_impl->contextFor(entry.clip.get(), static_cast<int>(entry.clip->data().jointCount));
        if (sampleClip(*entry.clip, ratio, context, m_impl->soaScratch)) {
            soaToJoints(m_impl->soaScratch, outPose);
            return;
        }
        const SkeletonData& data = m_skeleton->data();
        for (std::size_t i = 0; i < joints; ++i) {
            outPose[i] = data.restPoses[i];
        }
        return;
    }

    // Normalize the weights, then blend pairwise. A weighted sum of more than
    // two clips is folded left to right, which is exact for the common
    // locomotion blend (idle/walk/run).
    float totalWeight = 0.0f;
    for (const BlendEntry& entry : entries) {
        totalWeight += std::max(entry.weight, 0.0f);
    }
    for (BlendEntry& entry : entries) {
        // Every clip keeps time, even at zero weight; root motion is weighted
        // by each clip's share of the blend.
        const float share =
            totalWeight > 1.0e-5f ? std::max(entry.weight, 0.0f) / totalWeight : 0.0f;
        advanceWithRootMotion(entry, deltaSeconds, share * motionWeight);
    }
    if (totalWeight <= 1.0e-5f) {
        const SkeletonData& data = m_skeleton->data();
        for (std::size_t i = 0; i < joints; ++i) {
            outPose[i] = data.restPoses[i];
        }
        return;
    }

    bool first = true;
    float accumulated = 0.0f;
    for (BlendEntry& entry : entries) {
        const float weight = std::max(entry.weight, 0.0f) / totalWeight;
        if (weight <= 1.0e-5f) {
            continue;
        }
        const float duration = entry.clip->duration();
        const float ratio = duration > 0.0f ? entry.time / duration : 0.0f;
        auto& context =
            m_impl->contextFor(entry.clip.get(), static_cast<int>(entry.clip->data().jointCount));
        std::vector<JointTransform>& target = first ? m_impl->poseA : m_impl->poseB;
        target.assign(joints, JointTransform{});
        if (!sampleClip(*entry.clip, ratio, context, m_impl->soaScratch)) {
            continue;
        }
        soaToJoints(m_impl->soaScratch, target);

        if (first) {
            outPose = target;
            accumulated = weight;
            first = false;
        } else {
            // Blend the running result toward this clip by its share of the
            // weight accumulated so far.
            const float blendWeight = weight / (accumulated + weight);
            blendPoses(outPose, target, blendWeight, outPose);
            accumulated += weight;
        }
    }
}

void AnimationPlayer::sampleStateMachine(std::vector<JointTransform>& outPose, float deltaSeconds)
{
    // Evaluate transitions from the current state. The first true condition
    // wins, so declaration order is priority order.
    if (!m_currentState.empty()) {
        for (const AnimationTransition& transition : m_transitions) {
            if (!transition.from.empty() && transition.from != m_currentState) {
                continue;
            }
            if (transition.to == m_currentState && !transition.allowSelf) {
                continue;
            }
            if (!condition(transition.condition)) {
                continue;
            }
            if (m_states.find(transition.to) == m_states.end()) {
                continue;
            }
            // A transition to the current state is a restart (allowSelf), and
            // must reset the clip to zero just like a change of state. Skipping
            // it here is what made a re-triggerable attack play through once and
            // never restart.
            beginTransition(transition.to, m_states[transition.to], transition.blendTime);
            break;
        }
    }

    if (m_transitionDuration > 0.0f && !m_outgoingBlend.empty()) {
        // Cross-fade: the outgoing clips keep playing and fade out while the
        // new state fades in over the blend time.
        const float fadeIn =
            glm::clamp((m_transitionElapsed + deltaSeconds) / m_transitionDuration, 0.0f, 1.0f);
        sampleBlend(m_outgoingBlend, m_impl->outgoing, deltaSeconds, 1.0f - fadeIn);
        sampleBlend(m_blend, outPose, deltaSeconds, fadeIn);
        blendPoses(m_impl->outgoing, outPose, fadeIn, outPose);
        return;
    }
    sampleBlend(m_blend, outPose, deltaSeconds, 1.0f);
}

void AnimationPlayer::applyAdditiveLayers(std::vector<JointTransform>& pose, float deltaSeconds)
{
    const std::size_t joints = pose.size();
    for (AdditiveLayer& layer : m_additiveLayers) {
        if (!layer.entry.clip) {
            continue;
        }

        // Capture the clip's first frame once, *before* advancing it: the
        // additive delta is measured from that frame, which is what makes the
        // layer independent of the base pose. Capturing after the advance would
        // measure the delta from wherever the clip happened to be on the first
        // update, and the layer would contribute almost nothing.
        if (!layer.referenceCaptured) {
            auto& context = m_impl->contextFor(
                layer.entry.clip.get(), static_cast<int>(layer.entry.clip->data().jointCount));
            std::vector<JointTransform> reference(joints, JointTransform{});
            if (sampleClip(*layer.entry.clip, 0.0f, context, m_impl->soaScratch)) {
                soaToJoints(m_impl->soaScratch, reference);
                layer.referencePose = std::move(reference);
                layer.referenceCaptured = true;
            }
        }
        if (!layer.referenceCaptured) {
            continue;
        }

        advanceClip(layer.entry, deltaSeconds);
        if (layer.weight <= 1.0e-5f) {
            continue;
        }

        const float duration = layer.entry.clip->duration();
        const float ratio = duration > 0.0f ? layer.entry.time / duration : 0.0f;
        auto& context = m_impl->contextFor(layer.entry.clip.get(),
                                           static_cast<int>(layer.entry.clip->data().jointCount));
        std::vector<JointTransform>& sampled = m_impl->poseB;
        sampled.assign(joints, JointTransform{});
        if (!sampleClip(*layer.entry.clip, ratio, context, m_impl->soaScratch)) {
            continue;
        }
        soaToJoints(m_impl->soaScratch, sampled);

        // Add the delta (sampled - reference) scaled by the layer weight.
        const std::size_t count = std::min({joints, sampled.size(), layer.referencePose.size()});
        for (std::size_t i = 0; i < count; ++i) {
            const glm::vec3 deltaTranslation =
                (sampled[i].translation - layer.referencePose[i].translation) * layer.weight;
            const glm::quat deltaRotation = glm::slerp(
                glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
                sampled[i].rotation * glm::inverse(layer.referencePose[i].rotation), layer.weight);
            pose[i].translation += deltaTranslation;
            pose[i].rotation = glm::normalize(pose[i].rotation * deltaRotation);
        }
    }
}

void AnimationPlayer::extractRootMotionFromPose(std::vector<JointTransform>& localPose)
{
    if (!m_config.extractRootMotion) {
        return;
    }
    const int rootIndex =
        m_config.rootJoint.empty() ? 0 : m_skeleton->findJoint(m_config.rootJoint);
    if (rootIndex < 0 || static_cast<std::size_t>(rootIndex) >= localPose.size()) {
        return;
    }
    JointTransform& root = localPose[static_cast<std::size_t>(rootIndex)];
    // The root's displacement this update (sampled per clip while advancing)
    // is the motion. Removing the root's translation keeps the mesh anchored to
    // the character while gameplay applies the motion to the controller.
    m_rootMotion.translation += m_frameRootDelta;
    m_rootMotion.rotation = root.rotation;
    m_rootMotion.hasMotion = glm::length(m_rootMotion.translation) > 1.0e-6f;
    root.translation = glm::vec3(0.0f);
}

void AnimationPlayer::computeModelSpace(const std::vector<JointTransform>& localPose)
{
    const std::size_t joints = localPose.size();
    const SkeletonData& data = m_skeleton->data();
    std::vector<glm::mat4> model(joints, glm::mat4(1.0f));
    for (std::size_t i = 0; i < joints; ++i) {
        const std::int16_t parent = data.jointParents[i];
        const glm::mat4 local = composeMatrix(localPose[i]);
        model[i] = parent >= 0 && static_cast<std::size_t>(parent) < i
                       ? model[static_cast<std::size_t>(parent)] * local
                       : local;
    }
    for (std::size_t i = 0; i < joints; ++i) {
        m_jointTransforms[i].translation = glm::vec3(model[i][3]);
        m_jointTransforms[i].rotation = glm::quat_cast(model[i]);
        m_jointTransforms[i].scale =
            glm::vec3(glm::length(glm::vec3(model[i][0])), glm::length(glm::vec3(model[i][1])),
                      glm::length(glm::vec3(model[i][2])));
        m_jointMatrices[i] = model[i] * m_inverseBindMatrices[i];
    }
}

void AnimationPlayer::applyIK(std::vector<JointTransform>& pose)
{
    if (m_twoBoneIKs.empty() && m_aimIKs.empty()) {
        return;
    }

    // IK works in model space, so convert, solve, and write the corrected
    // rotations back into the local pose before the final model-space pass.
    const std::size_t joints = pose.size();
    const SkeletonData& data = m_skeleton->data();
    std::vector<glm::mat4> model(joints, glm::mat4(1.0f));
    for (std::size_t i = 0; i < joints; ++i) {
        const std::int16_t parent = data.jointParents[i];
        const glm::mat4 local = composeMatrix(pose[i]);
        model[i] = parent >= 0 && static_cast<std::size_t>(parent) < i
                       ? model[static_cast<std::size_t>(parent)] * local
                       : local;
    }

    auto jointModelPosition = [&model](int index) {
        return glm::vec3(model[static_cast<std::size_t>(index)][3]);
    };

    for (const TwoBoneIK& ik : m_twoBoneIKs) {
        if (!ik.enabled || ik.weight <= 1.0e-5f) {
            continue;
        }
        const int start = m_skeleton->findJoint(ik.startJoint);
        const int mid = m_skeleton->findJoint(ik.midJoint);
        const int end = m_skeleton->findJoint(ik.endJoint);
        if (start < 0 || mid < 0 || end < 0) {
            continue;
        }

        // A geometric two-bone solve, done by placing the mid joint directly
        // rather than by composing two rotations. The mid joint sits on a circle
        // around the start->target axis; its position is fully determined by the
        // law of cosines plus the pole vector, and rotating each bone to point
        // at the next placed joint is then unambiguous. Composing rotations
        // instead requires getting two independent bend signs right, which is
        // where a hand-rolled solve usually goes wrong.
        const glm::vec3 startPos = jointModelPosition(start);
        const glm::vec3 midPos = jointModelPosition(mid);
        const glm::vec3 endPos = jointModelPosition(end);
        const float upperLength = glm::length(midPos - startPos);
        const float lowerLength = glm::length(endPos - midPos);
        if (upperLength < 1.0e-5f || lowerLength < 1.0e-5f) {
            continue;
        }

        glm::vec3 toTarget = ik.target - startPos;
        const float targetDistance = glm::length(toTarget);
        if (targetDistance < 1.0e-5f) {
            continue;
        }
        const glm::vec3 targetDir = toTarget / targetDistance;
        // Clamp the reach so the law of cosines stays in domain.
        const float reach =
            glm::clamp(targetDistance, std::abs(upperLength - lowerLength) + 1.0e-4f,
                       upperLength + lowerLength - 1.0e-4f);

        // Distance from the start joint to the mid joint's projection on the
        // start->target axis.
        const float alongAxis =
            glm::clamp((upperLength * upperLength + reach * reach - lowerLength * lowerLength) /
                           (2.0f * reach),
                       0.0f, upperLength);
        // Radius of the circle the mid joint lies on.
        const float radiusSq = std::max(upperLength * upperLength - alongAxis * alongAxis, 0.0f);
        const float radius = std::sqrt(radiusSq);

        // The bend plane: perpendicular to the target direction, oriented by the
        // pole vector.
        glm::vec3 poleDir = ik.poleVector;
        if (glm::length(poleDir) < 1.0e-5f) {
            poleDir = glm::vec3(0.0f, 0.0f, 1.0f);
        }
        poleDir = glm::normalize(poleDir);
        glm::vec3 bendDir = poleDir - targetDir * glm::dot(poleDir, targetDir);
        if (glm::length(bendDir) < 1.0e-5f) {
            // The pole is parallel to the target: pick any perpendicular.
            bendDir = glm::cross(targetDir, glm::vec3(1.0f, 0.0f, 0.0f));
            if (glm::length(bendDir) < 1.0e-5f) {
                bendDir = glm::cross(targetDir, glm::vec3(0.0f, 1.0f, 0.0f));
            }
        }
        bendDir = glm::normalize(bendDir);

        // Where the mid joint must be.
        const glm::vec3 desiredMid = startPos + targetDir * alongAxis + bendDir * radius;

        // Rotate the start joint so the upper bone points at desiredMid.
        const glm::vec3 currentUpper = glm::normalize(midPos - startPos);
        const glm::vec3 desiredUpper = glm::normalize(desiredMid - startPos);
        const glm::quat startCorrection =
            glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
                       rotationBetween(currentUpper, desiredUpper), ik.weight);
        applyModelSpaceCorrection(pose, model, data.jointParents, static_cast<std::size_t>(start),
                                  startCorrection);

        // Recompute the chain so the mid joint's position reflects the start
        // joint's new rotation.
        for (std::size_t i = 0; i < joints; ++i) {
            const std::int16_t parent = data.jointParents[i];
            const glm::mat4 local = composeMatrix(pose[i]);
            model[i] = parent >= 0 && static_cast<std::size_t>(parent) < i
                           ? model[static_cast<std::size_t>(parent)] * local
                           : local;
        }

        // Rotate the mid joint so the lower bone points from the (new) mid
        // position at the target.
        const glm::vec3 newMidPos = jointModelPosition(mid);
        const glm::vec3 newEndPos = jointModelPosition(end);
        const glm::vec3 currentLower = glm::normalize(newEndPos - newMidPos);
        const glm::vec3 desiredLower = glm::normalize(ik.target - newMidPos);
        const glm::quat midCorrection =
            glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
                       rotationBetween(currentLower, desiredLower), ik.weight);
        applyModelSpaceCorrection(pose, model, data.jointParents, static_cast<std::size_t>(mid),
                                  midCorrection);

        for (std::size_t i = 0; i < joints; ++i) {
            const std::int16_t parent = data.jointParents[i];
            const glm::mat4 local = composeMatrix(pose[i]);
            model[i] = parent >= 0 && static_cast<std::size_t>(parent) < i
                           ? model[static_cast<std::size_t>(parent)] * local
                           : local;
        }
    }

    for (const AimIK& ik : m_aimIKs) {
        if (!ik.enabled || ik.weight <= 1.0e-5f) {
            continue;
        }
        const int joint = m_skeleton->findJoint(ik.joint);
        if (joint < 0) {
            continue;
        }
        const glm::vec3 jointPos = jointModelPosition(joint);
        glm::vec3 toTarget = ik.target - jointPos;
        const float distance = glm::length(toTarget);
        if (distance < 1.0e-5f) {
            continue;
        }
        toTarget /= distance;

        // The joint's current forward axis in model space.
        const glm::mat4& jointMatrix = model[static_cast<std::size_t>(joint)];
        const glm::vec3 currentForward =
            glm::normalize(glm::vec3(jointMatrix * glm::vec4(ik.forwardAxis, 0.0f)));
        if (glm::length(currentForward) < 1.0e-5f) {
            continue;
        }
        const glm::quat aim = rotationBetween(currentForward, toTarget);
        const glm::quat correction = glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), aim, ik.weight);
        applyModelSpaceCorrection(pose, model, data.jointParents, static_cast<std::size_t>(joint),
                                  correction);

        for (std::size_t i = 0; i < joints; ++i) {
            const std::int16_t parent = data.jointParents[i];
            const glm::mat4 local = composeMatrix(pose[i]);
            model[i] = parent >= 0 && static_cast<std::size_t>(parent) < i
                           ? model[static_cast<std::size_t>(parent)] * local
                           : local;
        }
    }
}

void AnimationPlayer::evaluateEvents(float deltaSeconds)
{
    (void)deltaSeconds;
    m_events.clear();
    if (m_blend.empty() || !m_blend.front().clip) {
        return;
    }
    const Clip& clip = *m_blend.front().clip;
    const ClipData& data = clip.data();
    if (data.eventTracks.empty() || data.sampleCount == 0) {
        return;
    }
    const float duration = clip.duration();
    const float ratio = duration > 0.0f ? m_blend.front().time / duration : 0.0f;
    const std::size_t sample =
        std::min(static_cast<std::size_t>(ratio * static_cast<float>(data.sampleCount - 1) + 0.5f),
                 data.sampleCount - 1);

    for (const ClipData::EventTrack& track : data.eventTracks) {
        if (sample >= track.values.size()) {
            continue;
        }
        const float value = track.values[sample];
        const bool above = value >= track.threshold;
        const auto previousIt = m_previousEventValues.find(track.name);
        const bool wasAbove =
            previousIt != m_previousEventValues.end() && previousIt->second >= 0.5f;
        if (above && !wasAbove) {
            m_events.push_back({track.name, m_blend.front().time, true});
        } else if (!above && wasAbove) {
            m_events.push_back({track.name, m_blend.front().time, false});
        }
        m_previousEventValues[track.name] = above ? 1.0f : 0.0f;
    }
}

void AnimationPlayer::update(float deltaSeconds)
{
    if (!m_skeleton) {
        return;
    }
    const float dt = std::max(deltaSeconds, 0.0f);
    m_elapsed += dt;

    // 1-2. Sample the base layer.
    m_frameRootDelta = glm::vec3(0.0f);
    std::vector<JointTransform>& pose = m_impl->blended;
    pose.assign(m_jointTransforms.size(), JointTransform{});
    if (!m_currentState.empty()) {
        sampleStateMachine(pose, dt);
    } else {
        sampleBlend(m_blend, pose, dt, 1.0f);
    }

    // 3. Additive layers.
    applyAdditiveLayers(pose, dt);

    // 4. Root motion.
    extractRootMotionFromPose(pose);

    // 5-6. Model space, then IK.
    computeModelSpace(pose);
    applyIK(pose);

    // 7. Final model-space pass after IK corrections.
    computeModelSpace(pose);

    // 8. Events.
    evaluateEvents(dt);

    // Cross-fade bookkeeping.
    if (m_transitionDuration > 0.0f) {
        m_transitionElapsed += dt;
        if (m_transitionElapsed >= m_transitionDuration) {
            m_previousState.clear();
            m_outgoingBlend.clear();
            m_transitionDuration = 0.0f;
            m_transitionElapsed = 0.0f;
        }
    }
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------
bool AnimationPlayer::jointTransform(std::string_view name, JointTransform& outTransform) const
{
    if (!m_skeleton) {
        return false;
    }
    const int index = m_skeleton->findJoint(name);
    if (index < 0 || static_cast<std::size_t>(index) >= m_jointTransforms.size()) {
        return false;
    }
    outTransform = m_jointTransforms[static_cast<std::size_t>(index)];
    return true;
}

void AnimationPlayer::consumeRootMotion()
{
    m_rootMotion.translation = glm::vec3(0.0f);
    m_rootMotion.rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    m_rootMotion.hasMotion = false;
}

} // namespace ge::animation
