// engine/include/gameplay/save_system.h
// Save system: versioned snapshots of reflected state (M5-09).
//
// A save is a snapshot of the live world, not a replay of how it got there. It
// contains:
//  - the save format version and the engine version that wrote it;
//  - every entity's identity, hierarchy and reflected component data;
//  - the game state a level document does not hold (health, ammo, score, which
//    pickups are taken, which AI agents are dead).
//
// The format is versioned twice. The *save* version covers the container layout
// (how entities and components are listed); each *component* carries its own
// version, and the reflection registry's upgrade chain migrates component data
// from an older version. That split is what lets a component's schema change
// without invalidating every save, and it is the same mechanism M4-04 uses for
// level documents.
//
// Loading is deliberately strict: an unknown save version is refused rather than
// guessed at, and a component that cannot be upgraded fails the load with the
// entity and component named, because a half-loaded save is worse than a refusal.
#pragma once

#include "core/Scene.h"
#include "gameplay/gameplay_types.h"
#include "scene/components.h"
#include "scene/reflection.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ge::gameplay
{

// The container format version. Bump when the layout changes; a reader that
// does not know a version refuses it.
inline constexpr std::uint32_t kSaveFormatVersion = 1;
// The oldest version this build can still read.
inline constexpr std::uint32_t kMinSupportedSaveVersion = 1;

// One entity in a save.
struct SavedEntity {
    // The entity's index in the source scene, used to rebuild hierarchy links.
    std::uint32_t sourceIndex = 0;
    std::string name;
    // The parent's source index, or kInvalidEntityIndex for a root.
    std::uint32_t parentIndex = kInvalidEntityIndex;
    // Reflected component data, keyed by component type name.
    struct SavedComponent {
        std::string type;
        std::uint32_t version = 1;
        json::Value properties = json::Value::object();
    };
    std::vector<SavedComponent> components;
};

// Gameplay state a level document does not carry.
struct SavedGameplayState {
    GameState gameState = GameState::Playing;
    std::int32_t score = 0;
    std::int32_t kills = 0;
    std::int32_t deaths = 0;
    // The player's entity source index, or kInvalidEntityIndex.
    std::uint32_t playerIndex = kInvalidEntityIndex;
    // The player's look angles.
    float playerYaw = 0.0f;
    float playerPitch = 0.0f;
    // The player's weapons, by name and ammo.
    struct SavedWeapon {
        std::string name;
        std::int32_t ammoInMagazine = 0;
        std::int32_t ammoReserve = 0;
    };
    std::vector<SavedWeapon> weapons;
    std::int32_t activeWeapon = 0;
    // Pickups that have been taken, by index, and their respawn timers.
    std::vector<std::uint32_t> collectedPickups;
    // AI agents that are dead, by entity source index.
    std::vector<std::uint32_t> deadAgents;
    // Seconds of play time, for a save-slot UI.
    float playTimeSeconds = 0.0f;
};

// A complete save.
struct SaveGame {
    std::uint32_t formatVersion = kSaveFormatVersion;
    // The engine version that wrote the save, for diagnostics.
    std::string engineVersion;
    // A human-readable label (a level name or a slot description).
    std::string label;
    // Wall-clock time the save was written, in seconds since the Unix epoch.
    std::int64_t timestamp = 0;
    std::vector<SavedEntity> entities;
    SavedGameplayState gameplay;

    // Serializes to canonical JSON. Members are sorted, so saving the same world
    // twice produces identical bytes.
    std::string toJson() const;
    // Parses and validates. Returns false with a reason on a malformed or
    // unsupported save.
    static bool fromJson(std::string_view text, SaveGame& outSave, std::string* outError = nullptr);
};

// What a load did, for a save-slot UI and for tests.
struct LoadReport {
    std::uint32_t sourceVersion = 0;
    std::size_t entitiesLoaded = 0;
    std::size_t componentsLoaded = 0;
    std::size_t componentsSkipped = 0;
    std::size_t componentUpgrades = 0;
    std::vector<std::string> warnings;
    // Each saved entity's source index (SavedEntity::sourceIndex) and the
    // entity the load created for it. Runtime handles do not survive a load,
    // so anything saved by entity index is resolved through this.
    std::map<std::uint32_t, Entity> entitiesBySourceIndex;
};

// Captures a live scene into a save. `gameplay` supplies the state a level
// document does not hold.
SaveGame captureSave(const Scene& scene, const scene::ComponentRegistry& registry,
                     const SavedGameplayState& gameplay, std::string label = {});

// Restores a save into a scene. The scene is cleared first: a load replaces the
// world rather than merging into it. Returns false on a version or component
// failure, leaving the scene cleared rather than half-populated.
bool restoreSave(const SaveGame& save, Scene& scene, const scene::ComponentRegistry& registry,
                 LoadReport* outReport = nullptr, std::string* outError = nullptr);

// Writes a save through a temporary file and renames it into place, so a crash
// mid-write cannot leave a truncated save.
bool writeSaveFile(const std::filesystem::path& path, const SaveGame& save,
                   std::string* outError = nullptr);
bool readSaveFile(const std::filesystem::path& path, SaveGame& outSave,
                  std::string* outError = nullptr);

// A save slot manager: numbered slots with a label and a timestamp, which is
// what a "Load Game" menu lists.
class SaveSlots
{
public:
    explicit SaveSlots(std::filesystem::path directory);

    struct SlotInfo {
        std::uint32_t index = 0;
        std::string label;
        std::int64_t timestamp = 0;
        std::uint32_t formatVersion = 0;
        std::size_t entityCount = 0;
        float playTimeSeconds = 0.0f;
    };

    // Writes a save into a slot. Returns false on an I/O failure.
    bool write(std::uint32_t slot, const SaveGame& save, std::string* outError = nullptr);
    bool read(std::uint32_t slot, SaveGame& outSave, std::string* outError = nullptr) const;
    bool exists(std::uint32_t slot) const;
    bool erase(std::uint32_t slot);
    // Every slot that exists, sorted by index. A slot whose file is unreadable
    // is reported with formatVersion 0 rather than being hidden.
    std::vector<SlotInfo> list() const;
    std::filesystem::path pathFor(std::uint32_t slot) const;

    const std::filesystem::path& directory() const noexcept
    {
        return m_directory;
    }

private:
    std::filesystem::path m_directory;
};

} // namespace ge::gameplay
