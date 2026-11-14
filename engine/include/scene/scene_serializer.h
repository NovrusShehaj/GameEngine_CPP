// engine/include/scene/scene_serializer.h
// Instantiates scene/prefab documents into a live ge::Scene and captures a live
// scene back into a canonical document (M4-04).
//
// Instantiation
//   Plain entity records become entities with their components. A prefab
//   instance record instantiates the referenced prefab document (recursively, so
//   prefabs may contain prefab instances), then applies that record's removed
//   entities, removed components, added components and property overrides, in
//   that order. Because outer documents apply their overrides after inner ones
//   finished, the outermost override always wins. Every created entity gets a
//   SceneEntityId path (see scene/components.h).
//
// Capture
//   Saving does not replay stored overrides. Each prefab instance in the scene is
//   compared against a pristine instantiation of its prefab, and the differences
//   become the instance's overrides. Overrides therefore never go stale, and a
//   value equal to the prefab's is never written. The result is canonical, which
//   gives the M4 exit gate its property: load -> capture -> write reproduces the
//   saved bytes exactly.
#pragma once

#include "assets/asset_guid.h"
#include "core/Scene.h"
#include "scene/components.h"
#include "scene/reflection.h"
#include "scene/scene_document.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace ge::assets
{
class AssetDatabase;
}

namespace ge::scene
{

// Supplies prefab documents by GUID.
class IPrefabSource
{
public:
    virtual ~IPrefabSource() = default;
    virtual std::shared_ptr<const SceneDocument> loadPrefab(const assets::AssetGuid& guid,
                                                            std::string* outError) = 0;
    // Bumped whenever a previously returned document may have changed, so
    // caches of pristine prefab state can be dropped.
    virtual std::uint64_t revision() const noexcept = 0;
};

class InMemoryPrefabSource final : public IPrefabSource
{
public:
    void add(const assets::AssetGuid& guid, SceneDocument document);
    void remove(const assets::AssetGuid& guid);
    std::shared_ptr<const SceneDocument> loadPrefab(const assets::AssetGuid& guid,
                                                    std::string* outError) override;
    std::uint64_t revision() const noexcept override
    {
        return m_revision;
    }

private:
    std::map<assets::AssetGuid, std::shared_ptr<const SceneDocument>> m_docs;
    std::uint64_t m_revision = 1;
};

// Reads `.prefab` source documents through an AssetDatabase (editor, cooker).
// Parsed documents are cached and re-read when the source file's hash changes.
class DatabasePrefabSource final : public IPrefabSource
{
public:
    DatabasePrefabSource(const assets::AssetDatabase& database, const ComponentRegistry& registry);
    std::shared_ptr<const SceneDocument> loadPrefab(const assets::AssetGuid& guid,
                                                    std::string* outError) override;
    std::uint64_t revision() const noexcept override;
    // Drops all cached documents (call after rescanning the database).
    void invalidate();

private:
    const assets::AssetDatabase& m_db;
    const ComponentRegistry& m_registry;
    mutable std::mutex m_mutex;
    struct Entry {
        std::string sourceHash;
        std::shared_ptr<const SceneDocument> doc;
    };
    std::map<assets::AssetGuid, Entry> m_cache;
    std::uint64_t m_revision = 1;
};

struct InstantiateOptions {
    Entity parent{};   // document roots are attached under this entity
    IdPath pathPrefix; // prepended to every SceneEntityId path
    std::size_t maxPrefabDepth = 16;
};

struct InstantiateResult {
    bool ok = false;
    std::string error;
    std::vector<std::string> warnings;
    std::vector<Entity> roots;         // entities created for document roots
    std::map<IdPath, Entity> entities; // document-local path -> entity
};

// Snapshot of a prefab instantiated in isolation: the values an instance shows
// when it has no overrides. Keyed by prefab-local path.
struct PrefabPristine {
    struct EntityState {
        IdPath parent; // prefab-local; empty for the root
        std::map<std::string, std::vector<PropertyValue>> components; // type -> props
    };
    assets::AssetGuid prefab{};
    std::uint64_t rootId = 0;
    std::map<IdPath, EntityState> entities;

    const EntityState* find(const IdPath& prefabLocalPath) const noexcept;
};

struct CaptureStats {
    std::size_t plainEntities = 0;
    std::size_t prefabInstances = 0;
    std::size_t overrides = 0;
    std::size_t skippedEntities = 0; // no SceneEntityId, or transient
};

class SceneSerializer
{
public:
    SceneSerializer(const ComponentRegistry& registry, IPrefabSource* prefabs);

    const ComponentRegistry& registry() const noexcept
    {
        return m_registry;
    }
    IPrefabSource* prefabSource() const noexcept
    {
        return m_prefabs;
    }

    InstantiateResult instantiate(const SceneDocument& document, Scene& scene,
                                  const InstantiateOptions& options = {}) const;

    // Captures every entity that has a SceneEntityId (and no TransientComponent).
    bool capture(const Scene& scene, DocumentKind kind, std::string name,
                 SceneDocument& outDocument, std::string* outError = nullptr,
                 CaptureStats* outStats = nullptr) const;

    // Pristine state of a prefab (cached until the prefab source's revision changes).
    std::shared_ptr<const PrefabPristine> pristine(const assets::AssetGuid& prefab,
                                                   std::string* outError = nullptr) const;

    // For an entity that belongs to a prefab instance, the owning instance root
    // and the entity's prefab-local path. Returns false for plain entities.
    bool prefabOwnership(const Scene& scene, Entity entity, Entity& outInstanceRoot,
                         IdPath& outPrefabLocalPath) const;

    // The prefab's value for `component.property` on a prefab-owned entity.
    // Returns false when the entity is not prefab-owned or the prefab does not
    // have that component (an added component).
    bool prefabValue(const Scene& scene, Entity entity, const ComponentTypeInfo& component,
                     std::size_t propertyIndex, PropertyValue& outValue) const;

    void clearPristineCache() const;

private:
    struct Context;
    bool instantiateDocument(const SceneDocument& document, Scene& scene, Context& ctx,
                             std::size_t depth, std::map<IdPath, Entity>& outEntities,
                             std::vector<Entity>& outRoots) const;
    bool applyInstanceEdits(const EntityRecord& record, Scene& scene,
                            std::map<IdPath, Entity>& prefabEntities, Context& ctx) const;

    const ComponentRegistry& m_registry;
    IPrefabSource* m_prefabs = nullptr;

    mutable std::mutex m_cacheMutex;
    mutable std::uint64_t m_cacheRevision = 0;
    mutable std::map<assets::AssetGuid, std::shared_ptr<const PrefabPristine>> m_pristineCache;
};

// Destroys `root` and its whole subtree (Scene::destroyEntity only removes one
// entity and re-roots its children).
void destroyEntityTree(Scene& scene, Entity root);

// Every live entity with a SceneEntityId, by path.
std::map<IdPath, Entity> indexEntitiesByPath(const Scene& scene);

// Applies a JSON component payload (already upgraded) onto `entity`.
bool applyComponentData(const ComponentRegistry& registry, Scene& scene, Entity entity,
                        const ComponentData& data, std::string* outError);

} // namespace ge::scene
