// engine/src/scene/model_instantiation.cpp (M4-06)
#include "scene/model_instantiation.h"

#include "core/Transform.h"
#include "scene/cooked_scene.h"

#include <cmath>

namespace ge::scene
{

LightComponent lightFromCooked(const assets::CookedSceneLight& light)
{
    LightComponent l;
    l.type = light.type == 0u   ? LightType::Directional
             : light.type == 2u ? LightType::Spot
                                : LightType::Point;
    l.color = light.color;
    l.intensity = light.intensity;
    l.range = light.range;
    l.innerConeRadians = light.innerConeRadians;
    l.outerConeRadians = light.outerConeRadians;
    l.direction = light.direction;
    l.castsShadows = light.castsShadows;
    return l;
}

ColliderComponent colliderFromCooked(const assets::CookedCollisionShape& shape,
                                     const assets::AssetGuid& source, std::int32_t shapeIndex)
{
    ColliderComponent c;
    c.shape = shape.kind <= 4u ? static_cast<ColliderShape>(shape.kind) : ColliderShape::Box;
    c.center = shape.center;
    c.halfExtents = shape.halfExtents;
    c.radius = shape.radius;
    c.halfHeight = shape.halfHeight;
    c.layer = shape.layer;
    c.isStatic = shape.isStatic;
    c.isTrigger = shape.isTrigger;
    c.bakedSource = source;
    c.bakedShapeIndex = shapeIndex;
    return c;
}

ModelInstantiateResult instantiateModelNodes(const assets::CookedSceneData& model,
                                             const assets::AssetGuid& modelGuid, Scene& scene,
                                             const ComponentRegistry& registry,
                                             const ModelInstantiateOptions& options)
{
    ModelInstantiateResult result;
    ECSManager& ecs = scene.ecs();
    std::vector<Entity> created;
    const auto rollback = [&]() {
        for (auto it = created.rbegin(); it != created.rend(); ++it) {
            scene.destroyEntity(*it);
        }
    };

    Entity attachTo = options.parent;
    const bool needGroup =
        glm::length(options.rootOffset) > 0.0 || std::abs(options.uniformScale - 1.0f) > 1e-6f;
    if (needGroup) {
        result.groupRoot = scene.createEntity("ModelRoot");
        created.push_back(result.groupRoot);
        scene.transform(result.groupRoot)->setPosition(options.rootOffset);
        scene.transform(result.groupRoot)->setScale(glm::vec3(options.uniformScale));
        if (options.transient) {
            ecs.addComponent<TransientComponent>(result.groupRoot);
        }
        if (options.parent.isValid() && scene.isAlive(options.parent)) {
            scene.setParent(result.groupRoot, options.parent);
        }
        attachTo = result.groupRoot;
    }

    result.nodes.assign(model.nodes.size(), Entity{});
    for (std::size_t i = 0; i < model.nodes.size(); ++i) {
        const assets::CookedSceneNode& n = model.nodes[i];
        const bool parentSkipped =
            n.parentIndex >= 0 && !result.nodes[static_cast<std::size_t>(n.parentIndex)].isValid();
        if ((n.editorOnly && !options.includeEditorOnly) || parentSkipped) {
            continue;
        }
        const Entity e = scene.createEntity(n.name.empty() ? "ModelNode" : n.name);
        created.push_back(e);
        result.nodes[i] = e;
        Transform* t = scene.transform(e);
        t->setPosition(n.translation);
        t->setRotation(n.rotation);
        t->setScale(n.scale);
        ecs.addComponent<ModelNodeComponent>(
            e, ModelNodeComponent{modelGuid, static_cast<std::uint32_t>(i), n.embeddedMeshIndex});
        if (options.transient) {
            ecs.addComponent<TransientComponent>(e);
        }
        if (n.lightIndex >= 0 && static_cast<std::size_t>(n.lightIndex) < model.lights.size()) {
            ecs.addComponent<LightComponent>(
                e, lightFromCooked(model.lights[static_cast<std::size_t>(n.lightIndex)]));
        }
        for (const assets::CookedComponentRecord& c : n.components) {
            bool unknown = false;
            std::string err;
            if (!applyCookedComponent(registry, scene, e, c, &err, &unknown)) {
                result.error = "model node '" + n.name + "': " + err;
                rollback();
                result.nodes.clear();
                return result;
            }
            if (unknown) {
                result.warnings.push_back("model node '" + n.name + "': unknown component '" +
                                          c.type + "' skipped");
            }
        }
        if (n.collisionShapeIndex >= 0 &&
            static_cast<std::size_t>(n.collisionShapeIndex) < model.collisionShapes.size()) {
            ecs.addComponent<ColliderComponent>(
                e, colliderFromCooked(
                       model.collisionShapes[static_cast<std::size_t>(n.collisionShapeIndex)],
                       modelGuid, n.collisionShapeIndex));
        }
        if (n.navArea != 0u) {
            NavAreaComponent nav;
            nav.kind = n.navArea == 1u ? NavAreaKind::Walkable : NavAreaKind::Obstacle;
            nav.areaId = n.navAreaId;
            ecs.addComponent<NavAreaComponent>(e, nav);
        }
        if (n.parentIndex >= 0) {
            scene.setParent(e, result.nodes[static_cast<std::size_t>(n.parentIndex)]);
        } else if (attachTo.isValid() && scene.isAlive(attachTo)) {
            scene.setParent(e, attachTo);
        }
    }

    if (options.spawnPrefab) {
        for (std::size_t i = 0; i < model.nodes.size(); ++i) {
            if (model.nodes[i].prefabGuid.valid() && result.nodes[i].isValid()) {
                options.spawnPrefab(model.nodes[i].prefabGuid, result.nodes[i]);
            }
        }
    }
    scene.updateTransforms();
    result.ok = true;
    return result;
}

} // namespace ge::scene
