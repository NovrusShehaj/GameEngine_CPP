// engine/include/gameplay/open_world_save.h
// M7-10 full-world save/load: the scene snapshot plus everything that lives
// outside the ECS (streamed cells, population, environment, mission and
// vehicles) in one versioned, canonical document.
//
// Save anywhere is the requirement, not save-at-checkpoint. A load replaces the
// scene, restores the origin, environment, population and mission progress,
// then re-spawns the vehicles at their saved transforms. The streamed cell list
// is recorded so the caller can re-open exactly those partition cells before
// handing control back.
#pragma once

#include "gameplay/mission.h"
#include "gameplay/save_system.h"
#include "physics/vehicle.h"
#include "world/environment.h"
#include "world/origin.h"
#include "world/population.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace ge::scene
{
class ComponentRegistry;
}

namespace ge::gameplay
{

inline constexpr std::uint32_t kOpenWorldSaveVersion = 1;

struct OpenWorldSave {
    std::uint32_t version = kOpenWorldSaveVersion;
    std::string engineVersion = "0.3.0";
    std::string label;

    SaveGame scene;
    std::vector<world::CellCoord> loadedCells;
    glm::dvec3 originOffset{0.0};

    bool hasEnvironment = false;
    world::EnvironmentSystem::SavedState environment;

    bool hasPopulation = false;
    world::PopulationSystem::SavedState population;

    bool hasMission = false;
    MissionSaveState mission;

    std::vector<physics::Vehicle::SavedState> vehicles;

    std::string toJson() const;
    static bool fromJson(const std::string& text, OpenWorldSave& outSave,
                         std::string* outError = nullptr);
};

struct OpenWorldCaptureInput {
    // Required.
    const Scene* scene = nullptr;
    const scene::ComponentRegistry* registry = nullptr;
    SavedGameplayState gameplay;

    // Optional systems. Null skips that section.
    const world::EnvironmentSystem* environment = nullptr;
    const world::PopulationSystem* population = nullptr;
    const MissionSystem* mission = nullptr;
    const world::WorldOrigin* origin = nullptr;
    std::vector<const physics::Vehicle*> vehicles;
    std::vector<world::CellCoord> loadedCells;
    std::string label;
    std::int64_t timestamp = 0; // 0 = now
};

OpenWorldSave captureOpenWorld(const OpenWorldCaptureInput& input);

struct OpenWorldRestoreInput {
    Scene* scene = nullptr;
    const scene::ComponentRegistry* registry = nullptr;
    world::EnvironmentSystem* environment = nullptr;
    world::PopulationSystem* population = nullptr;
    MissionSystem* mission = nullptr;
    world::WorldOrigin* origin = nullptr;
    std::vector<physics::Vehicle*> vehicles;
    LoadReport* loadReport = nullptr;
};

bool restoreOpenWorld(const OpenWorldSave& save, const OpenWorldRestoreInput& input,
                      std::string* outError = nullptr);

} // namespace ge::gameplay
