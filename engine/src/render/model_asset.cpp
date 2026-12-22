// engine/src/render/model_asset.cpp (M3-03; split from gltf_importer.cpp in M4-07)
#include "render/model_asset.h"

#include "assets/cooked_formats.h"
#include "scene/model_instantiation.h"
#include "scene/reflection.h"

#include <cmath>
#include <utility>

namespace ge::render
{

std::vector<Entity> GltfSceneAsset::instantiateInto(Scene& scene, const WorldPosition& rootOffset,
                                                    float uniformScale,
                                                    const scene::ComponentRegistry* registry) const
{
    // Cooked models carry authoring data: spawn through the shared, headless
    // node instantiation (components, colliders, nav areas) and add the GPU
    // renderables on top.
    if (authoring && registry != nullptr && authoring->nodes.size() == nodes.size()) {
        scene::ModelInstantiateOptions opts;
        opts.rootOffset = rootOffset;
        opts.uniformScale = uniformScale;
        opts.transient = false;
        const scene::ModelInstantiateResult r =
            scene::instantiateModelNodes(*authoring, sourceGuid, scene, *registry, opts);
        std::vector<Entity> created;
        if (!r.ok) {
            return created;
        }
        if (r.groupRoot.isValid()) {
            created.push_back(r.groupRoot);
        }
        for (std::size_t i = 0; i < r.nodes.size(); ++i) {
            const Entity e = r.nodes[i];
            if (!e.isValid()) {
                continue;
            }
            const int meshIndex = nodes[i].meshIndex;
            if (meshIndex >= 0 && static_cast<std::size_t>(meshIndex) < meshes.size()) {
                RenderableComponent rc;
                rc.mesh = meshes[static_cast<std::size_t>(meshIndex)];
                if (static_cast<std::size_t>(meshIndex) < meshMaterialBindings.size()) {
                    rc.materials = meshMaterialBindings[static_cast<std::size_t>(meshIndex)];
                }
                scene.ecs().addComponent<RenderableComponent>(e, std::move(rc));
            }
            created.push_back(e);
        }
        return created;
    }

    const bool useGroupRoot =
        (glm::length(rootOffset) > 0.0 || std::abs(uniformScale - 1.0f) > 1e-5f);
    std::vector<Entity> created;
    created.reserve(nodes.size() + (useGroupRoot ? 1u : 0u));

    // The group root comes first in the result. Pushing it here, instead of
    // inserting it at the front afterwards, also avoids a GCC Release
    // -Wnull-dereference false positive in vector::insert.
    Entity groupRoot{};
    if (useGroupRoot) {
        groupRoot = scene.createEntity("GltfRoot");
        if (Transform* rt = scene.transform(groupRoot)) {
            rt->setPosition(rootOffset);
            rt->setScale(glm::vec3(uniformScale));
        }
        created.push_back(groupRoot);
    }
    const std::size_t firstNode = created.size();

    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const GltfNodeTemplate& n = nodes[i];
        const Entity ent = scene.createEntity(n.name.empty() ? "GltfNode" : n.name);
        if (Transform* tr = scene.transform(ent)) {
            tr->setPosition(n.translation);
            tr->setRotation(n.rotation);
            tr->setScale(n.scale);
        }

        if (n.meshIndex >= 0 && static_cast<std::size_t>(n.meshIndex) < meshes.size()) {
            RenderableComponent rc;
            rc.mesh = meshes[static_cast<std::size_t>(n.meshIndex)];
            if (static_cast<std::size_t>(n.meshIndex) < meshMaterialBindings.size()) {
                rc.materials = meshMaterialBindings[static_cast<std::size_t>(n.meshIndex)];
            }
            scene.ecs().addComponent<RenderableComponent>(ent, std::move(rc));
        }

        if (n.lightIndex >= 0 && static_cast<std::size_t>(n.lightIndex) < lights.size()) {
            scene.ecs().addComponent<LightComponent>(
                ent, lights[static_cast<std::size_t>(n.lightIndex)]);
        }

        created.push_back(ent);
    }

    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const int parentIdx = nodes[i].parentIndex;
        const Entity node = created[firstNode + i];
        if (parentIdx >= 0 && static_cast<std::size_t>(parentIdx) < nodes.size()) {
            scene.setParent(node, created[firstNode + static_cast<std::size_t>(parentIdx)]);
        } else if (useGroupRoot) {
            scene.setParent(node, groupRoot);
        }
    }

    scene.updateTransforms();
    return created;
}

} // namespace ge::render
