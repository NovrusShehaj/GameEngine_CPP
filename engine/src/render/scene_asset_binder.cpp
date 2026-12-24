// engine/src/render/scene_asset_binder.cpp (M4-04, M4-06)
#include "render/scene_asset_binder.h"

#include "core/log.h"
#include "scene/components.h"
#include "scene/cooked_scene.h"
#include "scene/model_instantiation.h"
#include "scene/scene_serializer.h"

namespace ge::render
{

SceneAssetBinder::SceneAssetBinder(assets::AssetSystem& assets,
                                   const scene::ComponentRegistry& registry)
    : m_assets(assets), m_registry(registry)
{
}

bool SceneAssetBinder::bindMesh(Scene& scene, Entity e, MeshBinding& b)
{
    ECSManager& ecs = scene.ecs();
    if (!b.meshHandle.valid()) {
        // No mesh referenced, for example after the reference was cleared in
        // the inspector. That is not a pending load: drop the renderable an
        // earlier binding added, or the old mesh stays on screen.
        b.applied = true; // nothing to load or draw
        b.meshRevision = 0;
        b.materialRevisions.clear();
        if (b.addedRenderable) {
            ecs.removeComponent<RenderableComponent>(e);
            b.addedRenderable = false;
            return true;
        }
        return false;
    }
    if (b.meshHandle.isPending()) {
        ++m_pending;
        return false;
    }
    bool materialsPending = false;
    for (const auto& h : b.materialHandles) {
        materialsPending = materialsPending || h.isPending();
    }
    if (materialsPending) {
        ++m_pending;
        return false;
    }
    std::vector<std::uint64_t> matRevs;
    matRevs.reserve(b.materialHandles.size());
    for (const auto& h : b.materialHandles) {
        matRevs.push_back(h.revision());
    }
    if (b.applied && b.meshRevision == b.meshHandle.revision() && matRevs == b.materialRevisions) {
        return false;
    }
    RenderableComponent rc;
    rc.mesh = b.meshHandle.isReady() ? b.meshHandle.get() : nullptr;
    for (const auto& h : b.materialHandles) {
        rc.materials.push_back(h.isReady() ? h.get() : nullptr); // null -> renderer fallback
    }
    rc.castsShadows = b.castsShadows;
    rc.visible = b.visible && rc.mesh != nullptr;
    if (b.meshHandle.isFailed()) {
        GE_LOG_WARN("SceneAssetBinder: mesh " << b.mesh.toString()
                                              << " failed: " << b.meshHandle.error());
    }
    ecs.addComponent<RenderableComponent>(e, std::move(rc));
    b.addedRenderable = true;
    b.meshRevision = b.meshHandle.revision();
    b.materialRevisions = std::move(matRevs);
    b.applied = true;
    return true;
}

void SceneAssetBinder::despawn(Scene& scene, ModelBinding& b)
{
    for (const Entity child : b.spawned) {
        scene::destroyEntityTree(scene, child);
    }
    b.spawned.clear();
}

bool SceneAssetBinder::bindModel(Scene& scene, Entity e, ModelBinding& b)
{
    if (!b.handle.valid()) {
        // No model referenced: despawn what an earlier binding spawned.
        b.applied = true; // nothing to load or draw
        b.revision = 0;
        if (!b.spawned.empty()) {
            despawn(scene, b);
            return true;
        }
        return false;
    }
    if (b.handle.isPending()) {
        ++m_pending;
        return false;
    }
    if (b.applied && b.revision == b.handle.revision()) {
        return false;
    }
    despawn(scene, b);
    b.applied = true;
    b.revision = b.handle.revision();
    const std::shared_ptr<GltfSceneAsset> asset = b.handle.get();
    if (!b.handle.isReady() || !asset || !asset->authoring) {
        GE_LOG_WARN("SceneAssetBinder: model " << b.model.toString()
                                               << " unavailable: " << b.handle.error());
        return false;
    }

    ECSManager& ecs = scene.ecs();
    scene::ModelInstantiateOptions opts;
    opts.parent = e;
    opts.transient = true;
    opts.spawnPrefab = [this, &scene](const assets::AssetGuid& prefab, Entity node) {
        assets::PrefabHandle ph = m_assets.loadPrefab(prefab);
        if (!ph.isReady()) {
            GE_LOG_WARN("SceneAssetBinder: ge_prefab " << prefab.toString()
                                                       << " failed: " << ph.error());
            return;
        }
        const scene::CookedInstantiateResult r =
            scene::instantiateCookedPrefab(*ph.get(), scene, m_registry, 1u, node);
        for (const Entity spawned : r.entities) {
            scene.ecs().addComponent<TransientComponent>(spawned);
        }
    };
    const scene::ModelInstantiateResult r =
        scene::instantiateModelNodes(*asset->authoring, b.model, scene, m_registry, opts);
    if (!r.ok) {
        GE_LOG_ERROR("SceneAssetBinder: model " << b.model.toString() << ": " << r.error);
        return false;
    }
    for (std::size_t i = 0; i < r.nodes.size(); ++i) {
        const Entity n = r.nodes[i];
        if (!n.isValid()) {
            continue;
        }
        const assets::CookedSceneNode& cn = asset->authoring->nodes[i];
        if (cn.parentIndex < 0) {
            b.spawned.push_back(n);
        }
        const int meshIndex = i < asset->nodes.size() ? asset->nodes[i].meshIndex : -1;
        if (meshIndex >= 0 && static_cast<std::size_t>(meshIndex) < asset->meshes.size()) {
            RenderableComponent rc;
            rc.mesh = asset->meshes[static_cast<std::size_t>(meshIndex)];
            if (static_cast<std::size_t>(meshIndex) < asset->meshMaterialBindings.size()) {
                rc.materials = asset->meshMaterialBindings[static_cast<std::size_t>(meshIndex)];
            }
            rc.castsShadows = b.castsShadows && cn.castsShadows;
            rc.visible = b.visible && cn.visible;
            ecs.addComponent<RenderableComponent>(n, std::move(rc));
        }
    }
    return true;
}

std::size_t SceneAssetBinder::update(Scene& scene)
{
    ECSManager& ecs = scene.ecs();
    m_pending = 0;
    std::size_t rebound = 0;
    for (auto& [k, b] : m_meshes) {
        b.seen = false;
    }
    for (auto& [k, b] : m_models) {
        b.seen = false;
    }

    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        if (!e.isValid()) {
            continue;
        }
        if (const auto* mr = ecs.tryGetComponent<MeshRendererComponent>(e)) {
            MeshBinding& b = m_meshes[key(e)];
            b.seen = true;
            if (!b.meshHandle.valid() || b.mesh != mr->mesh || b.materials != mr->materials) {
                b.mesh = mr->mesh;
                b.materials = mr->materials;
                b.meshHandle =
                    mr->mesh.valid() ? m_assets.requestMeshAsync(mr->mesh) : assets::MeshHandle{};
                b.materialHandles.clear();
                for (const auto& g : mr->materials) {
                    b.materialHandles.push_back(g.valid() ? m_assets.requestMaterialAsync(g)
                                                          : assets::MaterialHandle{});
                }
                b.applied = false;
            }
            if (b.castsShadows != mr->castsShadows || b.visible != mr->visible) {
                b.castsShadows = mr->castsShadows;
                b.visible = mr->visible;
                b.applied = false;
            }
            if (bindMesh(scene, e, b)) {
                ++rebound;
            }
        }
        if (const auto* mc = ecs.tryGetComponent<ModelComponent>(e)) {
            ModelBinding& b = m_models[key(e)];
            b.seen = true;
            if (!b.handle.valid() || b.model != mc->model) {
                b.model = mc->model;
                b.handle = mc->model.valid() ? m_assets.requestSceneAsync(mc->model)
                                             : assets::SceneAssetHandle{};
                b.applied = false;
            }
            if (b.castsShadows != mc->castsShadows || b.visible != mc->visible) {
                b.castsShadows = mc->castsShadows;
                b.visible = mc->visible;
                b.applied = false;
            }
            if (bindModel(scene, e, b)) {
                ++rebound;
            }
        }
    }

    // Components removed (or entities destroyed): undo what the binder added.
    for (auto it = m_meshes.begin(); it != m_meshes.end();) {
        if (it->second.seen) {
            ++it;
            continue;
        }
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(it->first & 0xFFFFFFFFu));
        if (e.isValid() && key(e) == it->first && it->second.addedRenderable) {
            ecs.removeComponent<RenderableComponent>(e);
        }
        it = m_meshes.erase(it);
    }
    for (auto it = m_models.begin(); it != m_models.end();) {
        if (it->second.seen) {
            ++it;
            continue;
        }
        despawn(scene, it->second);
        it = m_models.erase(it);
    }
    return rebound;
}

void SceneAssetBinder::clear(Scene& scene)
{
    for (auto& [k, b] : m_models) {
        despawn(scene, b);
    }
    m_models.clear();
    m_meshes.clear();
    m_pending = 0;
}

} // namespace ge::render
