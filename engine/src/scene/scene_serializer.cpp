// engine/src/scene/scene_serializer.cpp (M4-04)
#include "scene/scene_serializer.h"

#include "assets/asset_database.h"
#include "core/Transform.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <system_error>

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

IdPath concat(const IdPath& a, const IdPath& b)
{
    IdPath out;
    out.reserve(a.size() + b.size());
    out.insert(out.end(), a.begin(), a.end());
    out.insert(out.end(), b.begin(), b.end());
    return out;
}

// Instance-relative path of a prefab-local path: the prefab root maps to the
// instance itself, every other entity keeps its prefab-local path.
IdPath instanceRelative(std::uint64_t prefabRootId, const IdPath& prefabLocal)
{
    if (prefabLocal.size() == 1u && prefabLocal.front() == prefabRootId) {
        return {};
    }
    return prefabLocal;
}

} // namespace

// ===========================================================================
// Prefab sources
// ===========================================================================

void InMemoryPrefabSource::add(const assets::AssetGuid& guid, SceneDocument document)
{
    m_docs[guid] = std::make_shared<const SceneDocument>(std::move(document));
    ++m_revision;
}

void InMemoryPrefabSource::remove(const assets::AssetGuid& guid)
{
    m_docs.erase(guid);
    ++m_revision;
}

std::shared_ptr<const SceneDocument> InMemoryPrefabSource::loadPrefab(const assets::AssetGuid& guid,
                                                                      std::string* outError)
{
    const auto it = m_docs.find(guid);
    if (it == m_docs.end()) {
        setError(outError, "prefab " + guid.toString() + " not found");
        return nullptr;
    }
    return it->second;
}

DatabasePrefabSource::DatabasePrefabSource(const assets::AssetDatabase& database,
                                           const ComponentRegistry& registry)
    : m_db(database), m_registry(registry)
{
}

std::uint64_t DatabasePrefabSource::revision() const noexcept
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_revision;
}

void DatabasePrefabSource::invalidate()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cache.clear();
    ++m_revision;
}

std::shared_ptr<const SceneDocument> DatabasePrefabSource::loadPrefab(const assets::AssetGuid& guid,
                                                                      std::string* outError)
{
    const assets::AssetRecord* record = m_db.findByGuid(guid);
    if (record == nullptr) {
        setError(outError, "prefab " + guid.toString() + " is not in the asset database");
        return nullptr;
    }
    // Cache key: size + modification time of the source, so an editor that
    // saves a prefab sees the new content without rescanning the database.
    std::error_code ec;
    const auto size = std::filesystem::file_size(record->absoluteSourcePath, ec);
    const auto mtime = std::filesystem::last_write_time(record->absoluteSourcePath, ec);
    const std::string stamp =
        std::to_string(size) + ":" + std::to_string(mtime.time_since_epoch().count());

    std::lock_guard<std::mutex> lock(m_mutex);
    if (const auto it = m_cache.find(guid); it != m_cache.end() && it->second.sourceHash == stamp) {
        return it->second.doc;
    }
    DocumentReadOptions opts;
    opts.registry = &m_registry;
    opts.resolveReference = [this, record](std::string_view ref) -> assets::AssetGuid {
        const std::filesystem::path base =
            std::filesystem::path(record->logicalPath).parent_path() / std::string(ref);
        const std::string norm =
            assets::AssetDatabase::normalizeLogicalPath(base.lexically_normal().generic_string());
        if (const assets::AssetRecord* r = m_db.findByPath(norm)) {
            return r->guid;
        }
        if (const assets::AssetRecord* r = m_db.findByPath(ref)) {
            return r->guid;
        }
        return assets::AssetGuid::nil();
    };
    auto doc = std::make_shared<SceneDocument>();
    std::string err;
    if (!loadSceneDocumentFile(record->absoluteSourcePath, *doc, opts, &err)) {
        setError(outError, err);
        return nullptr;
    }
    if (doc->kind != DocumentKind::Prefab) {
        setError(outError, record->logicalPath + " is not a prefab document");
        return nullptr;
    }
    // Only a changed document invalidates pristine caches; a first load does not.
    const bool replaced = m_cache.count(guid) != 0u;
    m_cache[guid] = Entry{stamp, doc};
    if (replaced) {
        ++m_revision;
    }
    return doc;
}

// ===========================================================================
// Helpers
// ===========================================================================

const PrefabPristine::EntityState*
PrefabPristine::find(const IdPath& prefabLocalPath) const noexcept
{
    const auto it = entities.find(prefabLocalPath);
    return it != entities.end() ? &it->second : nullptr;
}

void destroyEntityTree(Scene& scene, Entity root)
{
    if (!scene.isAlive(root)) {
        return;
    }
    ECSManager& ecs = scene.ecs();
    std::vector<Entity> order;
    std::vector<Entity> stack{root};
    while (!stack.empty()) {
        const Entity e = stack.back();
        stack.pop_back();
        order.push_back(e);
        if (const Hierarchy* h = ecs.tryGetComponent<Hierarchy>(e)) {
            for (const EntityIndex child : h->children) {
                const Entity c = ecs.findEntity(child);
                if (c.isValid()) {
                    stack.push_back(c);
                }
            }
        }
    }
    // Children first, so destroying a parent never re-roots a doomed child.
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        scene.destroyEntity(*it);
    }
}

std::map<IdPath, Entity> indexEntitiesByPath(const Scene& scene)
{
    std::map<IdPath, Entity> out;
    const ECSManager& ecs = scene.ecs();
    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        if (!e.isValid() || ecs.hasComponent<TransientComponent>(e)) {
            continue;
        }
        if (const SceneEntityId* id = ecs.tryGetComponent<SceneEntityId>(e)) {
            if (!id->path.empty()) {
                out.emplace(id->path, e);
            }
        }
    }
    return out;
}

bool applyComponentData(const ComponentRegistry& registry, Scene& scene, Entity entity,
                        const ComponentData& data, std::string* outError)
{
    const ComponentTypeInfo* info = registry.find(data.type);
    if (info == nullptr) {
        setError(outError, "unknown component '" + data.type + "'");
        return false;
    }
    ECSManager& ecs = scene.ecs();
    void* component = info->get(ecs, entity);
    if (component == nullptr) {
        component = info->add(ecs, entity);
    }
    std::string err;
    if (!componentFromJson(*info, data.properties, component, true, &err)) {
        setError(outError, err);
        return false;
    }
    return true;
}

// ===========================================================================
// SceneSerializer
// ===========================================================================

struct SceneSerializer::Context {
    std::vector<assets::AssetGuid> prefabStack;
    std::vector<std::string> warnings;
    std::string error;
    std::size_t maxDepth = 16;
};

SceneSerializer::SceneSerializer(const ComponentRegistry& registry, IPrefabSource* prefabs)
    : m_registry(registry), m_prefabs(prefabs)
{
}

bool SceneSerializer::applyInstanceEdits(const EntityRecord& record, Scene& scene,
                                         std::map<IdPath, Entity>& prefabEntities,
                                         Context& ctx) const
{
    ECSManager& ecs = scene.ecs();
    const std::string where = "instance " + std::to_string(record.id);
    const auto target = [&](const IdPath& p, const char* what) -> Entity {
        const auto it = prefabEntities.find(p);
        if (it == prefabEntities.end() || !scene.isAlive(it->second)) {
            ctx.warnings.push_back(where + ": stale " + what + " target " + idPathToString(p) +
                                   " (not in prefab)");
            return Entity{};
        }
        return it->second;
    };

    // 1. Removed entities (whole subtrees).
    for (const IdPath& p : record.removedEntities) {
        const Entity e = target(p, "removed-entity");
        if (!e.isValid()) {
            continue;
        }
        const SceneEntityId* id = ecs.tryGetComponent<SceneEntityId>(e);
        const Hierarchy* h = ecs.tryGetComponent<Hierarchy>(e);
        if (h != nullptr && h->parent == kInvalidEntityIndex) {
            ctx.warnings.push_back(where + ": cannot remove the prefab root; ignored");
            continue;
        }
        (void)id;
        destroyEntityTree(scene, e);
    }
    for (auto it = prefabEntities.begin(); it != prefabEntities.end();) {
        it = scene.isAlive(it->second) ? std::next(it) : prefabEntities.erase(it);
    }

    // 2. Removed components.
    for (const ComponentRemoval& cr : record.removedComponents) {
        const Entity e = target(cr.target, "removed-component");
        if (!e.isValid()) {
            continue;
        }
        const ComponentTypeInfo* info = m_registry.find(cr.component);
        if (info == nullptr || !info->removable) {
            ctx.warnings.push_back(where + ": component '" + cr.component +
                                   "' cannot be removed; ignored");
            continue;
        }
        if (info->has(ecs, e)) {
            info->remove(ecs, e);
        }
    }

    // 3. Added components.
    for (const ComponentAddition& ca : record.addedComponents) {
        const Entity e = target(ca.target, "added-component");
        if (!e.isValid()) {
            continue;
        }
        std::string err;
        if (!applyComponentData(m_registry, scene, e, ca.component, &err)) {
            ctx.error = std::string(where).append(": ").append(err);
            return false;
        }
    }

    // 4. Property overrides.
    for (const PropertyOverride& po : record.overrides) {
        const Entity e = target(po.target, "override");
        if (!e.isValid()) {
            continue;
        }
        const ComponentTypeInfo* info = m_registry.find(po.component);
        if (info == nullptr) {
            ctx.error = where + ": override on unknown component '" + po.component + "'";
            return false;
        }
        void* component = info->get(ecs, e);
        if (component == nullptr) {
            ctx.warnings.push_back(where + ": stale override " + po.component + "." + po.property +
                                   " on " + idPathToString(po.target) + " (component not present)");
            continue;
        }
        const PropertyInfo* prop = info->findProperty(po.property);
        PropertyValue v;
        std::string err;
        if (prop == nullptr || !propertyFromJson(*prop, po.value, v, &err)) {
            ctx.error = where + ": invalid override " + po.component + "." + po.property +
                        (err.empty() ? "" : ": " + err);
            return false;
        }
        prop->set(component, v);
    }
    return true;
}

bool SceneSerializer::instantiateDocument(const SceneDocument& document, Scene& scene, Context& ctx,
                                          std::size_t depth, std::map<IdPath, Entity>& outEntities,
                                          std::vector<Entity>& outRoots) const
{
    ECSManager& ecs = scene.ecs();
    std::vector<std::pair<const EntityRecord*, Entity>> created;
    created.reserve(document.entities.size());

    for (const EntityRecord& rec : document.entities) {
        if (!rec.isPrefabInstance()) {
            const Entity e = scene.createEntity();
            for (const ComponentData& cd : rec.components) {
                std::string err;
                if (!applyComponentData(m_registry, scene, e, cd, &err)) {
                    ctx.error = "entity " + std::to_string(rec.id) + ": " + err;
                    return false;
                }
            }
            outEntities[IdPath{rec.id}] = e;
            created.emplace_back(&rec, e);
            continue;
        }

        if (m_prefabs == nullptr) {
            ctx.error = "entity " + std::to_string(rec.id) +
                        " is a prefab instance but no prefab source is configured";
            return false;
        }
        if (depth >= ctx.maxDepth) {
            ctx.error = "prefab nesting deeper than " + std::to_string(ctx.maxDepth);
            return false;
        }
        if (std::find(ctx.prefabStack.begin(), ctx.prefabStack.end(), rec.prefab) !=
            ctx.prefabStack.end()) {
            ctx.error = "prefab cycle: " + rec.prefab.toString() + " instantiates itself";
            return false;
        }
        std::string err;
        const std::shared_ptr<const SceneDocument> prefab = m_prefabs->loadPrefab(rec.prefab, &err);
        if (!prefab) {
            ctx.error = "entity " + std::to_string(rec.id) + ": " + err;
            return false;
        }
        const std::uint64_t prefabRoot = prefab->rootId();
        if (prefab->kind != DocumentKind::Prefab || prefabRoot == 0u) {
            ctx.error = "entity " + std::to_string(rec.id) + ": " + rec.prefab.toString() +
                        " is not a single-root prefab";
            return false;
        }

        ctx.prefabStack.push_back(rec.prefab);
        std::map<IdPath, Entity> sub;
        std::vector<Entity> subRoots;
        const bool ok = instantiateDocument(*prefab, scene, ctx, depth + 1, sub, subRoots);
        ctx.prefabStack.pop_back();
        if (!ok) {
            return false;
        }
        if (!applyInstanceEdits(rec, scene, sub, ctx)) {
            return false;
        }
        const auto rootIt = sub.find(IdPath{prefabRoot});
        if (rootIt == sub.end()) {
            ctx.error = "prefab " + rec.prefab.toString() + " lost its root";
            return false;
        }
        const Entity root = rootIt->second;
        ecs.addComponent<PrefabInstanceComponent>(root, PrefabInstanceComponent{rec.prefab});
        for (const auto& [local, e] : sub) {
            outEntities[concat(IdPath{rec.id}, instanceRelative(prefabRoot, local))] = e;
        }
        created.emplace_back(&rec, root);
    }

    // Parent links last: a record may name a parent that lives inside an
    // instance instantiated after it.
    for (const auto& [rec, e] : created) {
        if (rec->parent.empty()) {
            outRoots.push_back(e);
            continue;
        }
        const auto it = outEntities.find(rec->parent);
        if (it == outEntities.end() || !scene.isAlive(it->second)) {
            ctx.warnings.push_back("entity " + std::to_string(rec->id) + ": parent " +
                                   idPathToString(rec->parent) + " not found; made a root");
            outRoots.push_back(e);
            continue;
        }
        if (!scene.setParent(e, it->second)) {
            ctx.warnings.push_back("entity " + std::to_string(rec->id) +
                                   ": parent link would form a cycle; made a root");
            outRoots.push_back(e);
        }
    }
    return true;
}

InstantiateResult SceneSerializer::instantiate(const SceneDocument& document, Scene& scene,
                                               const InstantiateOptions& options) const
{
    InstantiateResult result;
    Context ctx;
    ctx.maxDepth = options.maxPrefabDepth;
    std::map<IdPath, Entity> entities;
    std::vector<Entity> roots;
    const bool ok = instantiateDocument(document, scene, ctx, 0, entities, roots);
    result.warnings = std::move(ctx.warnings);
    if (!ok) {
        // Leave no half-built document behind.
        for (const auto& [path, e] : entities) {
            if (scene.isAlive(e)) {
                destroyEntityTree(scene, e);
            }
        }
        result.error = ctx.error.empty() ? "instantiation failed" : ctx.error;
        return result;
    }
    ECSManager& ecs = scene.ecs();
    for (const auto& [path, e] : entities) {
        ecs.addComponent<SceneEntityId>(e, SceneEntityId{concat(options.pathPrefix, path)});
    }
    if (options.parent.isValid() && scene.isAlive(options.parent)) {
        for (const Entity r : roots) {
            scene.setParent(r, options.parent);
        }
    }
    result.roots = std::move(roots);
    result.entities = std::move(entities);
    result.ok = true;
    return result;
}

void SceneSerializer::clearPristineCache() const
{
    std::lock_guard<std::mutex> lock(m_cacheMutex);
    m_pristineCache.clear();
}

std::shared_ptr<const PrefabPristine> SceneSerializer::pristine(const assets::AssetGuid& prefab,
                                                                std::string* outError) const
{
    if (m_prefabs == nullptr) {
        setError(outError, "no prefab source configured");
        return nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(m_cacheMutex);
        if (m_cacheRevision != m_prefabs->revision()) {
            m_pristineCache.clear();
        }
        if (const auto it = m_pristineCache.find(prefab); it != m_pristineCache.end()) {
            return it->second;
        }
    }

    std::string err;
    const std::shared_ptr<const SceneDocument> doc = m_prefabs->loadPrefab(prefab, &err);
    if (!doc) {
        setError(outError, err);
        return nullptr;
    }
    // The prefab source may have bumped its revision while loading; capture it
    // after the load so this entry is not discarded immediately.
    const std::uint64_t revisionAfterLoad = m_prefabs->revision();

    ECSManager scratchEcs;
    Scene scratch(scratchEcs);
    InstantiateResult r = instantiate(*doc, scratch);
    if (!r.ok) {
        setError(outError, "prefab " + prefab.toString() + ": " + r.error);
        return nullptr;
    }

    auto out = std::make_shared<PrefabPristine>();
    out->prefab = prefab;
    out->rootId = doc->rootId();
    const auto types = m_registry.sortedSerializableTypes();
    for (const auto& [path, e] : r.entities) {
        PrefabPristine::EntityState st;
        if (const Hierarchy* h = scratchEcs.tryGetComponent<Hierarchy>(e)) {
            if (h->parent != kInvalidEntityIndex) {
                const Entity p = scratchEcs.findEntity(h->parent);
                if (const SceneEntityId* pid = scratchEcs.tryGetComponent<SceneEntityId>(p)) {
                    st.parent = pid->path;
                }
            }
        }
        for (const ComponentTypeInfo* info : types) {
            const void* c = info->getConst(scratchEcs, e);
            if (c == nullptr) {
                continue;
            }
            std::vector<PropertyValue> values;
            values.reserve(info->properties.size());
            for (const PropertyInfo& p : info->properties) {
                values.push_back(p.get(c));
            }
            st.components.emplace(info->name, std::move(values));
        }
        out->entities.emplace(path, std::move(st));
    }

    std::lock_guard<std::mutex> lock(m_cacheMutex);
    if (m_cacheRevision != revisionAfterLoad) {
        m_pristineCache.clear();
        m_cacheRevision = revisionAfterLoad;
    }
    m_pristineCache[prefab] = out;
    return out;
}

bool SceneSerializer::prefabOwnership(const Scene& scene, Entity entity, Entity& outInstanceRoot,
                                      IdPath& outPrefabLocalPath) const
{
    const ECSManager& ecs = scene.ecs();
    const SceneEntityId* id = ecs.tryGetComponent<SceneEntityId>(entity);
    if (id == nullptr || id->path.empty()) {
        return false;
    }
    if (id->path.size() == 1u) {
        const PrefabInstanceComponent* pi = ecs.tryGetComponent<PrefabInstanceComponent>(entity);
        if (pi == nullptr) {
            return false;
        }
        const auto p = pristine(pi->prefab);
        if (!p) {
            return false;
        }
        outInstanceRoot = entity;
        outPrefabLocalPath = IdPath{p->rootId};
        return true;
    }
    // The owner is the instance root [path[0]], which is always an ancestor of
    // its prefab-owned entities; walk up instead of indexing the whole scene.
    const IdPath ownerPath{id->path.front()};
    Entity cur = entity;
    std::size_t guard = 0;
    while (guard++ <= kMaxIdPathLength * 64u) {
        const Hierarchy* h = ecs.tryGetComponent<Hierarchy>(cur);
        if (h == nullptr || h->parent == kInvalidEntityIndex) {
            break;
        }
        cur = ecs.findEntity(h->parent);
        const SceneEntityId* pid = ecs.tryGetComponent<SceneEntityId>(cur);
        if (pid != nullptr && pid->path == ownerPath) {
            if (!ecs.hasComponent<PrefabInstanceComponent>(cur)) {
                return false;
            }
            outInstanceRoot = cur;
            outPrefabLocalPath.assign(id->path.begin() + 1, id->path.end());
            return true;
        }
    }
    return false;
}

bool SceneSerializer::prefabValue(const Scene& scene, Entity entity,
                                  const ComponentTypeInfo& component, std::size_t propertyIndex,
                                  PropertyValue& outValue) const
{
    Entity root{};
    IdPath local;
    if (!prefabOwnership(scene, entity, root, local)) {
        return false;
    }
    const PrefabInstanceComponent* pi = scene.ecs().tryGetComponent<PrefabInstanceComponent>(root);
    if (pi == nullptr) {
        return false;
    }
    const auto p = pristine(pi->prefab);
    if (!p) {
        return false;
    }
    const PrefabPristine::EntityState* st = p->find(local);
    if (st == nullptr) {
        return false;
    }
    const auto c = st->components.find(component.name);
    if (c == st->components.end() || propertyIndex >= c->second.size()) {
        return false;
    }
    outValue = c->second[propertyIndex];
    return true;
}

bool SceneSerializer::capture(const Scene& scene, DocumentKind kind, std::string name,
                              SceneDocument& outDocument, std::string* outError,
                              CaptureStats* outStats) const
{
    const ECSManager& ecs = scene.ecs();
    CaptureStats stats;

    std::map<IdPath, Entity> byPath;
    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        if (!e.isValid()) {
            continue;
        }
        const SceneEntityId* id = ecs.tryGetComponent<SceneEntityId>(e);
        if (id == nullptr || id->path.empty() || ecs.hasComponent<TransientComponent>(e)) {
            ++stats.skippedEntities;
            continue;
        }
        if (!byPath.emplace(id->path, e).second) {
            setError(outError, "two entities share the path " + idPathToString(id->path));
            return false;
        }
    }

    const auto pathOf = [&](Entity e, IdPath& out) -> bool {
        const SceneEntityId* id = ecs.tryGetComponent<SceneEntityId>(e);
        if (id == nullptr || id->path.empty() || ecs.hasComponent<TransientComponent>(e)) {
            return false;
        }
        out = id->path;
        return true;
    };

    const auto types = m_registry.sortedSerializableTypes();
    SceneDocument doc;
    doc.kind = kind;
    doc.name = std::move(name);

    for (const auto& [path, e] : byPath) {
        if (path.size() != 1u) {
            continue; // prefab-owned; handled through its instance
        }
        EntityRecord rec;
        rec.id = path.front();
        if (const Hierarchy* h = ecs.tryGetComponent<Hierarchy>(e);
            h != nullptr && h->parent != kInvalidEntityIndex) {
            const Entity parent = ecs.findEntity(h->parent);
            if (!pathOf(parent, rec.parent)) {
                setError(outError, "entity " + std::to_string(rec.id) +
                                       " has a parent that is not part of the document");
                return false;
            }
        }

        const PrefabInstanceComponent* pi = ecs.tryGetComponent<PrefabInstanceComponent>(e);
        if (pi == nullptr) {
            for (const ComponentTypeInfo* info : types) {
                if (const void* c = info->getConst(ecs, e)) {
                    ComponentData cd;
                    cd.type = info->name;
                    cd.version = info->version;
                    cd.properties = componentToJson(*info, c);
                    rec.components.push_back(std::move(cd));
                }
            }
            ++stats.plainEntities;
            doc.entities.push_back(std::move(rec));
            continue;
        }

        rec.prefab = pi->prefab;
        std::string err;
        const auto pristineState = pristine(pi->prefab, &err);
        if (!pristineState) {
            setError(outError, "entity " + std::to_string(rec.id) + ": " + err);
            return false;
        }
        const std::uint64_t instanceId = rec.id;
        const auto runtimePathOf = [&](const IdPath& local) {
            return concat(IdPath{instanceId}, instanceRelative(pristineState->rootId, local));
        };
        for (const auto& [local, st] : pristineState->entities) {
            const auto liveIt = byPath.find(runtimePathOf(local));
            if (liveIt == byPath.end()) {
                // Only the topmost removed entity is recorded; its subtree goes with it.
                const bool parentAlsoGone =
                    !st.parent.empty() && byPath.count(runtimePathOf(st.parent)) == 0u;
                if (!parentAlsoGone) {
                    rec.removedEntities.push_back(local);
                }
                continue;
            }
            const Entity live = liveIt->second;
            for (const ComponentTypeInfo* info : types) {
                const void* liveComp = info->getConst(ecs, live);
                const auto pc = st.components.find(info->name);
                const bool inPrefab = pc != st.components.end();
                if (liveComp == nullptr) {
                    if (inPrefab) {
                        rec.removedComponents.push_back(ComponentRemoval{local, info->name});
                    }
                    continue;
                }
                if (!inPrefab) {
                    ComponentAddition ca;
                    ca.target = local;
                    ca.component.type = info->name;
                    ca.component.version = info->version;
                    ca.component.properties = componentToJson(*info, liveComp);
                    rec.addedComponents.push_back(std::move(ca));
                    continue;
                }
                for (std::size_t i = 0; i < info->properties.size(); ++i) {
                    const PropertyInfo& p = info->properties[i];
                    const PropertyValue lv = p.get(liveComp);
                    if (i < pc->second.size() && valuesEqual(lv, pc->second[i])) {
                        continue;
                    }
                    PropertyOverride po;
                    po.target = local;
                    po.component = info->name;
                    po.componentVersion = info->version;
                    po.property = p.name;
                    po.value = propertyToJson(p, lv);
                    rec.overrides.push_back(std::move(po));
                    ++stats.overrides;
                }
            }
        }
        ++stats.prefabInstances;
        doc.entities.push_back(std::move(rec));
    }

    canonicalizeSceneDocument(doc, &m_registry);
    std::string err;
    if (!validateSceneDocument(doc, &m_registry, &err)) {
        setError(outError, "captured document is invalid: " + err);
        return false;
    }
    outDocument = std::move(doc);
    if (outStats != nullptr) {
        *outStats = stats;
    }
    return true;
}

} // namespace ge::scene
