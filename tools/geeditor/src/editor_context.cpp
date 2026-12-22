// tools/geeditor/src/editor_context.cpp (M4-05)
#include "editor/editor_context.h"

#include "core/Transform.h"
#include "core/log.h"
#include "scene/behaviours.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <system_error>

namespace ge::editor
{

namespace
{

void setError(std::string* outError, std::string message)
{
    if (outError != nullptr) {
        *outError = std::move(message);
    }
}

bool isAncestorPath(const Scene& scene, Entity ancestor, Entity node)
{
    const ECSManager& ecs = scene.ecs();
    Entity cur = node;
    std::size_t guard = 0;
    while (cur.isValid() && guard++ < 100000u) {
        if (cur == ancestor) {
            return true;
        }
        const Hierarchy* h = ecs.tryGetComponent<Hierarchy>(cur);
        if (h == nullptr || h->parent == kInvalidEntityIndex) {
            return false;
        }
        cur = ecs.findEntity(h->parent);
    }
    return false;
}

struct WorldTrs {
    glm::dvec3 position{0.0};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
};

// World TRS by walking the parent chain (rotation/scale composed without shear).
WorldTrs worldTrs(const Scene& scene, Entity e)
{
    const ECSManager& ecs = scene.ecs();
    std::vector<const Transform*> chain;
    Entity cur = e;
    std::size_t guard = 0;
    while (cur.isValid() && guard++ < 100000u) {
        if (const Transform* t = ecs.tryGetComponent<Transform>(cur)) {
            chain.push_back(t);
        }
        const Hierarchy* h = ecs.tryGetComponent<Hierarchy>(cur);
        if (h == nullptr || h->parent == kInvalidEntityIndex) {
            break;
        }
        cur = ecs.findEntity(h->parent);
    }
    WorldTrs w;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        const Transform* t = *it;
        // Double precision end to end (D-13): kilometre offsets survive.
        const glm::dquat rq(static_cast<double>(w.rotation.w), static_cast<double>(w.rotation.x),
                            static_cast<double>(w.rotation.y), static_cast<double>(w.rotation.z));
        w.position += rq * (glm::dvec3(w.scale) * t->position());
        w.rotation = glm::normalize(w.rotation * t->rotation());
        w.scale *= t->scale();
    }
    return w;
}

// Records of `rootId` and every document record whose parent chain reaches it.
std::vector<const scene::EntityRecord*> subtreeRecords(const scene::SceneDocument& doc,
                                                       std::uint64_t rootId)
{
    std::set<std::uint64_t> inSubtree{rootId};
    bool grew = true;
    while (grew) {
        grew = false;
        for (const scene::EntityRecord& r : doc.entities) {
            if (!r.parent.empty() && inSubtree.count(r.parent.front()) != 0u &&
                inSubtree.insert(r.id).second) {
                grew = true;
            }
        }
    }
    std::vector<const scene::EntityRecord*> out;
    for (const scene::EntityRecord& r : doc.entities) {
        if (inSubtree.count(r.id) != 0u) {
            out.push_back(&r);
        }
    }
    return out;
}

// Copies records with fresh ids; parent paths that point inside the subtree are
// remapped (first element), the root's parent is replaced by `rootParent`.
scene::SceneDocument remapFragment(const std::vector<const scene::EntityRecord*>& records,
                                   std::uint64_t rootId,
                                   const std::function<std::uint64_t()>& allocate,
                                   const IdPath& rootParent)
{
    std::map<std::uint64_t, std::uint64_t> remap;
    for (const scene::EntityRecord* r : records) {
        remap[r->id] = allocate();
    }
    scene::SceneDocument frag;
    for (const scene::EntityRecord* r : records) {
        scene::EntityRecord copy = *r;
        copy.id = remap[r->id];
        if (r->id == rootId) {
            copy.parent = rootParent;
        } else if (!copy.parent.empty()) {
            copy.parent.front() = remap.at(copy.parent.front());
        }
        frag.entities.push_back(std::move(copy));
    }
    return frag;
}

} // namespace

EditorContext::EditorContext(EditorConfig config, const scene::ComponentRegistry& registry)
    : m_config(std::move(config)), m_registry(registry), m_ecs(std::make_unique<ECSManager>()),
      m_scene(std::make_unique<Scene>(*m_ecs))
{
    if (m_config.cacheRoot.empty() && !m_config.projectRoot.empty()) {
        m_config.cacheRoot = m_config.projectRoot / ".gecache";
    }
    m_serializer = std::make_unique<scene::SceneSerializer>(m_registry, nullptr);
}

EditorContext::~EditorContext() = default;

// ===========================================================================
// Project
// ===========================================================================

bool EditorContext::openProject(std::string* outError)
{
    if (m_config.projectRoot.empty()) {
        setError(outError, "no project root configured");
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(m_config.projectRoot, ec);
    m_db = std::make_unique<assets::AssetDatabase>(m_config.projectRoot, m_config.cacheRoot);
    if (!m_db->scan(true, outError)) {
        return false;
    }
    m_prefabs = std::make_unique<scene::DatabasePrefabSource>(*m_db, m_registry);
    m_serializer = std::make_unique<scene::SceneSerializer>(m_registry, m_prefabs.get());
    return true;
}

bool EditorContext::rescan(std::string* outError)
{
    if (!m_db) {
        return openProject(outError);
    }
    if (!m_db->scan(true, outError)) {
        return false;
    }
    m_prefabs->invalidate();
    m_serializer->clearPristineCache();
    return true;
}

cook::CookSummary EditorContext::cook(bool force)
{
    cook::CookOptions opts;
    opts.sourceRoot = m_config.projectRoot;
    opts.outputCacheRoot = m_config.cacheRoot;
    opts.forceRebuild = force;
    cook::CookSummary summary = cook::AssetCooker::execute(opts);
    std::string err;
    if (!rescan(&err)) {
        summary.success = false;
        summary.errors.push_back(err);
    }
    return summary;
}

assets::AssetGuid EditorContext::resolveAsset(const std::string& pathOrGuid) const
{
    const assets::AssetGuid g = assets::AssetGuid::parse(pathOrGuid);
    if (g.valid()) {
        return g;
    }
    if (m_db) {
        if (const assets::AssetRecord* r = m_db->findByPath(pathOrGuid)) {
            return r->guid;
        }
    }
    return assets::AssetGuid::nil();
}

// ===========================================================================
// Document
// ===========================================================================

void EditorContext::clearEditScene()
{
    ECSManager& ecs = *m_ecs;
    std::vector<Entity> all;
    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        if (e.isValid()) {
            all.push_back(e);
        }
    }
    for (const Entity e : all) {
        ecs.destroyEntity(e);
    }
}

void EditorContext::refreshNextId()
{
    const ECSManager& ecs = *m_ecs;
    std::uint64_t maxId = 0;
    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        if (const SceneEntityId* id =
                e.isValid() ? ecs.tryGetComponent<SceneEntityId>(e) : nullptr) {
            if (!id->path.empty()) {
                maxId = std::max(maxId, id->path.front());
            }
        }
    }
    m_nextId = std::max(m_nextId, maxId + 1u);
}

void EditorContext::pruneSelection()
{
    m_selection.erase(std::remove_if(m_selection.begin(), m_selection.end(),
                                     [this](const IdPath& p) { return !findEntity(p).isValid(); }),
                      m_selection.end());
}

bool EditorContext::instantiateInto(const scene::SceneDocument& doc, std::string* outError)
{
    const scene::InstantiateResult r = m_serializer->instantiate(doc, *m_scene);
    for (const std::string& w : r.warnings) {
        GE_LOG_WARN("Editor: " << w);
    }
    if (!r.ok) {
        setError(outError, r.error);
        return false;
    }
    return true;
}

void EditorContext::newDocument(scene::DocumentKind kind, std::string name)
{
    endPlay();
    clearEditScene();
    m_kind = kind;
    m_name = std::move(name);
    m_path.clear();
    m_commands.clear();
    m_savedState = m_commands.stateId();
    m_nameDirty = false;
    m_nextId = 1;
    m_selection.clear();
    ++m_worldRevision;
}

bool EditorContext::openDocument(const std::filesystem::path& file, std::string* outError)
{
    const std::filesystem::path abs = file.is_absolute() ? file : m_config.projectRoot / file;
    scene::DocumentReadOptions opts;
    opts.registry = &m_registry;
    if (m_db) {
        std::error_code ec;
        const std::filesystem::path rel = std::filesystem::relative(abs, m_config.projectRoot, ec);
        const std::filesystem::path relDir = rel.parent_path();
        opts.resolveReference = [this, relDir](std::string_view ref) {
            const std::string p = assets::AssetDatabase::normalizeLogicalPath(
                (relDir / std::string(ref)).lexically_normal().generic_string());
            if (const assets::AssetRecord* r = m_db->findByPath(p)) {
                return r->guid;
            }
            return assets::AssetGuid::nil();
        };
    }
    scene::SceneDocument doc;
    scene::DocumentLoadReport report;
    if (!scene::loadSceneDocumentFile(abs, doc, opts, outError, &report)) {
        return false;
    }
    for (const std::string& w : report.warnings) {
        GE_LOG_WARN("Editor: " << w);
    }
    endPlay();
    clearEditScene();
    if (!instantiateInto(doc, outError)) {
        clearEditScene();
        return false;
    }
    m_kind = doc.kind;
    m_name = doc.name;
    m_path = abs;
    m_commands.clear();
    m_savedState = m_commands.stateId();
    m_nameDirty = report.formatUpgraded; // an upgraded file differs on disk until saved
    m_nextId = 1;
    refreshNextId();
    m_selection.clear();
    ++m_worldRevision;
    return true;
}

bool EditorContext::captureDocument(scene::SceneDocument& out, std::string* outError) const
{
    return m_serializer->capture(*m_scene, m_kind, m_name, out, outError);
}

std::string EditorContext::documentText() const
{
    scene::SceneDocument doc;
    std::string err;
    if (!captureDocument(doc, &err)) {
        GE_LOG_ERROR("Editor: capture failed: " << err);
        return {};
    }
    return scene::writeSceneDocument(doc, &m_registry);
}

bool EditorContext::saveDocument(std::string* outError)
{
    if (m_path.empty()) {
        setError(outError, "the document has no file yet; use Save As");
        return false;
    }
    return saveDocumentAs(m_path, outError);
}

bool EditorContext::saveDocumentAs(const std::filesystem::path& file, std::string* outError)
{
    scene::SceneDocument doc;
    if (!captureDocument(doc, outError)) {
        return false;
    }
    const std::filesystem::path abs = file.is_absolute() ? file : m_config.projectRoot / file;
    if (!scene::saveSceneDocumentFile(abs, doc, &m_registry, outError)) {
        return false;
    }
    m_path = abs;
    m_savedState = m_commands.stateId();
    m_nameDirty = false;
    if (m_db) {
        std::error_code ec;
        const auto rel = std::filesystem::relative(abs, m_config.projectRoot, ec);
        if (!ec && !rel.empty() && rel.native()[0] != '.') {
            rescan(nullptr); // new documents get a .meta sidecar and a GUID
        }
    }
    return true;
}

void EditorContext::setDocumentName(std::string name)
{
    if (name != m_name) {
        m_name = std::move(name);
        m_nameDirty = true;
    }
}

bool EditorContext::isDirty() const noexcept
{
    return m_nameDirty || m_commands.stateId() != m_savedState;
}

bool EditorContext::restore(const std::string& documentText, std::string* outError)
{
    scene::DocumentReadOptions opts;
    opts.registry = &m_registry;
    scene::SceneDocument doc;
    if (!scene::readSceneDocument(documentText, doc, opts, outError)) {
        return false;
    }
    clearEditScene();
    if (!instantiateInto(doc, outError)) {
        return false;
    }
    m_kind = doc.kind;
    m_name = doc.name;
    refreshNextId();
    ++m_worldRevision;
    pruneSelection();
    return true;
}

// ===========================================================================
// World queries
// ===========================================================================

Scene& EditorContext::activeScene() noexcept
{
    return m_playScene ? *m_playScene : *m_scene;
}

const Scene& EditorContext::activeScene() const noexcept
{
    return m_playScene ? *m_playScene : *m_scene;
}

Entity EditorContext::findEntity(const IdPath& path) const
{
    if (path.empty()) {
        return Entity{};
    }
    const ECSManager& ecs = activeScene().ecs();
    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        if (!e.isValid() || ecs.hasComponent<TransientComponent>(e)) {
            continue;
        }
        if (const SceneEntityId* id = ecs.tryGetComponent<SceneEntityId>(e)) {
            if (id->path == path) {
                return e;
            }
        }
    }
    return Entity{};
}

bool EditorContext::pathOf(Entity entity, IdPath& outPath) const
{
    const ECSManager& ecs = activeScene().ecs();
    if (!ecs.isAlive(entity)) {
        return false;
    }
    const SceneEntityId* id = ecs.tryGetComponent<SceneEntityId>(entity);
    if (id == nullptr || ecs.hasComponent<TransientComponent>(entity)) {
        return false;
    }
    outPath = id->path;
    return true;
}

std::vector<IdPath> EditorContext::rootEntities() const
{
    const ECSManager& ecs = activeScene().ecs();
    std::vector<IdPath> out;
    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        IdPath p;
        if (!e.isValid() || !pathOf(e, p)) {
            continue;
        }
        const Hierarchy* h = ecs.tryGetComponent<Hierarchy>(e);
        if (h == nullptr || h->parent == kInvalidEntityIndex) {
            out.push_back(std::move(p));
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<IdPath> EditorContext::childrenOf(const IdPath& path) const
{
    std::vector<IdPath> out;
    const Entity e = findEntity(path);
    if (!e.isValid()) {
        return out;
    }
    const ECSManager& ecs = activeScene().ecs();
    if (const Hierarchy* h = ecs.tryGetComponent<Hierarchy>(e)) {
        for (const EntityIndex c : h->children) {
            IdPath p;
            if (pathOf(ecs.findEntity(c), p)) {
                out.push_back(std::move(p));
            }
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string EditorContext::displayName(const IdPath& path) const
{
    const Entity e = findEntity(path);
    if (const Name* n = e.isValid() ? activeScene().ecs().tryGetComponent<Name>(e) : nullptr) {
        if (!n->value.empty()) {
            return n->value;
        }
    }
    return "Entity " + scene::idPathToString(path);
}

// ===========================================================================
// Selection
// ===========================================================================

std::optional<IdPath> EditorContext::primarySelection() const
{
    if (m_selection.empty()) {
        return std::nullopt;
    }
    return m_selection.back();
}

void EditorContext::select(const IdPath& path, bool additive)
{
    if (!additive) {
        m_selection.clear();
    }
    deselect(path);
    m_selection.push_back(path);
}

void EditorContext::deselect(const IdPath& path)
{
    m_selection.erase(std::remove(m_selection.begin(), m_selection.end(), path), m_selection.end());
}

void EditorContext::clearSelection()
{
    m_selection.clear();
}

bool EditorContext::isSelected(const IdPath& path) const
{
    return std::find(m_selection.begin(), m_selection.end(), path) != m_selection.end();
}

// ===========================================================================
// Edits
// ===========================================================================

bool EditorContext::runStructural(const std::string& name, SnapshotCommand::Operation op,
                                  std::string* outError)
{
    if (isPlaying()) {
        setError(outError, "structural edits are disabled while playing; stop first");
        return false;
    }
    return m_commands.execute(std::make_unique<SnapshotCommand>(name, std::move(op)), *this,
                              outError);
}

bool EditorContext::createEntity(const std::string& name, const IdPath& parent,
                                 const std::vector<std::string>& components, IdPath* outPath,
                                 std::string* outError)
{
    for (const std::string& c : components) {
        const scene::ComponentTypeInfo* info = m_registry.find(c);
        if (info == nullptr || !info->serializable) {
            setError(outError, "unknown component '" + c + "'");
            return false;
        }
    }
    const std::string label = name.empty() ? "Entity" : name;
    IdPath created;
    const bool ok = runStructural(
        "Create " + label,
        [&, label](EditorContext& ctx, std::string* err) {
            Entity parentEntity{};
            if (!parent.empty()) {
                parentEntity = ctx.findEntity(parent);
                if (!parentEntity.isValid()) {
                    setError(err, "parent " + scene::idPathToString(parent) + " does not exist");
                    return false;
                }
            }
            const std::uint64_t id = ctx.m_nextId++;
            Scene& s = *ctx.m_scene;
            const Entity e = s.createEntity(label);
            s.ecs().addComponent<SceneEntityId>(e, SceneEntityId{{id}});
            for (const std::string& c : components) {
                if (!ctx.m_registry.find(c)->has(s.ecs(), e)) {
                    ctx.m_registry.find(c)->add(s.ecs(), e);
                }
            }
            if (parentEntity.isValid()) {
                s.setParent(e, parentEntity);
            }
            created = {id};
            return true;
        },
        outError);
    if (ok) {
        select(created);
        if (outPath != nullptr) {
            *outPath = created;
        }
    }
    return ok;
}

bool EditorContext::deleteEntities(const std::vector<IdPath>& paths, std::string* outError)
{
    if (paths.empty()) {
        return true;
    }
    for (const IdPath& p : paths) {
        if (!findEntity(p).isValid()) {
            setError(outError, "entity " + scene::idPathToString(p) + " does not exist");
            return false;
        }
    }
    const bool ok = runStructural(
        paths.size() == 1u ? "Delete " + displayName(paths.front())
                           : "Delete " + std::to_string(paths.size()) + " entities",
        [paths](EditorContext& ctx, std::string*) {
            for (const IdPath& p : paths) {
                const Entity e = ctx.findEntity(p);
                if (e.isValid()) {
                    scene::destroyEntityTree(*ctx.m_scene, e);
                }
            }
            return true;
        },
        outError);
    if (ok) {
        pruneSelection();
    }
    return ok;
}

bool EditorContext::duplicateEntities(const std::vector<IdPath>& paths,
                                      std::vector<IdPath>* outCopies, std::string* outError)
{
    for (const IdPath& p : paths) {
        if (p.size() != 1u) {
            setError(outError, "only top-level document entities and prefab instances can be "
                               "duplicated (select the instance root)");
            return false;
        }
    }
    std::vector<IdPath> copies;
    const bool ok = runStructural(
        "Duplicate",
        [&](EditorContext& ctx, std::string* err) {
            scene::SceneDocument doc;
            if (!ctx.captureDocument(doc, err)) {
                return false;
            }
            for (const IdPath& p : paths) {
                const scene::EntityRecord* root = doc.findEntity(p.front());
                if (root == nullptr) {
                    setError(err, "entity " + scene::idPathToString(p) + " not in document");
                    return false;
                }
                const auto records = subtreeRecords(doc, p.front());
                scene::SceneDocument frag =
                    remapFragment(records, p.front(), [&ctx] { return ctx.m_nextId++; }, {});
                // Instantiate without the external parent, then attach. The
                // records are in id order, so the root is not always first:
                // parenting an older entity under a newer one puts the child
                // ahead of it. Take the copy made from the selected root.
                const auto rootRecord =
                    std::find_if(records.begin(), records.end(),
                                 [&p](const scene::EntityRecord* r) { return r->id == p.front(); });
                const std::uint64_t newRoot =
                    frag.entities[static_cast<std::size_t>(rootRecord - records.begin())].id;
                if (!ctx.instantiateInto(frag, err)) {
                    return false;
                }
                if (!root->parent.empty()) {
                    ctx.m_scene->setParent(ctx.findEntity({newRoot}), ctx.findEntity(root->parent));
                }
                copies.push_back({newRoot});
            }
            return true;
        },
        outError);
    if (ok) {
        m_selection = copies;
        if (outCopies != nullptr) {
            *outCopies = copies;
        }
    }
    return ok;
}

bool EditorContext::renameEntity(const IdPath& path, const std::string& name, std::string* outError)
{
    const Entity e = findEntity(path);
    if (!e.isValid()) {
        setError(outError, "entity " + scene::idPathToString(path) + " does not exist");
        return false;
    }
    if (activeScene().ecs().hasComponent<Name>(e)) {
        return setProperty(path, "Name", "value", scene::PropertyValue(name), outError);
    }
    return runStructural(
        "Rename",
        [path, name](EditorContext& ctx, std::string*) {
            ctx.m_scene->ecs().addComponent<Name>(ctx.findEntity(path), Name{name});
            return true;
        },
        outError);
}

bool EditorContext::reparentEntity(const IdPath& child, const IdPath& parent,
                                   bool keepWorldTransform, std::string* outError)
{
    const Entity c = findEntity(child);
    if (!c.isValid()) {
        setError(outError, "entity " + scene::idPathToString(child) + " does not exist");
        return false;
    }
    if (child.size() != 1u) {
        setError(outError, "entities inside a prefab instance cannot be reparented; reparent the "
                           "instance root or unpack the prefab");
        return false;
    }
    Entity p{};
    if (!parent.empty()) {
        p = findEntity(parent);
        if (!p.isValid()) {
            setError(outError, "parent " + scene::idPathToString(parent) + " does not exist");
            return false;
        }
        if (isAncestorPath(*m_scene, c, p)) {
            setError(outError, "cannot parent an entity under itself or its descendants");
            return false;
        }
    }
    return runStructural(
        "Reparent " + displayName(child),
        [child, parent, keepWorldTransform](EditorContext& ctx, std::string* err) {
            Scene& s = *ctx.m_scene;
            const Entity ce = ctx.findEntity(child);
            const Entity pe = parent.empty() ? Entity{} : ctx.findEntity(parent);
            const WorldTrs before = worldTrs(s, ce);
            if (!s.setParent(ce, pe)) {
                setError(err, "reparent rejected (cycle)");
                return false;
            }
            if (keepWorldTransform) {
                WorldTrs parentWorld;
                if (pe.isValid()) {
                    parentWorld = worldTrs(s, pe);
                }
                const glm::quat invRot = glm::inverse(parentWorld.rotation);
                const glm::vec3 safeScale =
                    glm::max(glm::abs(parentWorld.scale), glm::vec3(1e-8f)) *
                    glm::sign(parentWorld.scale + glm::vec3(1e-30f));
                const glm::dvec3 rel = before.position - parentWorld.position;
                const glm::vec3 local = (invRot * glm::vec3(rel)) / safeScale;
                Transform* t = s.transform(ce);
                t->setPosition(glm::dvec3(local));
                t->setRotation(glm::normalize(invRot * before.rotation));
                t->setScale(before.scale / safeScale);
            }
            return true;
        },
        outError);
}

bool EditorContext::addComponent(const IdPath& path, const std::string& type, std::string* outError)
{
    const scene::ComponentTypeInfo* info = m_registry.find(type);
    if (info == nullptr || !info->serializable) {
        setError(outError, "unknown component '" + type + "'");
        return false;
    }
    const Entity e = findEntity(path);
    if (!e.isValid()) {
        setError(outError, "entity " + scene::idPathToString(path) + " does not exist");
        return false;
    }
    if (info->has(activeScene().ecs(), e)) {
        setError(outError, "entity already has a " + type + " component");
        return false;
    }
    return runStructural(
        "Add " + type,
        [path, info](EditorContext& ctx, std::string*) {
            info->add(ctx.m_scene->ecs(), ctx.findEntity(path));
            return true;
        },
        outError);
}

bool EditorContext::removeComponent(const IdPath& path, const std::string& type,
                                    std::string* outError)
{
    const scene::ComponentTypeInfo* info = m_registry.find(type);
    if (info == nullptr) {
        setError(outError, "unknown component '" + type + "'");
        return false;
    }
    if (!info->removable) {
        setError(outError, type + " cannot be removed");
        return false;
    }
    const Entity e = findEntity(path);
    if (!e.isValid() || !info->has(activeScene().ecs(), e)) {
        setError(outError, "entity has no " + type + " component");
        return false;
    }
    return runStructural(
        "Remove " + type,
        [path, info](EditorContext& ctx, std::string*) {
            info->remove(ctx.m_scene->ecs(), ctx.findEntity(path));
            return true;
        },
        outError);
}

bool EditorContext::assignProperty(const IdPath& path, const std::string& component,
                                   std::size_t propertyIndex, const scene::PropertyValue& value,
                                   std::string* outError)
{
    const scene::ComponentTypeInfo* info = m_registry.find(component);
    if (info == nullptr || propertyIndex >= info->properties.size()) {
        setError(outError, "unknown property on '" + component + "'");
        return false;
    }
    const Entity e = findEntity(path);
    void* c = e.isValid() ? info->get(activeScene().ecs(), e) : nullptr;
    if (c == nullptr) {
        setError(outError, "entity " + scene::idPathToString(path) + " has no " + component);
        return false;
    }
    const scene::PropertyInfo& p = info->properties[propertyIndex];
    if (!scene::valueMatchesType(p.type, value)) {
        setError(outError, component + "." + p.name + ": value has the wrong type");
        return false;
    }
    p.set(c, value);
    return true;
}

bool EditorContext::getProperty(const IdPath& path, const std::string& component,
                                const std::string& property, scene::PropertyValue& outValue,
                                std::string* outError) const
{
    const scene::ComponentTypeInfo* info = m_registry.find(component);
    const scene::PropertyInfo* p = info != nullptr ? info->findProperty(property) : nullptr;
    if (p == nullptr) {
        setError(outError, "unknown property " + component + "." + property);
        return false;
    }
    const Entity e = findEntity(path);
    const void* c = e.isValid() ? info->getConst(activeScene().ecs(), e) : nullptr;
    if (c == nullptr) {
        setError(outError, "entity " + scene::idPathToString(path) + " has no " + component);
        return false;
    }
    outValue = p->get(c);
    return true;
}

bool EditorContext::setProperty(const IdPath& path, const std::string& component,
                                const std::string& property, const scene::PropertyValue& value,
                                std::string* outError, std::uint64_t mergeKey)
{
    const scene::ComponentTypeInfo* info = m_registry.find(component);
    const std::size_t idx =
        info != nullptr ? info->propertyIndex(property) : static_cast<std::size_t>(-1);
    if (info == nullptr || idx == static_cast<std::size_t>(-1)) {
        setError(outError, "unknown property " + component + "." + property);
        return false;
    }
    if (info->properties[idx].meta.readOnly) {
        setError(outError, component + "." + property + " is read-only");
        return false;
    }
    scene::PropertyValue before;
    if (!getProperty(path, component, property, before, outError)) {
        return false;
    }
    if (scene::valuesEqual(before, value)) {
        return true;
    }
    if (!scene::valueMatchesType(info->properties[idx].type, value)) {
        setError(outError, component + "." + property + ": value has the wrong type");
        return false;
    }
    if (isPlaying()) {
        return assignProperty(path, component, idx, value, outError); // not undoable
    }
    return m_commands.execute(
        std::make_unique<SetPropertyCommand>(path, component, idx, before, value, mergeKey), *this,
        outError);
}

bool EditorContext::setPropertyJson(const IdPath& path, const std::string& component,
                                    const std::string& property, const json::Value& value,
                                    std::string* outError)
{
    const scene::ComponentTypeInfo* info = m_registry.find(component);
    const scene::PropertyInfo* p = info != nullptr ? info->findProperty(property) : nullptr;
    if (p == nullptr) {
        setError(outError, "unknown property " + component + "." + property);
        return false;
    }
    scene::PropertyValue v;
    if (!scene::propertyFromJson(*p, value, v, outError)) {
        return false;
    }
    return setProperty(path, component, property, v, outError);
}

bool EditorContext::setTransform(const IdPath& path, const glm::dvec3& position,
                                 const glm::quat& rotation, const glm::vec3& scale,
                                 std::uint64_t mergeKey, std::string* outError)
{
    const scene::ComponentTypeInfo* info = m_registry.find("Transform");
    const Entity e = findEntity(path);
    const auto* t = e.isValid() ? activeScene().ecs().tryGetComponent<Transform>(e) : nullptr;
    if (t == nullptr) {
        setError(outError, "entity has no Transform");
        return false;
    }
    if (isPlaying()) {
        Transform* mt = activeScene().transform(e);
        mt->setPosition(position);
        mt->setRotation(rotation);
        mt->setScale(scale);
        return true;
    }
    std::vector<std::unique_ptr<Command>> children;
    const scene::PropertyValue values[3] = {position, glm::normalize(rotation), scale};
    for (std::size_t i = 0; i < 3u; ++i) {
        const scene::PropertyValue before = info->properties[i].get(t);
        children.push_back(std::make_unique<SetPropertyCommand>(path, "Transform", i, before,
                                                                values[i], mergeKey));
    }
    return m_commands.execute(std::make_unique<CompoundCommand>("Transform " + displayName(path),
                                                                std::move(children), mergeKey),
                              *this, outError);
}

bool EditorContext::revertProperty(const IdPath& path, const std::string& component,
                                   const std::string& property, std::string* outError)
{
    const scene::ComponentTypeInfo* info = m_registry.find(component);
    const std::size_t idx =
        info != nullptr ? info->propertyIndex(property) : static_cast<std::size_t>(-1);
    if (info == nullptr || idx == static_cast<std::size_t>(-1)) {
        setError(outError, "unknown property " + component + "." + property);
        return false;
    }
    scene::PropertyValue prefabValue;
    if (!m_serializer->prefabValue(activeScene(), findEntity(path), *info, idx, prefabValue)) {
        setError(outError, "the property is not part of a prefab instance");
        return false;
    }
    return setProperty(path, component, property, prefabValue, outError);
}

namespace
{
// Every prefab GUID reachable from `prefab` through nested instances.
void collectPrefabClosure(scene::IPrefabSource& source, const assets::AssetGuid& prefab,
                          std::set<assets::AssetGuid>& out, std::size_t depth)
{
    if (depth > 32u || !out.insert(prefab).second) {
        return;
    }
    const auto doc = source.loadPrefab(prefab, nullptr);
    if (!doc) {
        return;
    }
    for (const scene::EntityRecord& r : doc->entities) {
        if (r.isPrefabInstance()) {
            collectPrefabClosure(source, r.prefab, out, depth + 1u);
        }
    }
}
} // namespace

bool EditorContext::instantiatePrefab(const assets::AssetGuid& prefab, const IdPath& parent,
                                      const glm::dvec3& position, IdPath* outPath,
                                      std::string* outError)
{
    if (!m_prefabs) {
        setError(outError, "open a project first");
        return false;
    }
    const assets::AssetRecord* rec = m_db->findByGuid(prefab);
    if (rec == nullptr || rec->meta.assetType != assets::AssetType::Prefab) {
        setError(outError, prefab.toString() + " is not a prefab asset");
        return false;
    }
    // Editing a prefab: refuse instances that would make it contain itself.
    if (m_kind == scene::DocumentKind::Prefab && !m_path.empty()) {
        std::error_code ec;
        const auto rel = std::filesystem::relative(m_path, m_config.projectRoot, ec);
        if (const assets::AssetRecord* self = m_db->findByPath(rel.generic_string())) {
            std::set<assets::AssetGuid> closure;
            collectPrefabClosure(*m_prefabs, prefab, closure, 0);
            if (closure.count(self->guid) != 0u) {
                setError(outError, "instancing " + rec->logicalPath +
                                       " here would make this prefab contain itself");
                return false;
            }
        }
    }
    IdPath created;
    const bool ok = runStructural(
        "Instantiate " + rec->logicalPath,
        [&](EditorContext& ctx, std::string* err) {
            Entity parentEntity{};
            if (!parent.empty()) {
                parentEntity = ctx.findEntity(parent);
                if (!parentEntity.isValid()) {
                    setError(err, "parent does not exist");
                    return false;
                }
            }
            scene::SceneDocument frag;
            scene::EntityRecord inst;
            inst.id = ctx.m_nextId++;
            inst.prefab = prefab;
            frag.entities.push_back(inst);
            if (!ctx.instantiateInto(frag, err)) {
                return false;
            }
            const Entity root = ctx.findEntity({inst.id});
            ctx.m_scene->transform(root)->setPosition(position);
            if (parentEntity.isValid()) {
                ctx.m_scene->setParent(root, parentEntity);
            }
            created = {inst.id};
            return true;
        },
        outError);
    if (ok) {
        select(created);
        if (outPath != nullptr) {
            *outPath = created;
        }
    }
    return ok;
}

bool EditorContext::placeAsset(const assets::AssetGuid& asset, const glm::dvec3& position,
                               IdPath* outPath, std::string* outError)
{
    const assets::AssetRecord* rec = m_db ? m_db->findByGuid(asset) : nullptr;
    if (rec == nullptr) {
        setError(outError, "asset " + asset.toString() + " is not in the project");
        return false;
    }
    if (rec->meta.assetType == assets::AssetType::Prefab) {
        return instantiatePrefab(asset, {}, position, outPath, outError);
    }
    if (rec->meta.assetType != assets::AssetType::Scene &&
        rec->meta.assetType != assets::AssetType::Mesh) {
        setError(outError, rec->logicalPath + " (" +
                               std::string(assets::assetTypeToString(rec->meta.assetType)) +
                               ") cannot be placed; place a prefab, model or mesh");
        return false;
    }
    const std::string name = std::filesystem::path(rec->logicalPath).stem().string();
    const bool isModel = rec->meta.assetType == assets::AssetType::Scene;
    IdPath created;
    const bool ok = runStructural(
        "Place " + rec->logicalPath,
        [&](EditorContext& ctx, std::string*) {
            const std::uint64_t id = ctx.m_nextId++;
            Scene& s = *ctx.m_scene;
            const Entity e = s.createEntity(name);
            s.ecs().addComponent<SceneEntityId>(e, SceneEntityId{{id}});
            s.transform(e)->setPosition(position);
            if (isModel) {
                ModelComponent mc;
                mc.model = asset;
                s.ecs().addComponent<ModelComponent>(e, mc);
            } else {
                MeshRendererComponent mr;
                mr.mesh = asset;
                s.ecs().addComponent<MeshRendererComponent>(e, mr);
            }
            created = {id};
            return true;
        },
        outError);
    if (ok) {
        select(created);
        if (outPath != nullptr) {
            *outPath = created;
        }
    }
    return ok;
}

bool EditorContext::createPrefabFromEntity(const IdPath& path, const std::string& prefabLogicalPath,
                                           IdPath* outInstance, std::string* outError)
{
    if (!m_db) {
        setError(outError, "open a project first");
        return false;
    }
    if (path.size() != 1u || !findEntity(path).isValid()) {
        setError(outError, "select a top-level entity (or prefab instance root) to make a prefab");
        return false;
    }
    if (!prefabLogicalPath.ends_with(".prefab")) {
        setError(outError, "prefab files must end with .prefab");
        return false;
    }
    if (m_db->findByPath(prefabLogicalPath) != nullptr) {
        setError(outError, prefabLogicalPath + " already exists");
        return false;
    }
    IdPath created;
    const bool ok = runStructural(
        "Create prefab " + prefabLogicalPath,
        [&](EditorContext& ctx, std::string* err) {
            scene::SceneDocument doc;
            if (!ctx.captureDocument(doc, err)) {
                return false;
            }
            const scene::EntityRecord* root = doc.findEntity(path.front());
            const IdPath originalParent = root->parent;
            const auto records = subtreeRecords(doc, path.front());
            std::uint64_t local = 1;
            scene::SceneDocument prefab =
                remapFragment(records, path.front(), [&local] { return local++; }, {});
            prefab.kind = scene::DocumentKind::Prefab;
            prefab.name = std::filesystem::path(prefabLogicalPath).stem().string();
            if (!scene::saveSceneDocumentFile(ctx.m_config.projectRoot / prefabLogicalPath, prefab,
                                              &ctx.m_registry, err) ||
                !ctx.rescan(err)) {
                return false;
            }
            const assets::AssetRecord* rec = ctx.m_db->findByPath(prefabLogicalPath);
            if (rec == nullptr) {
                setError(err, "the new prefab was not picked up by the asset database");
                return false;
            }
            // Replace the subtree with an instance that keeps the root's id.
            scene::destroyEntityTree(*ctx.m_scene, ctx.findEntity(path));
            scene::SceneDocument frag;
            scene::EntityRecord inst;
            inst.id = path.front();
            inst.prefab = rec->guid;
            frag.entities.push_back(inst);
            if (!ctx.instantiateInto(frag, err)) {
                return false;
            }
            if (!originalParent.empty()) {
                ctx.m_scene->setParent(ctx.findEntity(path), ctx.findEntity(originalParent));
            }
            created = path;
            return true;
        },
        outError);
    if (ok) {
        select(created);
        if (outInstance != nullptr) {
            *outInstance = created;
        }
    }
    return ok;
}

bool EditorContext::undo(std::string* outError)
{
    if (isPlaying()) {
        setError(outError, "undo is disabled while playing");
        return false;
    }
    return m_commands.undo(*this, outError);
}

bool EditorContext::redo(std::string* outError)
{
    if (isPlaying()) {
        setError(outError, "redo is disabled while playing");
        return false;
    }
    return m_commands.redo(*this, outError);
}

// ===========================================================================
// Override queries
// ===========================================================================

bool EditorContext::isPrefabOwned(const IdPath& path) const
{
    Entity root{};
    IdPath local;
    return m_serializer->prefabOwnership(activeScene(), findEntity(path), root, local);
}

bool EditorContext::isPrefabInstanceRoot(const IdPath& path) const
{
    const Entity e = findEntity(path);
    return path.size() == 1u && e.isValid() &&
           activeScene().ecs().hasComponent<PrefabInstanceComponent>(e);
}

PropertyState EditorContext::propertyState(const IdPath& path,
                                           const scene::ComponentTypeInfo& component,
                                           std::size_t propertyIndex) const
{
    const Entity e = findEntity(path);
    if (!e.isValid() || !isPrefabOwned(path)) {
        return PropertyState::Plain;
    }
    scene::PropertyValue prefabValue;
    if (!m_serializer->prefabValue(activeScene(), e, component, propertyIndex, prefabValue)) {
        return PropertyState::Added;
    }
    const void* c = component.getConst(activeScene().ecs(), e);
    if (c == nullptr) {
        return PropertyState::Plain;
    }
    return scene::valuesEqual(component.properties[propertyIndex].get(c), prefabValue)
               ? PropertyState::PrefabDefault
               : PropertyState::Overridden;
}

// ===========================================================================
// Play-in-editor
// ===========================================================================

bool EditorContext::beginPlay(std::string* outError)
{
    if (isPlaying()) {
        return true;
    }
    scene::SceneDocument doc;
    if (!captureDocument(doc, outError)) {
        return false;
    }
    auto ecs = std::make_unique<ECSManager>();
    auto playScene = std::make_unique<Scene>(*ecs);
    const scene::InstantiateResult r = m_serializer->instantiate(doc, *playScene);
    if (!r.ok) {
        setError(outError, r.error);
        return false;
    }
    playScene->camera() = m_scene->camera();
    // A primary Camera entity drives the play view.
    for (std::size_t slot = 0; slot < ecs->capacity(); ++slot) {
        const Entity e = ecs->findEntity(static_cast<EntityIndex>(slot));
        const auto* cam = e.isValid() ? ecs->tryGetComponent<CameraComponent>(e) : nullptr;
        if (cam != nullptr && cam->primary) {
            playScene->updateTransforms();
            const WorldTrs w = worldTrs(*playScene, e);
            Camera& c = playScene->camera();
            c.setPosition(w.position);
            c.setTarget(w.position + glm::dvec3(w.rotation * glm::vec3(0.0f, 0.0f, -1.0f)));
            c.fovRadians = glm::radians(cam->fovDegrees);
            c.nearPlane = cam->nearPlane;
            c.farPlane = cam->farPlane;
            break;
        }
    }
    m_playEcs = std::move(ecs);
    m_playScene = std::move(playScene);
    m_playTime = 0.0;
    ++m_worldRevision;
    return true;
}

void EditorContext::endPlay()
{
    if (!isPlaying()) {
        return;
    }
    m_playScene.reset();
    m_playEcs.reset();
    m_playTime = 0.0;
    ++m_worldRevision;
    pruneSelection();
}

void EditorContext::tick(double deltaSeconds)
{
    if (!m_playScene) {
        return;
    }
    scene::stepBuiltinBehaviours(*m_playScene, deltaSeconds);
    m_playTime += deltaSeconds;
}

} // namespace ge::editor
