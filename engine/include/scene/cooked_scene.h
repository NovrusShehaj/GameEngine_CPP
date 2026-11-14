// engine/include/scene/cooked_scene.h
// Cooked entity tables <-> live scenes (M4-04, M4-06).
//
// The cooker instantiates a level or prefab document (prefab instances expanded,
// overrides applied) and flattens the result into a CookedEntityTable. The
// runtime, including the headless server (D-10), instantiates that table without
// ever touching JSON or prefab documents (D-12).
#pragma once

#include "assets/cooked_formats.h"
#include "core/Scene.h"
#include "scene/components.h"
#include "scene/reflection.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ge::scene
{

// A fingerprint of every serializable component type (name, version, property
// names and types). The cooker folds it into the artifact key of prefabs, levels
// and models, so changing a component definition recooks every asset that
// stores it.
std::string componentRegistrySignature(const ComponentRegistry& registry);

// Flattens every entity with a SceneEntityId (and no TransientComponent) into a
// table where parents precede children and siblings keep path order.
bool flattenSceneToCookedTable(const Scene& scene, const ComponentRegistry& registry,
                               std::vector<assets::CookedEntityRecord>& outTable,
                               std::string* outError = nullptr);

// Encodes one live component as a cooked record.
assets::CookedComponentRecord encodeCookedComponent(const ComponentTypeInfo& info,
                                                    const void* component);

// Decodes `record` onto `entity`, adding the component when missing. Unknown
// component types are reported through `outUnknown` and skipped; a version
// mismatch is an error (the asset must be recooked).
bool applyCookedComponent(const ComponentRegistry& registry, Scene& scene, Entity entity,
                          const assets::CookedComponentRecord& record, std::string* outError,
                          bool* outUnknown = nullptr);

struct CookedInstantiateOptions {
    Entity parent{};        // table roots are attached under this entity
    IdPath pathPrefix;      // prepended to every SceneEntityId path
    bool transient = false; // mark every created entity TransientComponent
};

struct CookedInstantiateResult {
    bool ok = false;
    std::string error;
    std::vector<std::string> warnings;
    std::vector<Entity> entities; // table order
    std::size_t unknownComponents = 0;
};

CookedInstantiateResult instantiateCookedEntities(std::span<const assets::CookedEntityRecord> table,
                                                  Scene& scene, const ComponentRegistry& registry,
                                                  const CookedInstantiateOptions& options = {});

// Spawns a cooked prefab: the instance root gets PrefabInstanceComponent and the
// path [instanceId]; its entities follow the document path scheme.
CookedInstantiateResult instantiateCookedPrefab(const assets::CookedPrefabData& prefab,
                                                Scene& scene, const ComponentRegistry& registry,
                                                std::uint64_t instanceId, Entity parent = {});

} // namespace ge::scene
