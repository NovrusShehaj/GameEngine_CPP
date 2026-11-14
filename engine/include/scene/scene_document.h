// engine/include/scene/scene_document.h
// Scene and prefab documents (M4-04): the source format the editor saves and the
// cooker reads.
//
// Format history
//   v1  M4-02 declarative `.scene` text ("key = value" lines with [node] and
//       [light] sections). Read-only now; upgraded to v2 on load.
//   v2  M4-04 JSON entity/component documents with prefab instances and
//       overrides. This is what `writeSceneDocument` produces.
//
// Each component additionally carries its own schema version (`$version`), and
// the reflection registry upgrades component data and prefab overrides from older
// component versions on load (ComponentTypeInfo::upgrades).
//
// A document is canonical when entities are sorted by id, components by type
// name, and overrides by (target, component, property declaration order). The
// writer always emits canonical JSON, which is what makes "save, load, save"
// byte-identical.
#pragma once

#include "assets/asset_guid.h"
#include "core/json.h"
#include "scene/components.h"
#include "scene/reflection.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace ge::scene
{

inline constexpr std::uint32_t kLegacySceneDocumentFormatVersion = 1;
inline constexpr std::uint32_t kSceneDocumentFormatVersion = 2;
inline constexpr std::size_t kMaxDocumentEntities = 1u << 20u;
inline constexpr std::size_t kMaxIdPathLength = 32;

enum class DocumentKind : std::uint8_t { Level = 0, Prefab = 1 };

std::string_view documentKindFormatName(DocumentKind kind) noexcept; // "ge.level" / "ge.prefab"

struct ComponentData {
    std::string type;
    std::uint32_t version = 1;
    json::Value properties = json::Value::object();
};

// Override targets are paths local to the instanced prefab: `[e]` is the
// prefab's own entity e (including its root), `[J, e]` is entity e of the
// prefab instanced as J inside it.
struct PropertyOverride {
    IdPath target;
    std::string component;
    std::uint32_t componentVersion = 1;
    std::string property;
    json::Value value;
};

struct ComponentAddition {
    IdPath target;
    ComponentData component;
};

struct ComponentRemoval {
    IdPath target;
    std::string component;
};

struct EntityRecord {
    std::uint64_t id = 0;
    IdPath parent; // empty: document root; may address entities inside instances

    // Plain entity data.
    std::vector<ComponentData> components;

    // Prefab instance data (valid `prefab`).
    assets::AssetGuid prefab{};
    std::vector<PropertyOverride> overrides;
    std::vector<ComponentAddition> addedComponents;
    std::vector<ComponentRemoval> removedComponents;
    std::vector<IdPath> removedEntities;

    bool isPrefabInstance() const noexcept
    {
        return prefab.valid();
    }
    const ComponentData* findComponent(std::string_view type) const noexcept;
    ComponentData* findComponent(std::string_view type) noexcept;
};

struct SceneDocument {
    DocumentKind kind = DocumentKind::Level;
    std::string name;
    std::vector<EntityRecord> entities;

    const EntityRecord* findEntity(std::uint64_t id) const noexcept;
    std::uint64_t maxEntityId() const noexcept;
    // The single root of a prefab document (0 when not exactly one root).
    std::uint64_t rootId() const noexcept;
    // Every asset GUID the document references (prefabs and asset properties).
    std::vector<assets::AssetGuid> referencedAssets(const ComponentRegistry* registry) const;
};

struct DocumentLoadReport {
    std::uint32_t sourceFormatVersion = 0;
    bool formatUpgraded = false;
    std::size_t componentUpgrades = 0;
    std::size_t droppedOverrides = 0;
    std::vector<std::string> notes;
    std::vector<std::string> warnings;
};

// Resolves a textual reference from a legacy document (usually a path relative
// to the document) to an asset GUID. Returns nil when unresolved.
using AssetReferenceResolver = std::function<assets::AssetGuid(std::string_view reference)>;

struct DocumentReadOptions {
    const ComponentRegistry* registry = nullptr; // enables validation and upgrades
    AssetReferenceResolver resolveReference;     // legacy v1 path references
    bool allowUnknownComponents = false;
    json::ParseOptions json{};
};

// True when the text is a v1 declarative document rather than JSON.
bool isLegacySceneDocument(std::string_view text) noexcept;

// Reads any supported format version and upgrades it to the current one.
bool readSceneDocument(std::string_view text, SceneDocument& outDocument,
                       const DocumentReadOptions& options, std::string* outError = nullptr,
                       DocumentLoadReport* outReport = nullptr);

// Canonical v2 JSON.
std::string writeSceneDocument(const SceneDocument& document,
                               const ComponentRegistry* registry = nullptr);

// Sorts everything into canonical order (see file comment). With a registry,
// overrides order by property declaration index; without, by property name.
void canonicalizeSceneDocument(SceneDocument& document, const ComponentRegistry* registry);

// Structural checks: unique non-zero ids, valid paths, prefab documents have
// exactly one root and contain no plain parent cycles, known components.
bool validateSceneDocument(const SceneDocument& document, const ComponentRegistry* registry,
                           std::string* outError = nullptr);

bool loadSceneDocumentFile(const std::filesystem::path& path, SceneDocument& outDocument,
                           const DocumentReadOptions& options, std::string* outError = nullptr,
                           DocumentLoadReport* outReport = nullptr);
// Writes through a temporary file and renames it into place.
bool saveSceneDocumentFile(const std::filesystem::path& path, const SceneDocument& document,
                           const ComponentRegistry* registry, std::string* outError = nullptr);

json::Value idPathToJson(const IdPath& path);
bool idPathFromJson(const json::Value& value, IdPath& outPath);
std::string idPathToString(const IdPath& path); // "3/7/12"
bool idPathFromString(std::string_view text, IdPath& outPath);

} // namespace ge::scene
