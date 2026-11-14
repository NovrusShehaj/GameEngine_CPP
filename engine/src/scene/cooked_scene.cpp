// engine/src/scene/cooked_scene.cpp (M4-04)
#include "scene/cooked_scene.h"

#include "core/Transform.h"

#include <algorithm>
#include <map>

namespace ge::scene
{

namespace
{

void setError(std::string* outError, std::string message)
{
    if (outError != nullptr) {
        *outError = std::move(message);
    }
}

} // namespace

std::string componentRegistrySignature(const ComponentRegistry& registry)
{
    std::string sig;
    for (const ComponentTypeInfo* info : registry.sortedSerializableTypes()) {
        sig += info->name;
        sig += '@';
        sig += std::to_string(info->version);
        sig += '{';
        for (const PropertyInfo& p : info->properties) {
            sig += p.name;
            sig += ':';
            sig += std::string(propertyTypeName(p.type));
            sig += ';';
        }
        sig += '}';
    }
    return sig;
}

assets::CookedComponentRecord encodeCookedComponent(const ComponentTypeInfo& info,
                                                    const void* component)
{
    assets::CookedComponentRecord rec;
    rec.type = info.name;
    rec.version = info.version;
    rec.properties = encodeComponentBinary(info, component);
    return rec;
}

bool flattenSceneToCookedTable(const Scene& scene, const ComponentRegistry& registry,
                               std::vector<assets::CookedEntityRecord>& outTable,
                               std::string* outError)
{
    const ECSManager& ecs = scene.ecs();
    std::map<IdPath, Entity> byPath;
    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        if (!e.isValid() || ecs.hasComponent<TransientComponent>(e)) {
            continue;
        }
        if (const SceneEntityId* id = ecs.tryGetComponent<SceneEntityId>(e)) {
            if (!byPath.emplace(id->path, e).second) {
                setError(outError, "duplicate entity path while flattening");
                return false;
            }
        }
    }

    const auto types = registry.sortedSerializableTypes();
    std::vector<assets::CookedEntityRecord> table;
    table.reserve(byPath.size());
    std::map<EntityIndex, std::int32_t> tableIndex;

    // Depth-first from roots in path order; children in path order, so the
    // output does not depend on ECS slot allocation.
    std::map<EntityIndex, std::vector<std::pair<IdPath, Entity>>> children;
    std::vector<std::pair<IdPath, Entity>> roots;
    for (const auto& [path, e] : byPath) {
        const Hierarchy* h = ecs.tryGetComponent<Hierarchy>(e);
        const Entity parent = (h != nullptr && h->parent != kInvalidEntityIndex)
                                  ? ecs.findEntity(h->parent)
                                  : Entity{};
        const bool parentIncluded = parent.isValid() && ecs.hasComponent<SceneEntityId>(parent) &&
                                    !ecs.hasComponent<TransientComponent>(parent);
        if (parentIncluded) {
            children[parent.index()].emplace_back(path, e);
        } else {
            roots.emplace_back(path, e);
        }
    }

    std::vector<std::pair<Entity, std::int32_t>> stack;
    for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
        stack.emplace_back(it->second, -1);
    }
    while (!stack.empty()) {
        const auto [e, parentIdx] = stack.back();
        stack.pop_back();
        assets::CookedEntityRecord rec;
        rec.path = ecs.tryGetComponent<SceneEntityId>(e)->path;
        rec.parentIndex = parentIdx;
        if (const auto* pi = ecs.tryGetComponent<PrefabInstanceComponent>(e)) {
            rec.prefabInstance = pi->prefab;
        }
        for (const ComponentTypeInfo* info : types) {
            if (const void* c = info->getConst(ecs, e)) {
                rec.components.push_back(encodeCookedComponent(*info, c));
            }
        }
        const auto myIndex = static_cast<std::int32_t>(table.size());
        tableIndex[e.index()] = myIndex;
        table.push_back(std::move(rec));
        if (const auto ch = children.find(e.index()); ch != children.end()) {
            for (auto it = ch->second.rbegin(); it != ch->second.rend(); ++it) {
                stack.emplace_back(it->second, myIndex);
            }
        }
    }
    outTable = std::move(table);
    return true;
}

bool applyCookedComponent(const ComponentRegistry& registry, Scene& scene, Entity entity,
                          const assets::CookedComponentRecord& record, std::string* outError,
                          bool* outUnknown)
{
    if (outUnknown != nullptr) {
        *outUnknown = false;
    }
    const ComponentTypeInfo* info = registry.find(record.type);
    if (info == nullptr || !info->serializable) {
        if (outUnknown != nullptr) {
            *outUnknown = true;
        }
        return true;
    }
    if (record.version != info->version) {
        setError(outError, "component '" + record.type + "' was cooked at version " +
                               std::to_string(record.version) + " but this build has version " +
                               std::to_string(info->version) + "; recook the asset");
        return false;
    }
    ECSManager& ecs = scene.ecs();
    void* c = info->get(ecs, entity);
    if (c == nullptr) {
        c = info->add(ecs, entity);
    }
    return decodeComponentBinary(*info, record.properties, c, outError);
}

CookedInstantiateResult instantiateCookedEntities(std::span<const assets::CookedEntityRecord> table,
                                                  Scene& scene, const ComponentRegistry& registry,
                                                  const CookedInstantiateOptions& options)
{
    CookedInstantiateResult result;
    ECSManager& ecs = scene.ecs();
    result.entities.reserve(table.size());
    const auto rollback = [&]() {
        for (auto it = result.entities.rbegin(); it != result.entities.rend(); ++it) {
            scene.destroyEntity(*it);
        }
        result.entities.clear();
    };
    for (std::size_t i = 0; i < table.size(); ++i) {
        const assets::CookedEntityRecord& rec = table[i];
        if (rec.parentIndex >= static_cast<std::int32_t>(i) || rec.parentIndex < -1) {
            result.error = "cooked entity " + std::to_string(i) + ": parent does not precede it";
            rollback();
            return result;
        }
        Entity e{};
        try {
            e = scene.createEntity();
        } catch (const std::exception& ex) {
            result.error = std::string("cooked entity table: ") + ex.what();
            rollback();
            return result;
        }
        result.entities.push_back(e);
        for (const assets::CookedComponentRecord& c : rec.components) {
            bool unknown = false;
            std::string err;
            if (!applyCookedComponent(registry, scene, e, c, &err, &unknown)) {
                result.error = "cooked entity " + std::to_string(i) + ": " + err;
                rollback();
                return result;
            }
            if (unknown) {
                ++result.unknownComponents;
                result.warnings.push_back("cooked entity " + std::to_string(i) +
                                          ": unknown component '" + c.type + "' skipped");
            }
        }
        IdPath path = options.pathPrefix;
        path.insert(path.end(), rec.path.begin(), rec.path.end());
        ecs.addComponent<SceneEntityId>(e, SceneEntityId{std::move(path)});
        if (rec.prefabInstance.valid()) {
            ecs.addComponent<PrefabInstanceComponent>(e,
                                                      PrefabInstanceComponent{rec.prefabInstance});
        }
        if (options.transient) {
            ecs.addComponent<TransientComponent>(e);
        }
        if (rec.parentIndex >= 0) {
            scene.setParent(e, result.entities[static_cast<std::size_t>(rec.parentIndex)]);
        } else if (options.parent.isValid() && scene.isAlive(options.parent)) {
            scene.setParent(e, options.parent);
        }
    }
    result.ok = true;
    return result;
}

CookedInstantiateResult instantiateCookedPrefab(const assets::CookedPrefabData& prefab,
                                                Scene& scene, const ComponentRegistry& registry,
                                                std::uint64_t instanceId, Entity parent)
{
    CookedInstantiateResult result;
    if (prefab.entities.empty()) {
        result.error = "cooked prefab has no entities";
        return result;
    }
    // Prefab-local paths -> instance paths: the root becomes [instanceId], every
    // other entity [instanceId, ...localPath] (the document scheme).
    std::vector<assets::CookedEntityRecord> table = prefab.entities;
    const IdPath rootPath = table.front().path;
    for (assets::CookedEntityRecord& rec : table) {
        IdPath p{instanceId};
        if (rec.path != rootPath) {
            p.insert(p.end(), rec.path.begin(), rec.path.end());
        }
        rec.path = std::move(p);
    }
    table.front().prefabInstance = prefab.guid;
    CookedInstantiateOptions opts;
    opts.parent = parent;
    return instantiateCookedEntities(table, scene, registry, opts);
}

} // namespace ge::scene
