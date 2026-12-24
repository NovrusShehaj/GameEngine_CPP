// engine/include/render/scene_asset_binder.h
// Resolves serialized asset references into GPU renderables (M4-04, M4-06).
//
// Levels and prefabs store MeshRenderer and Model components that name assets by
// GUID. The binder requests those assets asynchronously from the AssetSystem and,
// once they are ready, attaches render::RenderableComponent (MeshRenderer) or
// spawns the model's node hierarchy as transient children (Model), including the
// prefabs a model's `ge_prefab` nodes ask for. It re-binds when a component's
// references change or an asset hot-reloads, which is how a texture edit reaches
// the running editor and game.
#pragma once

#include "assets/asset_system.h"
#include "core/Scene.h"
#include "render/model_asset.h"
#include "scene/reflection.h"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ge::render
{

class SceneAssetBinder
{
public:
    SceneAssetBinder(assets::AssetSystem& assets, const scene::ComponentRegistry& registry);

    // Call once per frame after AssetSystem::processMainThreadQueue(). Returns
    // the number of entities whose renderables were (re)bound this call.
    std::size_t update(Scene& scene);

    // Forgets every binding and destroys spawned model nodes (scene teardown).
    void clear(Scene& scene);

    // Requests not yet Ready or Failed.
    std::size_t pendingCount() const noexcept
    {
        return m_pending;
    }
    std::size_t boundMeshRenderers() const noexcept
    {
        return m_meshes.size();
    }
    std::size_t boundModels() const noexcept
    {
        return m_models.size();
    }

private:
    struct MeshBinding {
        assets::AssetGuid mesh{};
        std::vector<assets::AssetGuid> materials;
        assets::MeshHandle meshHandle;
        std::vector<assets::MaterialHandle> materialHandles;
        std::uint64_t meshRevision = 0;
        std::vector<std::uint64_t> materialRevisions;
        bool castsShadows = true;
        bool visible = true;
        bool applied = false;
        bool seen = false;
        // The binder added a RenderableComponent for this binding. Separate
        // from `applied`, which is reset whenever the reference changes.
        bool addedRenderable = false;
    };
    struct ModelBinding {
        assets::AssetGuid model{};
        assets::SceneAssetHandle handle;
        std::uint64_t revision = 0;
        std::vector<Entity> spawned; // top-level transient children
        bool castsShadows = true;
        bool visible = true;
        bool applied = false;
        bool seen = false;
    };

    static std::uint64_t key(Entity e) noexcept
    {
        return (static_cast<std::uint64_t>(e.generation()) << 32u) | e.index();
    }
    bool bindMesh(Scene& scene, Entity e, MeshBinding& b);
    bool bindModel(Scene& scene, Entity e, ModelBinding& b);
    void despawn(Scene& scene, ModelBinding& b);

    assets::AssetSystem& m_assets;
    const scene::ComponentRegistry& m_registry;
    std::unordered_map<std::uint64_t, MeshBinding> m_meshes;
    std::unordered_map<std::uint64_t, ModelBinding> m_models;
    std::size_t m_pending = 0;
};

} // namespace ge::render
