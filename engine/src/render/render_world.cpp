// engine/src/render/render_world.cpp
// M3-08 RenderWorld snapshot extraction (camera-relative D-13).
#include "render/render_world.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ge::render
{

namespace
{

float maxAxisScale(const glm::mat4& m) noexcept
{
    const float sx = glm::length(glm::vec3(m[0]));
    const float sy = glm::length(glm::vec3(m[1]));
    const float sz = glm::length(glm::vec3(m[2]));
    return std::max({sx, sy, sz, 1e-4f});
}

} // namespace

void RenderWorld::clear()
{
    camera = {};
    sunLight = {};
    localLights.clear();
    objects.clear();
}

void RenderWorld::addObject(std::shared_ptr<Mesh> mesh,
                            std::vector<std::shared_ptr<Material>> materials,
                            const glm::mat4& worldRotScaleMatrix, const WorldPosition& worldPos,
                            bool castsShadows)
{
    if (!mesh) {
        return;
    }
    glm::mat4 relModel = worldRotScaleMatrix;
    const glm::dvec3 relOffset = worldPos - camera.worldPosition;
    relModel[3][0] = static_cast<float>(relOffset.x);
    relModel[3][1] = static_cast<float>(relOffset.y);
    relModel[3][2] = static_cast<float>(relOffset.z);
    relModel[3][3] = 1.0f;

    const glm::vec3 localCenter = mesh->localBounds().center();
    const glm::vec3 worldCenter = glm::vec3(relModel * glm::vec4(localCenter, 1.0f));
    const float worldRadius = mesh->boundingRadius() * maxAxisScale(relModel);

    ExtractedRenderObject obj;
    obj.mesh = std::move(mesh);
    obj.materials = std::move(materials);
    obj.cameraRelativeModel = relModel;
    obj.prevCameraRelativeModel = relModel;
    obj.cameraRelativeCenter = worldCenter;
    obj.worldBoundingRadius = worldRadius;
    obj.castsShadows = castsShadows;
    objects.push_back(std::move(obj));
}

void RenderWorldExtractor::extract(Scene& scene, RenderWorld& outWorld)
{
    outWorld.clear();
    scene.updateTransforms();

    const Camera& cam = scene.camera();
    outWorld.camera.worldPosition = cam.position();
    outWorld.camera.view = cam.viewMatrix();
    outWorld.camera.unjitteredProj = cam.projectionMatrix();
    outWorld.camera.fovRadians = cam.fovRadians;
    outWorld.camera.aspectRatio = cam.aspectRatio;
    outWorld.camera.nearZ = cam.nearPlane;
    outWorld.camera.farZ = cam.farPlane;

    ECSManager& ecs = scene.ecs();
    const std::size_t slotBound = ecs.capacity();
    std::unordered_map<std::uint64_t, PrevEntityTransform> nextPrev;

    for (EntityIndex idx = 0; idx < static_cast<EntityIndex>(slotBound); ++idx) {
        const Entity ent = ecs.findEntity(idx);
        if (!ecs.isAlive(ent)) {
            continue;
        }

        const Transform* tr = scene.transform(ent);
        const glm::mat4 worldMat = (tr != nullptr) ? scene.worldMatrix(ent) : glm::mat4(1.0f);
        const WorldPosition worldPos =
            (tr != nullptr) ? scene.worldPosition(ent) : WorldPosition(0.0);

        if (const auto* light = ecs.tryGetComponent<LightComponent>(ent); light != nullptr) {
            glm::vec3 dir = light->direction;
            if (tr != nullptr) {
                // The world rotation, so a light parented under a rotated entity
                // turns with it. The local rotation alone moved the light with
                // its parent but left the beam pointing the same way.
                glm::quat q = tr->rotation();
                for (const EntityIndex ancestor : scene.ancestors(ent)) {
                    if (const Transform* at = scene.transform(ecs.findEntity(ancestor))) {
                        q = at->rotation() * q;
                    }
                }
                const glm::vec3 rotated = q * glm::vec3(0.0f, 0.0f, -1.0f);
                // Preserve explicit `light->direction` when the world rotation is identity
                const bool nonIdentityRot = (std::abs(q.w) < 0.9999f);
                if (nonIdentityRot) {
                    dir = rotated;
                }
            }
            dir = glm::length(dir) > 1e-5f ? glm::normalize(dir) : glm::vec3(0.0f, -1.0f, 0.0f);

            if (light->type == LightType::Directional) {
                if (!outWorld.sunLight.active || light->intensity > outWorld.sunLight.intensity) {
                    outWorld.sunLight.active = true;
                    outWorld.sunLight.direction = dir;
                    outWorld.sunLight.color = light->color;
                    outWorld.sunLight.intensity = light->intensity;
                    outWorld.sunLight.castsShadows = light->castsShadows;
                }
            } else {
                ExtractedLocalLight ll;
                ll.type = light->type;
                ll.cameraRelativePos = cam.relativeToCamera(worldPos);
                ll.direction = dir;
                ll.color = light->color;
                ll.intensity = light->intensity;
                ll.range = light->range;
                ll.innerConeRadians = light->innerConeRadians;
                ll.outerConeRadians = light->outerConeRadians;
                ll.castsShadows = light->castsShadows;
                outWorld.localLights.push_back(ll);
            }
        }

        const auto* rend = ecs.tryGetComponent<RenderableComponent>(ent);
        if (rend == nullptr || !rend->visible || !rend->mesh) {
            continue;
        }

        const std::uint64_t entKey =
            (static_cast<std::uint64_t>(ent.generation()) << 32u) | ent.index();
        const glm::mat4 relModel = cam.relativeModelMatrix(worldMat, worldPos);
        glm::mat4 prevRelModel = relModel;
        if (const auto prevIt = m_prevTransforms.find(entKey); prevIt != m_prevTransforms.end()) {
            prevRelModel =
                cam.relativeModelMatrix(prevIt->second.worldMatrix, prevIt->second.worldPos);
        }
        nextPrev[entKey] = PrevEntityTransform{worldMat, worldPos};

        const glm::vec3 localCenter = rend->mesh->localBounds().center();
        const glm::vec3 relCenter = glm::vec3(relModel * glm::vec4(localCenter, 1.0f));
        const float radius = rend->mesh->boundingRadius() * maxAxisScale(relModel);

        ExtractedRenderObject obj;
        obj.mesh = rend->mesh;
        obj.materials = rend->materials;
        obj.cameraRelativeModel = relModel;
        obj.prevCameraRelativeModel = prevRelModel;
        obj.cameraRelativeCenter = relCenter;
        obj.worldBoundingRadius = radius;
        obj.castsShadows = rend->castsShadows;
        outWorld.objects.push_back(std::move(obj));
    }

    m_prevTransforms = std::move(nextPrev);
}

} // namespace ge::render
