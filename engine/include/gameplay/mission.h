// engine/include/gameplay/mission.h
// M7-10 missions and checkpoints for the open-world game layer.
//
// A mission is authored data: checkpoints, objectives, a time limit and a
// reward. The runtime state is deliberately small and saveable, so a mission
// survives a full-world reload with its checkpoint and objective progress
// intact.
#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ge::gameplay
{

enum class MissionStatus : std::uint8_t { NotStarted = 0, Active = 1, Completed = 2, Failed = 3 };
const char* missionStatusName(MissionStatus status) noexcept;

struct MissionCheckpoint {
    std::string id;
    std::string name;
    glm::dvec3 position{0.0};
    float radius = 8.0f;
    bool visited = false;
};

enum class ObjectiveType : std::uint8_t {
    Reach = 0,
    KillCount = 1,
    CollectCount = 2,
    SurviveSeconds = 3,
};

struct MissionObjective {
    std::string id;
    ObjectiveType type = ObjectiveType::Reach;
    std::string description;
    glm::dvec3 target{0.0};
    float radius = 8.0f;
    std::int32_t requiredCount = 1;
    std::int32_t currentCount = 0;
    bool optional = false;
    bool completed = false;
};

struct MissionDefinition {
    std::string id;
    std::string name;
    std::string description;
    std::vector<MissionCheckpoint> checkpoints;
    std::vector<MissionObjective> objectives;
    float timeLimitSeconds = 0.0f; // 0 = no limit
    std::string reward;
    bool requireAllCheckpoints = true;
};

struct MissionRuntime {
    MissionDefinition definition;
    MissionStatus status = MissionStatus::NotStarted;
    float elapsedSeconds = 0.0f;
    std::uint32_t checkpointsVisited = 0;
    std::uint32_t objectivesCompleted = 0;
    bool allCheckpointsVisited() const noexcept;
    bool allRequiredObjectivesCompleted() const noexcept;
};

struct MissionSaveState {
    std::string missionId;
    MissionStatus status = MissionStatus::NotStarted;
    float elapsedSeconds = 0.0f;
    std::vector<bool> checkpointVisited;
    std::vector<std::int32_t> objectiveCounts;
    std::vector<bool> objectiveCompleted;
};

class MissionSystem
{
public:
    using EventCallback = std::function<void(const MissionRuntime&)>;

    void registerMission(MissionDefinition definition);
    void clearMissions();
    const std::vector<MissionDefinition>& missions() const noexcept
    {
        return m_missions;
    }
    const MissionDefinition* findMission(const std::string& id) const;

    bool startMission(const std::string& id);
    void abandonMission();
    void update(float deltaSeconds, const glm::dvec3& playerPosition);
    void notifyKill(const std::string& tag = {});
    void notifyCollect(const std::string& tag = {});
    void notifyCheckpoint(const std::string& checkpointId);

    bool hasActiveMission() const noexcept
    {
        return m_runtime.status == MissionStatus::Active;
    }
    const MissionRuntime& runtime() const noexcept
    {
        return m_runtime;
    }
    MissionRuntime& runtime() noexcept
    {
        return m_runtime;
    }

    void setOnCompleted(EventCallback callback)
    {
        m_onCompleted = std::move(callback);
    }
    void setOnFailed(EventCallback callback)
    {
        m_onFailed = std::move(callback);
    }
    void setOnCheckpoint(EventCallback callback)
    {
        m_onCheckpoint = std::move(callback);
    }

    MissionSaveState captureState() const;
    bool restoreState(const MissionSaveState& state, std::string* outError = nullptr);

private:
    bool checkCompletion();
    MissionObjective* findObjective(const std::string& id);

    std::vector<MissionDefinition> m_missions;
    MissionRuntime m_runtime;
    EventCallback m_onCompleted;
    EventCallback m_onFailed;
    EventCallback m_onCheckpoint;
};

} // namespace ge::gameplay
