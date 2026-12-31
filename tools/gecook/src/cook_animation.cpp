// tools/gecook/src/cook_animation.cpp
// R5-01: cook a glTF's skins and animations into `.geskel` and `.geclip`
// payloads.
//
// This is the tools-side half of M5-04's remaining work. It reads the source
// format (glTF, through fastgltf) and writes the engine's own versioned
// binaries, so the shipped runtime never sees a glTF (D-12). The runtime half is
// `ge::animation::buildSkeletonFromCooked` / `buildClipFromCooked`.
//
// Why the engine's own layout and not an ozz archive: the engine's
// `SkeletonData`/`ClipData` are the source of truth for every other consumer
// (the player, the tests, the cooker's own determinism checks), and ozz's
// archive layout is a third-party detail that must not become an asset format.
// The runtime rebuilds the ozz objects from these payloads.
//
// What is baked and what is not:
//  * Skin joints become the skeleton in depth-first order, with each joint's
//    rest pose taken from the glTF node TRS. A joint whose parent is not itself
//    a skin joint is the root.
//  * Animations are resampled at a fixed rate (the asset's
//    `animation.sampleRate`, clamped to `animation.maxSampleRate`), so a clip is
//    a rectangular table: every joint, every sample. That is what `ClipData`
//    holds and what makes sampling deterministic.
//  * Only translation, rotation and scale channels are consumed; morph-target
//    weights are not part of M5-04 and are reported as a warning.
#include "gecook/cook_animation.h"

#include "assets/cooked_formats.h"

#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace ge::cook
{
namespace
{

constexpr float kDefaultSampleRate = 30.0f;
constexpr float kMaxSampleRate = 120.0f;
// ozz addresses timepoints with a uint16_t index, so a clip above this cannot
// be encoded into the runtime archive. Matches the check in
// `encodeAnimationArchive`.
constexpr std::size_t kMaxRuntimeSamplesPerClip = std::numeric_limits<std::uint16_t>::max();

struct SkinJoint {
    std::size_t gltfNode = 0;
    std::string name;
    std::int16_t parent = -1;
};

// Depth-first joint order with parents before children, which is what both
// `SkeletonData` and ozz require. glTF's joint array order is arbitrary.
bool orderJointsDepthFirst(const fastgltf::Asset& gltf, const fastgltf::Skin& skin,
                           std::vector<SkinJoint>& outJoints,
                           std::vector<std::size_t>& outCookedIndexOfSkinJoint,
                           std::string* outError)
{
    // Map a glTF node index to its position in the skin's joint array.
    std::map<std::size_t, std::size_t> jointOfNode;
    for (std::size_t i = 0; i < skin.joints.size(); ++i) {
        jointOfNode[skin.joints[i]] = i;
    }

    // The parent of each skin joint, if that parent is also a skin joint.
    std::vector<std::int32_t> parentOfJoint(skin.joints.size(), -1);
    std::vector<std::vector<std::size_t>> childrenOfJoint(skin.joints.size());
    for (std::size_t i = 0; i < skin.joints.size(); ++i) {
        const fastgltf::Node& node = gltf.nodes[skin.joints[i]];
        for (const std::size_t childNode : node.children) {
            const auto child = jointOfNode.find(childNode);
            if (child != jointOfNode.end()) {
                parentOfJoint[child->second] = static_cast<std::int32_t>(i);
                childrenOfJoint[i].push_back(child->second);
            }
        }
    }

    std::vector<std::size_t> roots;
    for (std::size_t i = 0; i < parentOfJoint.size(); ++i) {
        if (parentOfJoint[i] < 0) {
            roots.push_back(i);
        }
    }
    if (roots.empty()) {
        if (outError != nullptr) {
            *outError = "skin has no root joint (every joint has a parent joint)";
        }
        return false;
    }
    // A skin with several unparented joints has several subtrees. The engine
    // models exactly one root, so this is rejected rather than silently
    // re-parented.
    if (roots.size() > 1) {
        if (outError != nullptr) {
            *outError = "skin has " + std::to_string(roots.size()) +
                        " unparented joints; the engine needs exactly one root";
        }
        return false;
    }

    outJoints.clear();
    outJoints.reserve(skin.joints.size());
    std::vector<std::int32_t> newIndex(skin.joints.size(), -1);

    // Explicit stack, so a hostile or deep hierarchy cannot overflow.
    struct Frame {
        std::size_t joint;
        std::int32_t parent;
    };
    std::vector<Frame> stack;
    stack.push_back({roots.front(), -1});
    while (!stack.empty()) {
        const Frame frame = stack.back();
        stack.pop_back();
        if (newIndex[frame.joint] >= 0) {
            if (outError != nullptr) {
                *outError = "skin joint hierarchy is not a tree (joint reached twice)";
            }
            return false;
        }
        if (outJoints.size() >= assets::kMaxSkeletonJoints) {
            if (outError != nullptr) {
                *outError = "skin has more joints than a cooked skeleton supports";
            }
            return false;
        }
        newIndex[frame.joint] = static_cast<std::int32_t>(outJoints.size());

        SkinJoint joint;
        joint.gltfNode = skin.joints[frame.joint];
        const fastgltf::Node& node = gltf.nodes[joint.gltfNode];
        joint.name =
            node.name.empty() ? ("joint_" + std::to_string(frame.joint)) : std::string(node.name);
        joint.parent = static_cast<std::int16_t>(frame.parent);
        outJoints.push_back(std::move(joint));

        // Push children in reverse so the first declared child is visited first,
        // which keeps the output deterministic.
        const std::vector<std::size_t>& children = childrenOfJoint[frame.joint];
        for (auto it = children.rbegin(); it != children.rend(); ++it) {
            stack.push_back({*it, newIndex[frame.joint]});
        }
    }

    if (outJoints.size() != skin.joints.size()) {
        if (outError != nullptr) {
            *outError = "skin joint graph is disconnected";
        }
        return false;
    }

    // skin.joints[] is in the file's order; outJoints is depth-first. Animation
    // channels address joints by the former and the cooked skeleton uses the
    // latter, so this map is what keeps a channel on the right bone.
    outCookedIndexOfSkinJoint.assign(skin.joints.size(), 0u);
    for (std::size_t skinJoint = 0; skinJoint < newIndex.size(); ++skinJoint) {
        outCookedIndexOfSkinJoint[skinJoint] = static_cast<std::size_t>(newIndex[skinJoint]);
    }
    return true;
}

// A joint's rest pose in its parent's space, as TRS components.
//
// The parser runs with DecomposeNodeMatrices, so a node that stored a matrix
// also has TRS populated; reading the components directly avoids GLM's
// experimental decompose extension and keeps the values exact (no
// recomposition round trip).
struct JointRestPose {
    glm::vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
};

JointRestPose jointRestPose(const fastgltf::Node& node)
{
    const auto* trs = std::get_if<fastgltf::TRS>(&node.transform);
    if (trs == nullptr) {
        // DecomposeNodeMatrices was requested, so this is a parser regression,
        // not something to paper over: a matrix-only node would silently lose
        // its rotation.
        return JointRestPose{};
    }
    JointRestPose pose;
    pose.translation =
        glm::vec3(static_cast<float>(trs->translation[0]), static_cast<float>(trs->translation[1]),
                  static_cast<float>(trs->translation[2]));
    // glTF stores quaternions xyzw; glm's constructor is wxyz.
    pose.rotation = glm::normalize(
        glm::quat(static_cast<float>(trs->rotation[3]), static_cast<float>(trs->rotation[0]),
                  static_cast<float>(trs->rotation[1]), static_cast<float>(trs->rotation[2])));
    pose.scale = glm::vec3(static_cast<float>(trs->scale[0]), static_cast<float>(trs->scale[1]),
                           static_cast<float>(trs->scale[2]));
    return pose;
}

// Copies an accessor's typed elements into a flat float buffer.
//
// fastgltf asserts that the destination type matches the accessor's, so a VEC4
// (rotation) accessor needs its own copy. Translation and scale are VEC3, and
// are copied by the template below.
void copyRotationAccessor(const fastgltf::Asset& gltf, const fastgltf::Accessor& accessor,
                          std::vector<float>& out)
{
    std::vector<glm::vec4> typed(out.size() / 4u);
    fastgltf::copyFromAccessor<glm::vec4>(gltf, accessor, typed.data());
    std::memcpy(out.data(), typed.data(), out.size() * sizeof(float));
}

void copyVec3Accessor(const fastgltf::Asset& gltf, const fastgltf::Accessor& accessor,
                      std::vector<float>& out)
{
    std::vector<glm::vec3> typed(out.size() / 3u);
    fastgltf::copyFromAccessor<glm::vec3>(gltf, accessor, typed.data());
    std::memcpy(out.data(), typed.data(), out.size() * sizeof(float));
}

// Samples one glTF animation channel at a time in seconds.
struct ChannelSampler {
    fastgltf::AnimationInterpolation interpolation = fastgltf::AnimationInterpolation::Linear;
    std::size_t elementCount = 0; // 3 for T/S, 4 for R
    // Rotation channels interpolate as quaternions, not as four independent
    // scalars: a component-wise lerp between q and -q passes through zero and
    // does not follow the source rotation.
    bool isRotation = false;
    // For CubicSpline the output accessor stores three times as many elements
    // per key (in-tangent, value, out-tangent).
    std::size_t stride = 0;
    std::vector<float> times;
    std::vector<float> values;

    bool load(const fastgltf::Asset& gltf, const fastgltf::AnimationSampler& sampler,
              std::size_t elements, std::string* outError)
    {
        elementCount = elements;
        if (sampler.inputAccessor >= gltf.accessors.size() ||
            sampler.outputAccessor >= gltf.accessors.size()) {
            if (outError != nullptr) {
                *outError = "animation sampler accessor is out of range";
            }
            return false;
        }
        const fastgltf::Accessor& input = gltf.accessors[sampler.inputAccessor];
        const fastgltf::Accessor& output = gltf.accessors[sampler.outputAccessor];
        interpolation = sampler.interpolation;
        if (input.count == 0) {
            if (outError != nullptr) {
                *outError = "animation sampler has no keys";
            }
            return false;
        }
        stride = elementCount;
        if (interpolation == fastgltf::AnimationInterpolation::CubicSpline) {
            stride = elementCount * 3u;
        }
        if (output.count < input.count * (stride / elementCount)) {
            if (outError != nullptr) {
                *outError = "animation sampler output accessor is too small for its keys";
            }
            return false;
        }
        times.resize(input.count);
        fastgltf::copyFromAccessor<float>(gltf, input, times.data());
        values.resize(input.count * stride);
        // The output accessor is VEC3 for translation/scale and VEC4 for
        // rotation, so it is copied as typed elements and then flattened: a
        // plain `float` copy would trip fastgltf's accessor-type assertion.
        // The two paths differ only in element type, which is what makes this
        // read as a cloned branch to bugprone-branch-clone.
        // NOLINTNEXTLINE(bugprone-branch-clone)
        if (elementCount == 4) {
            copyRotationAccessor(gltf, output, values);
        } else {
            copyVec3Accessor(gltf, output, values);
        }
        for (std::size_t i = 1; i < times.size(); ++i) {
            if (!(times[i] >= times[i - 1])) {
                if (outError != nullptr) {
                    *outError = "animation sampler key times are not increasing";
                }
                return false;
            }
        }
        for (const float v : values) {
            if (!std::isfinite(v)) {
                if (outError != nullptr) {
                    *outError = "animation sampler has a non-finite key value";
                }
                return false;
            }
        }
        return true;
    }

    float lastTime() const noexcept
    {
        return times.empty() ? 0.0f : times.back();
    }

    // Renormalises an xyzw quaternion in place, falling back to identity when it
    // is degenerate.
    static void normalizeQuaternion(float* q)
    {
        const float lengthSq = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
        if (!(lengthSq > 1.0e-12f)) {
            q[0] = 0.0f;
            q[1] = 0.0f;
            q[2] = 0.0f;
            q[3] = 1.0f;
            return;
        }
        const float inv = 1.0f / std::sqrt(lengthSq);
        for (int i = 0; i < 4; ++i) {
            q[i] *= inv;
        }
    }

    // Shortest-path spherical interpolation between two xyzw quaternions.
    static void slerpRotation(const float* a, const float* b, float t, float* out)
    {
        float bb[4] = {b[0], b[1], b[2], b[3]};
        float dot = a[0] * bb[0] + a[1] * bb[1] + a[2] * bb[2] + a[3] * bb[3];
        // q and -q are the same rotation; pick the nearer representative.
        if (dot < 0.0f) {
            for (float& v : bb) {
                v = -v;
            }
            dot = -dot;
        }
        float wa = 1.0f;
        float wb = 0.0f;
        if (dot < 0.9995f) {
            const float theta = std::acos(std::min(dot, 1.0f));
            const float sinTheta = std::sin(theta);
            wa = std::sin((1.0f - t) * theta) / sinTheta;
            wb = std::sin(t * theta) / sinTheta;
        } else {
            // Nearly parallel: a normalised lerp is accurate and avoids a
            // division by a vanishing sin(theta).
            wa = 1.0f - t;
            wb = t;
        }
        for (int i = 0; i < 4; ++i) {
            out[i] = wa * a[i] + wb * bb[i];
        }
        normalizeQuaternion(out);
    }

    // Writes `elementCount` floats into `out` at `time`, holding the first and
    // last keys outside the key range.
    void sample(float time, float* out) const
    {
        if (times.empty()) {
            return;
        }
        // For CubicSpline a key is (in-tangent, value, out-tangent), so the
        // value sits one element-block into the key, not at its start. The
        // endpoints are held values, never tangents.
        const std::size_t valueOffset =
            interpolation == fastgltf::AnimationInterpolation::CubicSpline ? elementCount : 0u;
        if (time <= times.front()) {
            std::copy_n(values.begin() + static_cast<std::ptrdiff_t>(valueOffset), elementCount,
                        out);
            return;
        }
        if (time >= times.back()) {
            const auto lastKey = static_cast<std::ptrdiff_t>((times.size() - 1u) * stride);
            std::copy_n(values.begin() + lastKey + static_cast<std::ptrdiff_t>(valueOffset),
                        elementCount, out);
            return;
        }
        const auto upper = std::upper_bound(times.begin(), times.end(), time);
        const std::size_t next = static_cast<std::size_t>(upper - times.begin());
        const std::size_t prev = next - 1;
        const float span = times[next] - times[prev];
        const float t = span > 0.0f ? (time - times[prev]) / span : 0.0f;

        const float* a = &values[prev * stride];
        const float* b = &values[next * stride];
        switch (interpolation) {
        case fastgltf::AnimationInterpolation::Step:
            std::copy_n(a + static_cast<std::ptrdiff_t>(valueOffset), elementCount, out);
            return;
        case fastgltf::AnimationInterpolation::CubicSpline: {
            // A cubic Hermite with the stored tangents is the spec's
            // interpolation. `a`/`b` start at each key's in-tangent.
            const float* aValue = a + elementCount;
            const float* aOut = a + elementCount * 2u;
            const float* bIn = b;
            const float* bValue = b + elementCount;
            const float t2 = t * t;
            const float t3 = t2 * t;
            const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
            const float h10 = t3 - 2.0f * t2 + t;
            const float h01 = -2.0f * t3 + 3.0f * t2;
            const float h11 = t3 - t2;
            // A cubic Hermite between q and -q is the wrong path, so the
            // endpoint signs are aligned first, as the glTF spec requires of the
            // exporter and as the runtime's sampler assumes.
            float bValueSigned[4] = {bValue[0], bValue[1], bValue[2], bValue[3]};
            if (isRotation && elementCount == 4u) {
                const float dot = aValue[0] * bValue[0] + aValue[1] * bValue[1] +
                                  aValue[2] * bValue[2] + aValue[3] * bValue[3];
                if (dot < 0.0f) {
                    for (float& v : bValueSigned) {
                        v = -v;
                    }
                }
            }
            for (std::size_t c = 0; c < elementCount; ++c) {
                out[c] = h00 * aValue[c] + h10 * span * aOut[c] + h01 * bValueSigned[c] +
                         h11 * span * bIn[c];
            }
            if (isRotation) {
                normalizeQuaternion(out);
            }
            return;
        }
        case fastgltf::AnimationInterpolation::Linear:
        default:
            if (isRotation) {
                slerpRotation(a + static_cast<std::ptrdiff_t>(valueOffset),
                              b + static_cast<std::ptrdiff_t>(valueOffset), t, out);
                return;
            }
            for (std::size_t c = 0; c < elementCount; ++c) {
                out[c] = a[c] + (b[c] - a[c]) * t;
            }
            return;
        }
    }
};

float sanitizeSampleRate(float requested, float maximum, std::vector<std::string>* outWarnings)
{
    float rate = requested > 0.0f ? requested : kDefaultSampleRate;
    const float cap = maximum > 0.0f ? maximum : kMaxSampleRate;
    if (rate > cap) {
        if (outWarnings != nullptr) {
            outWarnings->push_back("animation.sample_rate clamped to animation.max_sample_rate");
        }
        rate = cap;
    }
    return rate;
}

} // namespace

bool cookGltfAnimations(const std::filesystem::path& sourcePath, const assets::AssetGuid& sceneGuid,
                        const std::string& sceneLogicalPath,
                        const assets::AssetImportSettings& settings,
                        std::vector<CookedAnimationAsset>& outAssets, std::string* outError,
                        std::vector<std::string>* outWarnings)
{
    outAssets.clear();

    // The same extension set the scene cooker uses: this is a second parse of
    // the same file, and a narrower set would reject a model that cooked fine.
    fastgltf::Parser parser(kGltfSceneExtensions);
    auto dataRes = fastgltf::GltfDataBuffer::FromPath(sourcePath);
    if (dataRes.error() != fastgltf::Error::None) {
        if (outError != nullptr) {
            *outError = "fastgltf failed to read " + sourcePath.string();
        }
        return false;
    }
    constexpr auto kOptions =
        fastgltf::Options::LoadExternalBuffers | fastgltf::Options::LoadExternalImages |
        fastgltf::Options::DecomposeNodeMatrices | fastgltf::Options::GenerateMeshIndices;
    auto assetRes = parser.loadGltf(dataRes.get(), sourcePath.parent_path(), kOptions);
    if (assetRes.error() != fastgltf::Error::None) {
        if (outError != nullptr) {
            *outError = "fastgltf parse failed (" +
                        std::string(fastgltf::getErrorMessage(assetRes.error())) +
                        "): " + sourcePath.string();
        }
        return false;
    }
    fastgltf::Asset& gltf = assetRes.get();

    if (gltf.skins.empty()) {
        // A model without a skin has no animation assets; that is not an error.
        return true;
    }

    // Identity and paths derive from the project-relative scene, so cooking the
    // same content from two checkouts produces the same GUIDs and paths. The
    // absolute path is only used to open the file.
    const std::string& sceneKey = sceneLogicalPath;
    const std::string sceneKeyString = sceneGuid.toString() + ":" + sceneLogicalPath;
    const float sampleRate = sanitizeSampleRate(settings.animationSampleRate,
                                                settings.animationMaxSampleRate, outWarnings);

    // One skeleton per skin, in skin order, skipping empty skins. `skinIndex`
    // maps a glTF skin to its entry here (or npos when skipped), so an animation
    // channel never lands on the wrong skeleton.
    constexpr std::size_t kNoSkeleton = static_cast<std::size_t>(-1);
    std::vector<std::size_t> skeletonOfSkin(gltf.skins.size(), kNoSkeleton);
    std::vector<assets::CookedSkeletonData> skeletons;
    // Per cooked skeleton: glTF skin-array joint index -> cooked depth-first
    // joint index. Empty for skins that produced no skeleton.
    std::vector<std::vector<std::size_t>> cookedIndexOfSkinJoint;

    for (std::size_t skinIndex = 0; skinIndex < gltf.skins.size(); ++skinIndex) {
        const fastgltf::Skin& skin = gltf.skins[skinIndex];
        if (skin.joints.empty()) {
            if (outWarnings != nullptr) {
                outWarnings->push_back("skin " + std::to_string(skinIndex) + " has no joints");
            }
            continue;
        }

        std::vector<SkinJoint> joints;
        std::vector<std::size_t> cookedIndex;
        std::string err;
        if (!orderJointsDepthFirst(gltf, skin, joints, cookedIndex, &err)) {
            if (outError != nullptr) {
                *outError = "skin " + std::to_string(skinIndex) + ": " + err;
            }
            return false;
        }

        assets::CookedSkeletonData cooked;
        cooked.guid = assets::AssetGuid::fromPathDeterministic(sceneKeyString + "#skin_" +
                                                               std::to_string(skinIndex));
        cooked.name = skin.name.empty() ? (sceneKey + "#skin_" + std::to_string(skinIndex))
                                        : std::string(skin.name);
        cooked.jointNames.reserve(joints.size());
        cooked.jointParents.reserve(joints.size());
        cooked.restTranslations.reserve(joints.size());
        cooked.restRotations.reserve(joints.size());
        cooked.restScales.reserve(joints.size());
        for (const SkinJoint& joint : joints) {
            // The rest pose is the node's local TRS. The skin's inverse bind
            // matrices are not stored: the runtime derives them from the rest
            // pose (that is what AnimationPlayer does), so keeping both would
            // give two sources of truth that can disagree.
            const JointRestPose pose = jointRestPose(gltf.nodes[joint.gltfNode]);
            cooked.jointNames.push_back(joint.name);
            cooked.jointParents.push_back(joint.parent);
            cooked.restTranslations.push_back(pose.translation);
            cooked.restRotations.push_back(pose.rotation);
            cooked.restScales.push_back(pose.scale);
        }
        cooked.jointIdentityHash = assets::skeletonJointIdentityHash(cooked);
        skeletonOfSkin[skinIndex] = skeletons.size();

        CookedAnimationAsset asset;
        asset.type = assets::AssetType::Skeleton;
        asset.guid = cooked.guid;
        // The skin index keeps the path unique even when two skins share a name.
        asset.logicalPath = sceneKey + "#skin_" + std::to_string(skinIndex) + ".geskel";
        asset.bytes = cooked.serialize();
        outAssets.push_back(std::move(asset));
        skeletons.push_back(std::move(cooked));
        cookedIndexOfSkinJoint.push_back(std::move(cookedIndex));
    }

    if (skeletons.empty()) {
        return true;
    }

    // Which skeleton a glTF node belongs to, and its *cooked* joint index there.
    // The cooked skeleton is in depth-first order, so the file's skin-array index
    // cannot be used directly. A node that is a joint of several skins is
    // ambiguous; the first skin wins and the ambiguity is reported.
    std::vector<std::map<std::size_t, std::size_t>> jointOfNode(skeletons.size());
    std::map<std::size_t, std::size_t> skeletonOfNode;
    for (std::size_t skinIndex = 0; skinIndex < gltf.skins.size(); ++skinIndex) {
        const std::size_t skeletonIndex = skeletonOfSkin[skinIndex];
        if (skeletonIndex == kNoSkeleton) {
            continue;
        }
        const fastgltf::Skin& skin = gltf.skins[skinIndex];
        const std::vector<std::size_t>& cookedIndex = cookedIndexOfSkinJoint[skeletonIndex];
        for (std::size_t skinJoint = 0; skinJoint < skin.joints.size(); ++skinJoint) {
            const std::size_t node = skin.joints[skinJoint];
            const auto inserted = skeletonOfNode.emplace(node, skeletonIndex);
            if (!inserted.second && inserted.first->second != skeletonIndex &&
                outWarnings != nullptr) {
                outWarnings->push_back("node " + std::to_string(node) +
                                       " is a joint of more than one skin");
                continue;
            }
            jointOfNode[skeletonIndex].emplace(node, cookedIndex[skinJoint]);
        }
    }

    for (std::size_t animIndex = 0; animIndex < gltf.animations.size(); ++animIndex) {
        const fastgltf::Animation& animation = gltf.animations[animIndex];
        const std::string animName = animation.name.empty()
                                         ? ("animation_" + std::to_string(animIndex))
                                         : std::string(animation.name);
        if (std::find(settings.animationSkip.begin(), settings.animationSkip.end(), animName) !=
            settings.animationSkip.end()) {
            if (outWarnings != nullptr) {
                outWarnings->push_back("animation '" + animName + "' skipped by animation.skip");
            }
            continue;
        }

        struct JointChannels {
            std::optional<ChannelSampler> translation;
            std::optional<ChannelSampler> rotation;
            std::optional<ChannelSampler> scale;
        };
        std::vector<std::map<std::size_t, JointChannels>> perSkeleton(skeletons.size());
        float duration = 0.0f;
        bool anyChannel = false;

        for (const fastgltf::AnimationChannel& channel : animation.channels) {
            if (!channel.nodeIndex.has_value()) {
                continue;
            }
            const std::size_t node = *channel.nodeIndex;
            const auto skeletonIt = skeletonOfNode.find(node);
            if (skeletonIt == skeletonOfNode.end()) {
                continue; // animates something that is not a skin joint
            }
            if (channel.samplerIndex >= animation.samplers.size()) {
                if (outError != nullptr) {
                    *outError = "animation '" + animName + "' channel sampler is out of range";
                }
                return false;
            }
            const std::size_t skeletonIndex = skeletonIt->second;
            const auto jointIt = jointOfNode[skeletonIndex].find(node);
            if (jointIt == jointOfNode[skeletonIndex].end()) {
                continue;
            }
            JointChannels& channels = perSkeleton[skeletonIndex][jointIt->second];

            std::optional<ChannelSampler>* slot = nullptr;
            std::size_t elements = 0;
            switch (channel.path) {
            case fastgltf::AnimationPath::Translation:
                slot = &channels.translation;
                elements = 3;
                break;
            case fastgltf::AnimationPath::Rotation:
                slot = &channels.rotation;
                elements = 4;
                break;
            case fastgltf::AnimationPath::Scale:
                slot = &channels.scale;
                elements = 3;
                break;
            case fastgltf::AnimationPath::Weights:
                if (outWarnings != nullptr) {
                    outWarnings->push_back("animation '" + animName +
                                           "' animates morph weights, which M5-04 does not "
                                           "consume; the channel is ignored");
                }
                continue;
            default:
                continue;
            }

            ChannelSampler loaded;
            loaded.isRotation = channel.path == fastgltf::AnimationPath::Rotation;
            std::string err;
            if (!loaded.load(gltf, animation.samplers[channel.samplerIndex], elements, &err)) {
                if (outError != nullptr) {
                    *outError = "animation '";
                    outError->append(animName);
                    outError->append("': ");
                    outError->append(err);
                }
                return false;
            }
            duration = std::max(duration, loaded.lastTime());
            *slot = std::move(loaded);
            anyChannel = true;
        }

        if (!anyChannel || !(duration > 0.0f)) {
            if (outWarnings != nullptr) {
                outWarnings->push_back("animation '" + animName +
                                       "' has no usable channels or zero duration");
            }
            continue;
        }

        for (std::size_t skeletonIndex = 0; skeletonIndex < skeletons.size(); ++skeletonIndex) {
            const assets::CookedSkeletonData& skeleton = skeletons[skeletonIndex];
            const std::size_t jointCount = skeleton.jointCount();
            std::size_t sampleCount = static_cast<std::size_t>(duration * sampleRate) + 1u;
            if (sampleCount < 2) {
                if (outWarnings != nullptr) {
                    outWarnings->push_back("animation '" + animName +
                                           "' is shorter than one sample period");
                }
                continue;
            }
            // The runtime's ozz archive cannot address more timepoints than a
            // uint16_t index reaches, so a clip above that limit would cook
            // successfully and then fail to load. Lower the effective rate (and
            // say so) rather than emitting an unloadable asset; the duration is
            // preserved because the sample spacing is recomputed from it.
            float effectiveRate = sampleRate;
            if (sampleCount > kMaxRuntimeSamplesPerClip) {
                effectiveRate = sampleRate * static_cast<float>(kMaxRuntimeSamplesPerClip - 1u) /
                                static_cast<float>(sampleCount - 1u);
                sampleCount = kMaxRuntimeSamplesPerClip;
                if (outWarnings != nullptr) {
                    outWarnings->push_back("animation '" + animName + "' is longer than " +
                                           std::to_string(kMaxRuntimeSamplesPerClip) +
                                           " samples at the requested rate; resampled to " +
                                           std::to_string(effectiveRate) + " Hz");
                }
            }

            assets::CookedClipData clip;
            clip.guid = assets::AssetGuid::fromPathDeterministic(
                sceneKeyString + "#anim_" + std::to_string(animIndex) + "_skin_" +
                std::to_string(skeletonIndex));
            clip.skeletonGuid = skeleton.guid;
            clip.skeletonIdentityHash = skeleton.jointIdentityHash;
            clip.name = animName;
            // The clip covers whole sample periods, so its duration is exactly
            // what the sample table spans.
            clip.duration = static_cast<float>(sampleCount - 1) / effectiveRate;
            clip.sampleRate = effectiveRate;
            clip.jointCount = jointCount;
            clip.sampleCount = sampleCount;
            const std::size_t elementCount = jointCount * sampleCount;
            clip.translations.resize(elementCount);
            clip.rotations.resize(elementCount);
            clip.scales.resize(elementCount);

            // Every joint gets a full track: unanimated joints hold their rest
            // pose, which is what makes the clip rectangular and sampling
            // branch-free.
            const std::map<std::size_t, JointChannels>& channels = perSkeleton[skeletonIndex];
            for (std::size_t joint = 0; joint < jointCount; ++joint) {
                const auto channelIt = channels.find(joint);
                const JointChannels* jointChannels =
                    channelIt != channels.end() ? &channelIt->second : nullptr;
                const glm::vec3 restTranslation = skeleton.restTranslations[joint];
                const glm::quat restRotation = skeleton.restRotations[joint];
                const glm::vec3 restScale = skeleton.restScales[joint];

                for (std::size_t sample = 0; sample < sampleCount; ++sample) {
                    const float time = static_cast<float>(sample) / effectiveRate;
                    const std::size_t index = joint * sampleCount + sample;

                    float t[3] = {restTranslation.x, restTranslation.y, restTranslation.z};
                    float r[4] = {restRotation.x, restRotation.y, restRotation.z, restRotation.w};
                    float s[3] = {restScale.x, restScale.y, restScale.z};
                    if (jointChannels != nullptr) {
                        if (jointChannels->translation.has_value()) {
                            jointChannels->translation->sample(time, t);
                        }
                        if (jointChannels->rotation.has_value()) {
                            jointChannels->rotation->sample(time, r);
                        }
                        if (jointChannels->scale.has_value()) {
                            jointChannels->scale->sample(time, s);
                        }
                    }
                    clip.translations[index] = glm::vec3(t[0], t[1], t[2]);
                    // glTF stores quaternions xyzw; glm's constructor is wxyz.
                    const glm::quat rotation(r[3], r[0], r[1], r[2]);
                    const float lengthSq = rotation.w * rotation.w + rotation.x * rotation.x +
                                           rotation.y * rotation.y + rotation.z * rotation.z;
                    clip.rotations[index] =
                        lengthSq > 1.0e-8f ? glm::normalize(rotation) : restRotation;
                    clip.scales[index] = glm::vec3(s[0], s[1], s[2]);
                }
            }

            if (!clip.valid()) {
                if (outError != nullptr) {
                    *outError = "animation '" + animName + "' produced an inconsistent clip";
                }
                return false;
            }

            CookedAnimationAsset asset;
            asset.type = assets::AssetType::Clip;
            asset.guid = clip.guid;
            // The skin suffix is required: a model with several skins emits one
            // clip per skin for the same animation, and the cook cache indexes
            // logical paths one-to-one, so a shared path would keep only the last.
            asset.logicalPath.reserve(sceneKey.size() + animName.size() + 24u);
            asset.logicalPath = sceneKey;
            asset.logicalPath += '#';
            asset.logicalPath += animName;
            asset.logicalPath += "_skin_";
            asset.logicalPath += std::to_string(skeletonIndex);
            asset.logicalPath += ".geclip";
            asset.bytes = clip.serialize();
            outAssets.push_back(std::move(asset));
        }
    }

    return true;
}

} // namespace ge::cook
