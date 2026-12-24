// engine/src/gameplay/mission.cpp
#include "gameplay/mission.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ge::gameplay
{

const char* missionStatusName(MissionStatus status) noexcept
{
    switch (status) {
    case MissionStatus::NotStarted:
        return "NotStarted";
    case MissionStatus::Active:
        return "Active";
    case MissionStatus::Completed:
        return "Completed";
    case MissionStatus::Failed:
        return "Failed";
    default:
        return "Unknown";
    }
}

bool MissionRuntime::allCheckpointsVisited() const noexcept
{
    return std::all_of(definition.checkpoints.begin(), definition.checkpoints.end(),
                       [](const MissionCheckpoint& cp) { return cp.visited; });
}

bool MissionRuntime::allRequiredObjectivesCompleted() const noexcept
{
    return std::all_of(definition.objectives.begin(), definition.objectives.end(),
                       [](const MissionObjective& objective) {
                           return objective.optional || objective.completed;
                       });
}

void MissionSystem::registerMission(MissionDefinition definition)
{
    const auto it = std::find_if(m_missions.begin(), m_missions.end(),
                                 [&](const MissionDefinition& m) { return m.id == definition.id; });
    if (it != m_missions.end()) {
        *it = std::move(definition);
    } else {
        m_missions.push_back(std::move(definition));
    }
}

void MissionSystem::clearMissions()
{
    m_missions.clear();
    abandonMission();
}

const MissionDefinition* MissionSystem::findMission(const std::string& id) const
{
    const auto it = std::find_if(m_missions.begin(), m_missions.end(),
                                 [&](const MissionDefinition& m) { return m.id == id; });
    return it != m_missions.end() ? &*it : nullptr;
}

bool MissionSystem::startMission(const std::string& id)
{
    const MissionDefinition* definition = findMission(id);
    if (definition == nullptr || m_runtime.status == MissionStatus::Active) {
        return false;
    }
    m_runtime.definition = *definition;
    m_runtime.status = MissionStatus::Active;
    m_runtime.elapsedSeconds = 0.0f;
    m_runtime.checkpointsVisited = 0;
    m_runtime.objectivesCompleted = 0;
    for (MissionCheckpoint& cp : m_runtime.definition.checkpoints) {
        cp.visited = false;
    }
    for (MissionObjective& objective : m_runtime.definition.objectives) {
        objective.currentCount = 0;
        objective.completed = false;
    }
    return true;
}

void MissionSystem::abandonMission()
{
    m_runtime = MissionRuntime{};
}

MissionObjective* MissionSystem::findObjective(const std::string& id)
{
    for (MissionObjective& objective : m_runtime.definition.objectives) {
        if (objective.id == id) {
            return &objective;
        }
    }
    return nullptr;
}

void MissionSystem::notifyKill(const std::string& tag)
{
    (void)tag;
    if (m_runtime.status != MissionStatus::Active) {
        return;
    }
    for (MissionObjective& objective : m_runtime.definition.objectives) {
        if (objective.type != ObjectiveType::KillCount || objective.completed) {
            continue;
        }
        objective.currentCount = std::min(objective.currentCount + 1, objective.requiredCount);
        if (objective.currentCount >= objective.requiredCount) {
            objective.completed = true;
            ++m_runtime.objectivesCompleted;
        }
    }
    checkCompletion();
}

void MissionSystem::notifyCollect(const std::string& tag)
{
    (void)tag;
    if (m_runtime.status != MissionStatus::Active) {
        return;
    }
    for (MissionObjective& objective : m_runtime.definition.objectives) {
        if (objective.type != ObjectiveType::CollectCount || objective.completed) {
            continue;
        }
        objective.currentCount = std::min(objective.currentCount + 1, objective.requiredCount);
        if (objective.currentCount >= objective.requiredCount) {
            objective.completed = true;
            ++m_runtime.objectivesCompleted;
        }
    }
    checkCompletion();
}

void MissionSystem::notifyCheckpoint(const std::string& checkpointId)
{
    if (m_runtime.status != MissionStatus::Active) {
        return;
    }
    for (MissionCheckpoint& cp : m_runtime.definition.checkpoints) {
        if (cp.id == checkpointId && !cp.visited) {
            cp.visited = true;
            ++m_runtime.checkpointsVisited;
            if (m_onCheckpoint) {
                m_onCheckpoint(m_runtime);
            }
            break;
        }
    }
    checkCompletion();
}

void MissionSystem::update(float deltaSeconds, const glm::dvec3& playerPosition)
{
    if (m_runtime.status != MissionStatus::Active) {
        return;
    }
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0f) {
        deltaSeconds = 0.0f;
    }
    m_runtime.elapsedSeconds += deltaSeconds;

    if (m_runtime.definition.timeLimitSeconds > 0.0f &&
        m_runtime.elapsedSeconds > m_runtime.definition.timeLimitSeconds) {
        m_runtime.status = MissionStatus::Failed;
        if (m_onFailed) {
            m_onFailed(m_runtime);
        }
        return;
    }

    for (MissionCheckpoint& cp : m_runtime.definition.checkpoints) {
        if (!cp.visited &&
            glm::length(playerPosition - cp.position) <= static_cast<double>(cp.radius)) {
            cp.visited = true;
            ++m_runtime.checkpointsVisited;
            if (m_onCheckpoint) {
                m_onCheckpoint(m_runtime);
            }
        }
    }

    for (MissionObjective& objective : m_runtime.definition.objectives) {
        if (objective.completed) {
            continue;
        }
        if (objective.type == ObjectiveType::Reach) {
            if (glm::length(playerPosition - objective.target) <=
                static_cast<double>(objective.radius)) {
                objective.currentCount = 1;
                objective.completed = true;
                ++m_runtime.objectivesCompleted;
            }
        } else if (objective.type == ObjectiveType::SurviveSeconds) {
            objective.currentCount = static_cast<std::int32_t>(m_runtime.elapsedSeconds);
            if (m_runtime.elapsedSeconds >=
                static_cast<float>(std::max(objective.requiredCount, 1))) {
                objective.completed = true;
                ++m_runtime.objectivesCompleted;
            }
        }
    }
    checkCompletion();
}

bool MissionSystem::checkCompletion()
{
    if (m_runtime.status != MissionStatus::Active) {
        return m_runtime.status == MissionStatus::Completed;
    }
    const bool checkpointsDone =
        !m_runtime.definition.requireAllCheckpoints || m_runtime.allCheckpointsVisited();
    if (checkpointsDone && m_runtime.allRequiredObjectivesCompleted()) {
        m_runtime.status = MissionStatus::Completed;
        if (m_onCompleted) {
            m_onCompleted(m_runtime);
        }
        return true;
    }
    return false;
}

MissionSaveState MissionSystem::captureState() const
{
    MissionSaveState state;
    state.missionId = m_runtime.definition.id;
    state.status = m_runtime.status;
    state.elapsedSeconds = m_runtime.elapsedSeconds;
    state.checkpointVisited.reserve(m_runtime.definition.checkpoints.size());
    for (const MissionCheckpoint& cp : m_runtime.definition.checkpoints) {
        state.checkpointVisited.push_back(cp.visited);
    }
    state.objectiveCounts.reserve(m_runtime.definition.objectives.size());
    state.objectiveCompleted.reserve(m_runtime.definition.objectives.size());
    for (const MissionObjective& objective : m_runtime.definition.objectives) {
        state.objectiveCounts.push_back(objective.currentCount);
        state.objectiveCompleted.push_back(objective.completed);
    }
    return state;
}

bool MissionSystem::restoreState(const MissionSaveState& state, std::string* outError)
{
    if (state.missionId.empty() || state.status == MissionStatus::NotStarted) {
        m_runtime = MissionRuntime{};
        return true;
    }
    const MissionDefinition* definition = findMission(state.missionId);
    if (definition == nullptr) {
        if (outError != nullptr) {
            *outError = "mission '" + state.missionId + "' is not registered";
        }
        return false;
    }
    if (state.checkpointVisited.size() != definition->checkpoints.size() ||
        state.objectiveCounts.size() != definition->objectives.size() ||
        state.objectiveCompleted.size() != definition->objectives.size()) {
        if (outError != nullptr) {
            *outError = "mission save state has a mismatched shape";
        }
        return false;
    }
    m_runtime.definition = *definition;
    m_runtime.status = state.status;
    m_runtime.elapsedSeconds = std::max(0.0f, state.elapsedSeconds);
    m_runtime.checkpointsVisited = 0;
    m_runtime.objectivesCompleted = 0;
    for (std::size_t i = 0; i < m_runtime.definition.checkpoints.size(); ++i) {
        m_runtime.definition.checkpoints[i].visited = state.checkpointVisited[i];
        if (state.checkpointVisited[i]) {
            ++m_runtime.checkpointsVisited;
        }
    }
    for (std::size_t i = 0; i < m_runtime.definition.objectives.size(); ++i) {
        MissionObjective& objective = m_runtime.definition.objectives[i];
        objective.currentCount = state.objectiveCounts[i];
        objective.completed = state.objectiveCompleted[i];
        if (objective.completed) {
            ++m_runtime.objectivesCompleted;
        }
    }
    return true;
}

} // namespace ge::gameplay
