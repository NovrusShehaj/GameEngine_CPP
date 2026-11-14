// tools/geeditor/include/editor/editor_context.h
// The editor model (M4-05): project, open document, live edit scene, selection,
// undoable edits, prefab override queries, and play-in-editor.
//
// Everything the editor UI does goes through this class, and so does the editor's
// script console. Tests drive the same API, so "a level built entirely in the
// editor" is exercised without depending on mouse coordinates.
//
// Entities are addressed by their document path (SceneEntityId), never by ECS
// handle, because undo and redo rebuild the scene from document snapshots.
#pragma once

#include "assets/asset_database.h"
#include "core/Scene.h"
#include "ecs/ECSManager.h"
#include "editor/commands.h"
#include "gecook/cooker.h"
#include "scene/components.h"
#include "scene/reflection.h"
#include "scene/scene_document.h"
#include "scene/scene_serializer.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace ge::editor
{

struct EditorConfig {
    std::filesystem::path projectRoot; // source assets (scanned by the AssetDatabase)
    std::filesystem::path cacheRoot;   // cook cache; default: <projectRoot>/.gecache
};

enum class PropertyState : std::uint8_t {
    Plain,         // entity is not part of a prefab instance
    PrefabDefault, // prefab-owned, equal to the prefab's value
    Overridden,    // prefab-owned, differs from the prefab
    Added,         // component added on the instance (not in the prefab)
};

class EditorContext
{
public:
    explicit EditorContext(EditorConfig config, const scene::ComponentRegistry& registry =
                                                    scene::defaultComponentRegistry());
    ~EditorContext();
    EditorContext(const EditorContext&) = delete;
    EditorContext& operator=(const EditorContext&) = delete;
    EditorContext(EditorContext&&) = delete;
    EditorContext& operator=(EditorContext&&) = delete;

    // --- Project ---------------------------------------------------------------
    bool openProject(std::string* outError = nullptr);
    bool rescan(std::string* outError = nullptr);
    // Incremental in-process gecook into cacheRoot, then a rescan.
    cook::CookSummary cook(bool force = false);
    const EditorConfig& config() const noexcept
    {
        return m_config;
    }
    const assets::AssetDatabase& database() const noexcept
    {
        return *m_db;
    }
    const scene::ComponentRegistry& registry() const noexcept
    {
        return m_registry;
    }
    const scene::SceneSerializer& serializer() const noexcept
    {
        return *m_serializer;
    }
    // Logical source path <-> GUID through the database.
    assets::AssetGuid resolveAsset(const std::string& pathOrGuid) const;

    // --- Document ----------------------------------------------------------------
    void newDocument(scene::DocumentKind kind, std::string name);
    bool openDocument(const std::filesystem::path& file, std::string* outError = nullptr);
    bool saveDocument(std::string* outError = nullptr);
    bool saveDocumentAs(const std::filesystem::path& file, std::string* outError = nullptr);
    // Canonical document text of the edit scene: exactly what Save writes.
    std::string documentText() const;
    bool captureDocument(scene::SceneDocument& out, std::string* outError = nullptr) const;
    scene::DocumentKind documentKind() const noexcept
    {
        return m_kind;
    }
    const std::string& documentName() const noexcept
    {
        return m_name;
    }
    void setDocumentName(std::string name);
    const std::filesystem::path& documentPath() const noexcept
    {
        return m_path;
    }
    bool isDirty() const noexcept;

    // --- World -------------------------------------------------------------------
    Scene& editScene() noexcept
    {
        return *m_scene;
    }
    const Scene& editScene() const noexcept
    {
        return *m_scene;
    }
    // The play scene while playing, otherwise the edit scene.
    Scene& activeScene() noexcept;
    const Scene& activeScene() const noexcept;
    Entity findEntity(const IdPath& path) const;
    bool pathOf(Entity entity, IdPath& outPath) const;
    std::uint64_t peekNextEntityId() const noexcept
    {
        return m_nextId;
    }
    // Bumped by every structural change, undo/redo restore, play start/stop.
    std::uint64_t worldRevision() const noexcept
    {
        return m_worldRevision;
    }
    // Top-level entities (no parent), ordered by path.
    std::vector<IdPath> rootEntities() const;
    std::vector<IdPath> childrenOf(const IdPath& path) const;
    std::string displayName(const IdPath& path) const;

    // --- Selection ---------------------------------------------------------------
    const std::vector<IdPath>& selection() const noexcept
    {
        return m_selection;
    }
    std::optional<IdPath> primarySelection() const;
    void select(const IdPath& path, bool additive = false);
    void deselect(const IdPath& path);
    void clearSelection();
    bool isSelected(const IdPath& path) const;

    // --- Undoable edits ----------------------------------------------------------
    bool createEntity(const std::string& name, const IdPath& parent,
                      const std::vector<std::string>& components, IdPath* outPath,
                      std::string* outError = nullptr);
    bool deleteEntities(const std::vector<IdPath>& paths, std::string* outError = nullptr);
    bool duplicateEntities(const std::vector<IdPath>& paths, std::vector<IdPath>* outCopies,
                           std::string* outError = nullptr);
    bool renameEntity(const IdPath& path, const std::string& name, std::string* outError = nullptr);
    // An empty parent makes the entity a root. Keeps the world transform when
    // `keepWorldTransform`. Entities inside prefab instances cannot be reparented
    // (overrides cannot express it), only their instance roots.
    bool reparentEntity(const IdPath& child, const IdPath& parent, bool keepWorldTransform,
                        std::string* outError = nullptr);
    bool addComponent(const IdPath& path, const std::string& type, std::string* outError = nullptr);
    bool removeComponent(const IdPath& path, const std::string& type,
                         std::string* outError = nullptr);
    // `mergeKey` != 0 merges consecutive edits with the same key into one undo
    // step (drags); 0 always creates a new step.
    bool setProperty(const IdPath& path, const std::string& component, const std::string& property,
                     const scene::PropertyValue& value, std::string* outError = nullptr,
                     std::uint64_t mergeKey = 0);
    bool setPropertyJson(const IdPath& path, const std::string& component,
                         const std::string& property, const json::Value& value,
                         std::string* outError = nullptr);
    bool getProperty(const IdPath& path, const std::string& component, const std::string& property,
                     scene::PropertyValue& outValue, std::string* outError = nullptr) const;
    // Sets position/rotation/scale in one step (gizmo).
    bool setTransform(const IdPath& path, const glm::dvec3& position, const glm::quat& rotation,
                      const glm::vec3& scale, std::uint64_t mergeKey,
                      std::string* outError = nullptr);
    // Restores the prefab's value of a prefab-owned property.
    bool revertProperty(const IdPath& path, const std::string& component,
                        const std::string& property, std::string* outError = nullptr);
    bool instantiatePrefab(const assets::AssetGuid& prefab, const IdPath& parent,
                           const glm::dvec3& position, IdPath* outPath,
                           std::string* outError = nullptr);
    // Places an asset at a world position: a prefab becomes an instance, a
    // model (glTF) an entity with Model, a mesh an entity with MeshRenderer.
    bool placeAsset(const assets::AssetGuid& asset, const glm::dvec3& position, IdPath* outPath,
                    std::string* outError = nullptr);
    // Writes the entity subtree as a new prefab asset at `prefabLogicalPath`
    // (relative to the project root), then replaces the subtree with an
    // instance of it. Undo restores the subtree; the prefab file stays.
    bool createPrefabFromEntity(const IdPath& path, const std::string& prefabLogicalPath,
                                IdPath* outInstance, std::string* outError = nullptr);

    CommandStack& commands() noexcept
    {
        return m_commands;
    }
    bool undo(std::string* outError = nullptr);
    bool redo(std::string* outError = nullptr);

    // --- Prefab override queries (inspector) -----------------------------------
    PropertyState propertyState(const IdPath& path, const scene::ComponentTypeInfo& component,
                                std::size_t propertyIndex) const;
    bool isPrefabOwned(const IdPath& path) const;
    bool isPrefabInstanceRoot(const IdPath& path) const;

    // --- Play-in-editor ----------------------------------------------------------
    // Snapshots the edit document into a separate play world and simulates it.
    // The edit scene is never touched while playing; Stop discards the play world.
    bool beginPlay(std::string* outError = nullptr);
    void endPlay();
    bool isPlaying() const noexcept
    {
        return m_playScene != nullptr;
    }
    void tick(double deltaSeconds);
    double playTime() const noexcept
    {
        return m_playTime;
    }

    // --- Internals used by commands ---------------------------------------------
    std::string snapshot() const
    {
        return documentText();
    }
    bool restore(const std::string& documentText, std::string* outError = nullptr);
    void markStructureChanged() noexcept
    {
        ++m_worldRevision;
    }
    // Direct property assignment without an undo record.
    bool assignProperty(const IdPath& path, const std::string& component, std::size_t propertyIndex,
                        const scene::PropertyValue& value, std::string* outError);

private:
    bool runStructural(const std::string& name, SnapshotCommand::Operation op,
                       std::string* outError);
    bool instantiateInto(const scene::SceneDocument& doc, std::string* outError);
    void clearEditScene();
    void refreshNextId();
    void pruneSelection();

    EditorConfig m_config;
    const scene::ComponentRegistry& m_registry;
    std::unique_ptr<assets::AssetDatabase> m_db;
    std::unique_ptr<scene::DatabasePrefabSource> m_prefabs;
    std::unique_ptr<scene::SceneSerializer> m_serializer;

    std::unique_ptr<ECSManager> m_ecs;
    std::unique_ptr<Scene> m_scene;
    std::unique_ptr<ECSManager> m_playEcs;
    std::unique_ptr<Scene> m_playScene;
    double m_playTime = 0.0;

    scene::DocumentKind m_kind = scene::DocumentKind::Level;
    std::string m_name = "Untitled";
    std::filesystem::path m_path;

    std::vector<IdPath> m_selection;
    CommandStack m_commands;
    std::uint64_t m_savedState = 0;
    bool m_nameDirty = false;
    std::uint64_t m_nextId = 1;
    std::uint64_t m_worldRevision = 1;
};

} // namespace ge::editor
