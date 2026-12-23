// engine/src/gameplay/save_system.cpp
// Versioned reflected save snapshots (M5-09).
#include "gameplay/save_system.h"

#include "core/log.h"
#include "scene/components.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>

namespace ge::gameplay
{
namespace
{

json::Value entityToJson(const SavedEntity& entity)
{
    json::Value out = json::Value::object();
    out.set("index", json::Value::fromUInt(entity.sourceIndex));
    out.set("name", json::Value::string(entity.name));
    if (entity.parentIndex != kInvalidEntityIndex) {
        out.set("parent", json::Value::fromUInt(entity.parentIndex));
    }

    json::Value components = json::Value::array();
    for (const SavedEntity::SavedComponent& component : entity.components) {
        json::Value entry = json::Value::object();
        entry.set("type", json::Value::string(component.type));
        entry.set("version", json::Value::fromUInt(component.version));
        entry.set("properties", component.properties);
        components.push(std::move(entry));
    }
    out.set("components", std::move(components));
    return out;
}

bool entityFromJson(const json::Value& value, SavedEntity& outEntity, std::string* outError)
{
    if (!value.isObject()) {
        if (outError != nullptr) {
            *outError = "entity is not an object";
        }
        return false;
    }
    const json::Value* index = value.find("index");
    if (index == nullptr || !index->getUInt32(outEntity.sourceIndex)) {
        if (outError != nullptr) {
            *outError = "entity has no valid index";
        }
        return false;
    }
    if (const json::Value* name = value.find("name")) {
        outEntity.name = name->asString();
    }
    if (const json::Value* parent = value.find("parent")) {
        std::uint32_t parentIndex = kInvalidEntityIndex;
        if (parent->getUInt32(parentIndex)) {
            outEntity.parentIndex = parentIndex;
        }
    }
    if (const json::Value* components = value.find("components")) {
        if (!components->isArray()) {
            if (outError != nullptr) {
                *outError = "entity components is not an array";
            }
            return false;
        }
        for (const json::Value& entry : components->items()) {
            SavedEntity::SavedComponent component;
            const json::Value* type = entry.find("type");
            const json::Value* version = entry.find("version");
            const json::Value* properties = entry.find("properties");
            if (type == nullptr || version == nullptr || properties == nullptr) {
                if (outError != nullptr) {
                    *outError = "component is missing type, version or properties";
                }
                return false;
            }
            component.type = type->asString();
            if (!version->getUInt32(component.version)) {
                if (outError != nullptr) {
                    *outError = "component has an invalid version";
                }
                return false;
            }
            component.properties = *properties;
            outEntity.components.push_back(std::move(component));
        }
    }
    return true;
}

json::Value gameplayToJson(const SavedGameplayState& state)
{
    json::Value out = json::Value::object();
    out.set("gameState", json::Value::fromUInt(static_cast<std::uint32_t>(state.gameState)));
    out.set("score", json::Value::fromInt(state.score));
    out.set("kills", json::Value::fromInt(state.kills));
    out.set("deaths", json::Value::fromInt(state.deaths));
    if (state.playerIndex != kInvalidEntityIndex) {
        out.set("playerIndex", json::Value::fromUInt(state.playerIndex));
    }
    out.set("playerYaw", json::Value::fromFloat(state.playerYaw));
    out.set("playerPitch", json::Value::fromFloat(state.playerPitch));
    out.set("activeWeapon", json::Value::fromInt(state.activeWeapon));
    out.set("playTime", json::Value::fromFloat(state.playTimeSeconds));

    json::Value weapons = json::Value::array();
    for (const SavedGameplayState::SavedWeapon& weapon : state.weapons) {
        json::Value entry = json::Value::object();
        entry.set("name", json::Value::string(weapon.name));
        entry.set("magazine", json::Value::fromInt(weapon.ammoInMagazine));
        entry.set("reserve", json::Value::fromInt(weapon.ammoReserve));
        weapons.push(std::move(entry));
    }
    out.set("weapons", std::move(weapons));

    json::Value pickups = json::Value::array();
    for (const std::uint32_t index : state.collectedPickups) {
        pickups.push(json::Value::fromUInt(index));
    }
    out.set("collectedPickups", std::move(pickups));

    json::Value agents = json::Value::array();
    for (const std::uint32_t index : state.deadAgents) {
        agents.push(json::Value::fromUInt(index));
    }
    out.set("deadAgents", std::move(agents));
    return out;
}

bool gameplayFromJson(const json::Value& value, SavedGameplayState& outState)
{
    if (!value.isObject()) {
        return false;
    }
    std::uint32_t gameState = 0;
    if (const json::Value* entry = value.find("gameState")) {
        if (entry->getUInt32(gameState) &&
            gameState < static_cast<std::uint32_t>(GameState::Count)) {
            outState.gameState = static_cast<GameState>(gameState);
        }
    }
    if (const json::Value* entry = value.find("score")) {
        entry->getInt32(outState.score);
    }
    if (const json::Value* entry = value.find("kills")) {
        entry->getInt32(outState.kills);
    }
    if (const json::Value* entry = value.find("deaths")) {
        entry->getInt32(outState.deaths);
    }
    if (const json::Value* entry = value.find("playerIndex")) {
        std::uint32_t index = kInvalidEntityIndex;
        if (entry->getUInt32(index)) {
            outState.playerIndex = index;
        }
    }
    if (const json::Value* entry = value.find("playerYaw")) {
        entry->getFloat(outState.playerYaw);
    }
    if (const json::Value* entry = value.find("playerPitch")) {
        entry->getFloat(outState.playerPitch);
    }
    if (const json::Value* entry = value.find("activeWeapon")) {
        entry->getInt32(outState.activeWeapon);
    }
    if (const json::Value* entry = value.find("playTime")) {
        entry->getFloat(outState.playTimeSeconds);
    }
    if (const json::Value* weapons = value.find("weapons")) {
        for (const json::Value& item : weapons->items()) {
            SavedGameplayState::SavedWeapon weapon;
            if (const json::Value* name = item.find("name")) {
                weapon.name = name->asString();
            }
            if (const json::Value* magazine = item.find("magazine")) {
                magazine->getInt32(weapon.ammoInMagazine);
            }
            if (const json::Value* reserve = item.find("reserve")) {
                reserve->getInt32(weapon.ammoReserve);
            }
            outState.weapons.push_back(std::move(weapon));
        }
    }
    if (const json::Value* pickups = value.find("collectedPickups")) {
        for (const json::Value& item : pickups->items()) {
            std::uint32_t index = 0;
            if (item.getUInt32(index)) {
                outState.collectedPickups.push_back(index);
            }
        }
    }
    if (const json::Value* agents = value.find("deadAgents")) {
        for (const json::Value& item : agents->items()) {
            std::uint32_t index = 0;
            if (item.getUInt32(index)) {
                outState.deadAgents.push_back(index);
            }
        }
    }
    return true;
}

} // namespace

// ---------------------------------------------------------------------------
// SaveGame
// ---------------------------------------------------------------------------
std::string SaveGame::toJson() const
{
    json::Value root = json::Value::object();
    root.set("format", json::Value::string("ge.save"));
    root.set("version", json::Value::fromUInt(formatVersion));
    root.set("engineVersion", json::Value::string(engineVersion));
    root.set("label", json::Value::string(label));
    root.set("timestamp", json::Value::fromInt(timestamp));

    json::Value entityArray = json::Value::array();
    for (const SavedEntity& entity : this->entities) {
        entityArray.push(entityToJson(entity));
    }
    root.set("entities", std::move(entityArray));
    root.set("gameplay", gameplayToJson(gameplay));

    // Canonical: sorted members, so saving the same world twice is byte-equal.
    root.sortMembers(true);
    return json::write(root);
}

bool SaveGame::fromJson(std::string_view text, SaveGame& outSave, std::string* outError)
{
    json::Value root;
    if (!json::parse(text, root, outError)) {
        return false;
    }
    if (!root.isObject()) {
        if (outError != nullptr) {
            *outError = "save root is not an object";
        }
        return false;
    }
    const json::Value* format = root.find("format");
    if (format == nullptr || format->asString() != "ge.save") {
        if (outError != nullptr) {
            *outError = "not a GameEngine save file";
        }
        return false;
    }
    const json::Value* version = root.find("version");
    std::uint32_t saveVersion = 0;
    if (version == nullptr || !version->getUInt32(saveVersion)) {
        if (outError != nullptr) {
            *outError = "save has no valid version";
        }
        return false;
    }
    if (saveVersion < kMinSupportedSaveVersion || saveVersion > kSaveFormatVersion) {
        if (outError != nullptr) {
            *outError = "save version " + std::to_string(saveVersion) +
                        " is not supported (this build reads " +
                        std::to_string(kMinSupportedSaveVersion) + ".." +
                        std::to_string(kSaveFormatVersion) + ")";
        }
        return false;
    }

    SaveGame save;
    save.formatVersion = saveVersion;
    if (const json::Value* engineVersion = root.find("engineVersion")) {
        save.engineVersion = engineVersion->asString();
    }
    if (const json::Value* label = root.find("label")) {
        save.label = label->asString();
    }
    if (const json::Value* timestamp = root.find("timestamp")) {
        std::int64_t value = 0;
        if (timestamp->getInt64(value)) {
            save.timestamp = value;
        }
    }

    const json::Value* entityArray = root.find("entities");
    if (entityArray == nullptr || !entityArray->isArray()) {
        if (outError != nullptr) {
            *outError = "save has no entities array";
        }
        return false;
    }
    for (const json::Value& entry : entityArray->items()) {
        SavedEntity entity;
        if (!entityFromJson(entry, entity, outError)) {
            return false;
        }
        save.entities.push_back(std::move(entity));
    }

    if (const json::Value* gameplay = root.find("gameplay")) {
        gameplayFromJson(*gameplay, save.gameplay);
    }

    outSave = std::move(save);
    return true;
}

// ---------------------------------------------------------------------------
// Capture
// ---------------------------------------------------------------------------
SaveGame captureSave(const Scene& scene, const scene::ComponentRegistry& registry,
                     const SavedGameplayState& gameplay, std::string label)
{
    SaveGame save;
    save.formatVersion = kSaveFormatVersion;
    save.engineVersion = "0.3.0";
    save.label = std::move(label);
    save.timestamp =
        static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(
                                      std::chrono::system_clock::now().time_since_epoch())
                                      .count());
    save.gameplay = gameplay;

    const ECSManager& ecs = scene.ecs();
    const std::size_t capacity = ecs.capacity();
    for (EntityIndex index = 0; index < capacity; ++index) {
        const Entity entity = ecs.findEntity(index);
        if (!entity.isValid()) {
            continue;
        }
        SavedEntity saved;
        saved.sourceIndex = index;
        if (const Name* name = ecs.tryGetComponent<Name>(entity)) {
            saved.name = name->value;
        }
        if (const Hierarchy* hierarchy = ecs.tryGetComponent<Hierarchy>(entity)) {
            saved.parentIndex = hierarchy->parent;
        }

        // Every serializable component, in the registry's canonical name order,
        // so two captures of the same world are byte-identical.
        for (const scene::ComponentTypeInfo* info : registry.sortedSerializableTypes()) {
            if (!info->has(ecs, entity)) {
                continue;
            }
            const void* component = info->getConst(ecs, entity);
            if (component == nullptr) {
                continue;
            }
            SavedEntity::SavedComponent savedComponent;
            savedComponent.type = info->name;
            savedComponent.version = info->version;
            savedComponent.properties = scene::componentToJson(*info, component);
            saved.components.push_back(std::move(savedComponent));
        }
        save.entities.push_back(std::move(saved));
    }
    return save;
}

// ---------------------------------------------------------------------------
// Restore
// ---------------------------------------------------------------------------
bool restoreSave(const SaveGame& save, Scene& scene, const scene::ComponentRegistry& registry,
                 LoadReport* outReport, std::string* outError)
{
    LoadReport report;
    report.sourceVersion = save.formatVersion;

    if (save.formatVersion < kMinSupportedSaveVersion || save.formatVersion > kSaveFormatVersion) {
        if (outError != nullptr) {
            *outError = "save version " + std::to_string(save.formatVersion) + " is not supported";
        }
        return false;
    }

    ECSManager& ecs = scene.ecs();

    // Clear the world first: a load replaces it. Destroying through the scene
    // reparents children, so collect the roots and destroy them.
    std::vector<Entity> existing;
    const std::size_t capacity = ecs.capacity();
    for (EntityIndex index = 0; index < capacity; ++index) {
        const Entity entity = ecs.findEntity(index);
        if (entity.isValid()) {
            existing.push_back(entity);
        }
    }
    for (const Entity entity : existing) {
        ecs.destroyEntity(entity);
    }
    ecs.flushDeferred();

    // Create every entity first, so hierarchy links can be resolved in a second
    // pass regardless of the order the save lists them in.
    std::map<std::uint32_t, Entity> bySourceIndex;
    for (const SavedEntity& saved : save.entities) {
        const Entity entity = scene.createEntity(saved.name);
        bySourceIndex[saved.sourceIndex] = entity;
    }
    report.entitiesBySourceIndex = bySourceIndex;

    // Components.
    for (const SavedEntity& saved : save.entities) {
        const auto entityIt = bySourceIndex.find(saved.sourceIndex);
        if (entityIt == bySourceIndex.end()) {
            continue;
        }
        const Entity entity = entityIt->second;
        ++report.entitiesLoaded;

        for (const SavedEntity::SavedComponent& savedComponent : saved.components) {
            const scene::ComponentTypeInfo* info = registry.find(savedComponent.type);
            if (info == nullptr || !info->serializable) {
                // A component this build does not know is skipped with a
                // warning, not a failure: a save from a build with an extra
                // module still loads.
                ++report.componentsSkipped;
                report.warnings.push_back("entity " + std::to_string(saved.sourceIndex) +
                                          ": unknown component '" + savedComponent.type +
                                          "' skipped");
                continue;
            }

            // Upgrade the component data from its saved version to the current
            // one. A component whose upgrade chain is incomplete fails the load:
            // silently dropping its data would corrupt the save.
            json::Value properties = savedComponent.properties;
            if (savedComponent.version < info->version) {
                std::string upgradeError;
                if (!scene::upgradeComponentJson(*info, savedComponent.version, properties,
                                                 &upgradeError)) {
                    if (outError != nullptr) {
                        *outError = "entity " + std::to_string(saved.sourceIndex) +
                                    ": cannot upgrade component '" + savedComponent.type +
                                    "' from version " + std::to_string(savedComponent.version) +
                                    ": " + upgradeError;
                    }
                    return false;
                }
                ++report.componentUpgrades;
            } else if (savedComponent.version > info->version) {
                // A newer component than this build understands: refuse rather
                // than guess at its fields.
                if (outError != nullptr) {
                    *outError = "entity " + std::to_string(saved.sourceIndex) + ": component '" +
                                savedComponent.type + "' is version " +
                                std::to_string(savedComponent.version) +
                                ", newer than this build's " + std::to_string(info->version);
                }
                return false;
            }

            void* component = info->get(ecs, entity);
            if (component == nullptr) {
                component = info->add(ecs, entity);
            }
            if (component == nullptr) {
                if (outError != nullptr) {
                    *outError = "entity " + std::to_string(saved.sourceIndex) +
                                ": could not create component '" + savedComponent.type + "'";
                }
                return false;
            }
            std::string componentError;
            if (!scene::componentFromJson(*info, properties, component, false, &componentError)) {
                if (outError != nullptr) {
                    *outError = "entity " + std::to_string(saved.sourceIndex) + ": component '" +
                                savedComponent.type + "': " + componentError;
                }
                return false;
            }
            ++report.componentsLoaded;
        }
    }

    // Hierarchy, in a second pass so a child listed before its parent still
    // links correctly.
    for (const SavedEntity& saved : save.entities) {
        if (saved.parentIndex == kInvalidEntityIndex) {
            continue;
        }
        const auto childIt = bySourceIndex.find(saved.sourceIndex);
        const auto parentIt = bySourceIndex.find(saved.parentIndex);
        if (childIt == bySourceIndex.end() || parentIt == bySourceIndex.end()) {
            report.warnings.push_back("entity " + std::to_string(saved.sourceIndex) + ": parent " +
                                      std::to_string(saved.parentIndex) +
                                      " is missing; left as a root");
            continue;
        }
        scene.setParent(childIt->second, parentIt->second);
    }

    ecs.flushDeferred();
    scene.updateTransforms();

    if (outReport != nullptr) {
        *outReport = std::move(report);
    }
    return true;
}

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------
bool writeSaveFile(const std::filesystem::path& path, const SaveGame& save, std::string* outError)
{
    // A temporary file plus a rename: a crash mid-write leaves the previous save
    // intact rather than a truncated one.
    const std::filesystem::path temporary = path.string() + ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (outError != nullptr) {
                *outError = "cannot open '" + temporary.string() + "' for writing";
            }
            return false;
        }
        const std::string text = save.toJson();
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out) {
            if (outError != nullptr) {
                *outError = "failed writing '" + temporary.string() + "'";
            }
            return false;
        }
    }
    std::error_code renameError;
    std::filesystem::rename(temporary, path, renameError);
    if (renameError) {
        // A rename across filesystems fails; fall back to copy-and-remove. The
        // copy's own result decides success: removing the temporary afterwards
        // must not overwrite it, and when the copy fails the temporary (the
        // only copy of the new data) is kept.
        std::error_code copyError;
        std::filesystem::copy_file(temporary, path,
                                   std::filesystem::copy_options::overwrite_existing, copyError);
        if (copyError) {
            if (outError != nullptr) {
                *outError = "cannot move '" + temporary.string() + "' to '" + path.string() +
                            "': " + copyError.message();
            }
            return false;
        }
        std::error_code removeError;
        std::filesystem::remove(temporary, removeError);
    }
    return true;
}

bool readSaveFile(const std::filesystem::path& path, SaveGame& outSave, std::string* outError)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (outError != nullptr) {
            *outError = "cannot open '" + path.string() + "'";
        }
        return false;
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return SaveGame::fromJson(buffer.str(), outSave, outError);
}

// ---------------------------------------------------------------------------
// SaveSlots
// ---------------------------------------------------------------------------
SaveSlots::SaveSlots(std::filesystem::path directory) : m_directory(std::move(directory)) {}

std::filesystem::path SaveSlots::pathFor(std::uint32_t slot) const
{
    return m_directory / ("save" + std::to_string(slot) + ".gesave");
}

bool SaveSlots::write(std::uint32_t slot, const SaveGame& save, std::string* outError)
{
    std::error_code errorCode;
    std::filesystem::create_directories(m_directory, errorCode);
    return writeSaveFile(pathFor(slot), save, outError);
}

bool SaveSlots::read(std::uint32_t slot, SaveGame& outSave, std::string* outError) const
{
    return readSaveFile(pathFor(slot), outSave, outError);
}

bool SaveSlots::exists(std::uint32_t slot) const
{
    std::error_code errorCode;
    return std::filesystem::exists(pathFor(slot), errorCode);
}

bool SaveSlots::erase(std::uint32_t slot)
{
    std::error_code errorCode;
    return std::filesystem::remove(pathFor(slot), errorCode);
}

std::vector<SaveSlots::SlotInfo> SaveSlots::list() const
{
    std::vector<SlotInfo> slots;
    std::error_code errorCode;
    if (!std::filesystem::exists(m_directory, errorCode)) {
        return slots;
    }
    for (const auto& entry : std::filesystem::directory_iterator(m_directory, errorCode)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const std::string filename = entry.path().filename().string();
        // save<N>.gesave
        if (filename.rfind("save", 0) != 0 || filename.size() < 11 ||
            filename.substr(filename.size() - 7) != ".gesave") {
            continue;
        }
        const std::string numberText = filename.substr(4, filename.size() - 11);
        if (numberText.empty() || !std::all_of(numberText.begin(), numberText.end(),
                                               [](char c) { return c >= '0' && c <= '9'; })) {
            continue;
        }
        SlotInfo info;
        info.index = static_cast<std::uint32_t>(std::stoul(numberText));
        SaveGame save;
        std::string error;
        if (readSaveFile(entry.path(), save, &error)) {
            info.label = save.label;
            info.timestamp = save.timestamp;
            info.formatVersion = save.formatVersion;
            info.entityCount = save.entities.size();
            info.playTimeSeconds = save.gameplay.playTimeSeconds;
        } else {
            // An unreadable slot is listed with version 0 so a UI can show it as
            // corrupt rather than hiding it.
            info.label = "<unreadable>";
            info.formatVersion = 0;
        }
        slots.push_back(std::move(info));
    }
    std::sort(slots.begin(), slots.end(),
              [](const SlotInfo& a, const SlotInfo& b) { return a.index < b.index; });
    return slots;
}

} // namespace ge::gameplay
