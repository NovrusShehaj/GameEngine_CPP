// engine/src/gameplay/open_world_save.cpp
#include "gameplay/open_world_save.h"

#include "core/Scene.h"
#include "core/json.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace ge::gameplay
{
namespace
{

using json::Value;

Value dvec3Json(const glm::dvec3& v)
{
    Value a = Value::array();
    a.push(Value::fromDouble(v.x));
    a.push(Value::fromDouble(v.y));
    a.push(Value::fromDouble(v.z));
    return a;
}

Value vec3Json(const glm::vec3& v)
{
    Value a = Value::array();
    a.push(Value::fromFloat(v.x));
    a.push(Value::fromFloat(v.y));
    a.push(Value::fromFloat(v.z));
    return a;
}

Value quatJson(const glm::quat& q)
{
    Value a = Value::array();
    a.push(Value::fromFloat(q.w));
    a.push(Value::fromFloat(q.x));
    a.push(Value::fromFloat(q.y));
    a.push(Value::fromFloat(q.z));
    return a;
}

bool readDvec3(const Value& value, glm::dvec3& out)
{
    if (!value.isArray() || value.size() != 3) {
        return false;
    }
    return value.at(0).getDouble(out.x) && value.at(1).getDouble(out.y) &&
           value.at(2).getDouble(out.z);
}

bool readVec3(const Value& value, glm::vec3& out)
{
    if (!value.isArray() || value.size() != 3) {
        return false;
    }
    return value.at(0).getFloat(out.x) && value.at(1).getFloat(out.y) &&
           value.at(2).getFloat(out.z);
}

bool readQuat(const Value& value, glm::quat& out)
{
    if (!value.isArray() || value.size() != 4) {
        return false;
    }
    float w = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    if (!value.at(0).getFloat(w) || !value.at(1).getFloat(x) || !value.at(2).getFloat(y) ||
        !value.at(3).getFloat(z)) {
        return false;
    }
    out = glm::quat(w, x, y, z);
    return true;
}

Value weatherJson(const world::WeatherState& state)
{
    Value o = Value::object();
    o.set("name", Value::string(state.name));
    o.set("cloudCoverage", Value::fromFloat(state.cloudCoverage));
    o.set("cloudDensity", Value::fromFloat(state.cloudDensity));
    o.set("fogDensity", Value::fromFloat(state.fogDensity));
    o.set("fogHeightFalloff", Value::fromFloat(state.fogHeightFalloff));
    o.set("windSpeed", Value::fromFloat(state.windSpeed));
    o.set("rain", Value::fromFloat(state.rain));
    o.set("snow", Value::fromFloat(state.snow));
    o.set("wetness", Value::fromFloat(state.wetness));
    o.set("temperatureCelsius", Value::fromFloat(state.temperatureCelsius));
    o.set("sunIntensityMultiplier", Value::fromFloat(state.sunIntensityMultiplier));
    o.set("exposureEv100", Value::fromFloat(state.exposureEv100));
    return o;
}

bool readWeather(const Value& value, world::WeatherState& state)
{
    if (!value.isObject()) {
        return false;
    }
    const auto read = [&](const char* key, float& out) {
        const Value* field = value.find(key);
        return field != nullptr && field->getFloat(out);
    };
    const Value* name = value.find("name");
    if (name != nullptr && name->isString()) {
        state.name = name->asString();
    }
    return read("cloudCoverage", state.cloudCoverage) && read("cloudDensity", state.cloudDensity) &&
           read("fogDensity", state.fogDensity) &&
           read("fogHeightFalloff", state.fogHeightFalloff) && read("windSpeed", state.windSpeed) &&
           read("rain", state.rain) && read("snow", state.snow) && read("wetness", state.wetness) &&
           read("temperatureCelsius", state.temperatureCelsius) &&
           read("sunIntensityMultiplier", state.sunIntensityMultiplier) &&
           read("exposureEv100", state.exposureEv100);
}

Value pedJson(const world::Pedestrian& ped)
{
    Value o = Value::object();
    o.set("id", Value::fromUInt(ped.id));
    o.set("position", dvec3Json(ped.position));
    o.set("velocity", vec3Json(ped.velocity));
    o.set("heading", Value::fromFloat(ped.heading));
    o.set("speed", Value::fromFloat(ped.speed));
    o.set("lane", Value::fromUInt(ped.lane));
    o.set("laneDistance", Value::fromFloat(ped.laneDistance));
    o.set("crossing", Value::boolean(ped.crossing));
    o.set("waiting", Value::boolean(ped.waiting));
    o.set("animationPhase", Value::fromFloat(ped.animationPhase));
    o.set("tier", Value::fromUInt(static_cast<std::uint64_t>(ped.tier)));
    o.set("randomState", Value::fromUInt(ped.randomState));
    return o;
}

Value carJson(const world::TrafficAgent& car)
{
    Value o = Value::object();
    o.set("id", Value::fromUInt(car.id));
    o.set("position", dvec3Json(car.position));
    o.set("velocity", vec3Json(car.velocity));
    o.set("heading", Value::fromFloat(car.heading));
    o.set("speed", Value::fromFloat(car.speed));
    o.set("targetSpeed", Value::fromFloat(car.targetSpeed));
    o.set("lane", Value::fromUInt(car.lane));
    o.set("laneDistance", Value::fromFloat(car.laneDistance));
    o.set("lengthMeters", Value::fromFloat(car.lengthMeters));
    o.set("tier", Value::fromUInt(static_cast<std::uint64_t>(car.tier)));
    o.set("randomState", Value::fromUInt(car.randomState));
    o.set("stopped", Value::boolean(car.stopped));
    return o;
}

Value vehicleJson(const physics::Vehicle::SavedState& state)
{
    Value o = Value::object();
    o.set("spawned", Value::boolean(state.spawned));
    o.set("position", dvec3Json(state.position));
    o.set("rotation", quatJson(state.rotation));
    o.set("linearVelocity", vec3Json(state.linearVelocity));
    o.set("angularVelocity", vec3Json(state.angularVelocity));
    o.set("health", Value::fromFloat(state.health));
    o.set("occupied", Value::boolean(state.occupied));
    o.set("driverIndex",
          Value::fromUInt(state.driverIndex == kInvalidEntityIndex ? 0xFFFFFFFFull
                                                                   : state.driverIndex));
    o.set("driverGeneration", Value::fromUInt(state.driverGeneration));
    return o;
}

bool readPed(const Value& value, world::Pedestrian& ped)
{
    if (!value.isObject()) {
        return false;
    }
    const Value* id = value.find("id");
    const Value* pos = value.find("position");
    const Value* tier = value.find("tier");
    if (id == nullptr || pos == nullptr || tier == nullptr || !readDvec3(*pos, ped.position)) {
        return false;
    }
    std::uint64_t idValue = 0;
    std::uint64_t tierValue = 0;
    if (!id->getUInt64(idValue) || !tier->getUInt64(tierValue)) {
        return false;
    }
    ped.id = idValue;
    ped.tier = static_cast<world::SimulationTier>(tierValue);
    const auto getF = [&](const char* key, float& out) {
        const Value* field = value.find(key);
        return field != nullptr && field->getFloat(out);
    };
    const auto getU = [&](const char* key, std::uint32_t& out) {
        const Value* field = value.find(key);
        return field != nullptr && field->getUInt32(out);
    };
    const auto getB = [&](const char* key, bool& out) {
        const Value* field = value.find(key);
        if (field == nullptr) {
            return false;
        }
        out = field->asBool();
        return true;
    };
    const Value* velocity = value.find("velocity");
    if (velocity == nullptr || !readVec3(*velocity, ped.velocity)) {
        return false;
    }
    return getF("heading", ped.heading) && getF("speed", ped.speed) && getU("lane", ped.lane) &&
           getF("laneDistance", ped.laneDistance) && getB("crossing", ped.crossing) &&
           getB("waiting", ped.waiting) && getF("animationPhase", ped.animationPhase) &&
           getU("randomState", ped.randomState);
}

bool readCar(const Value& value, world::TrafficAgent& car)
{
    if (!value.isObject()) {
        return false;
    }
    const Value* id = value.find("id");
    const Value* pos = value.find("position");
    const Value* tier = value.find("tier");
    if (id == nullptr || pos == nullptr || tier == nullptr || !readDvec3(*pos, car.position)) {
        return false;
    }
    std::uint64_t idValue = 0;
    std::uint64_t tierValue = 0;
    if (!id->getUInt64(idValue) || !tier->getUInt64(tierValue)) {
        return false;
    }
    car.id = idValue;
    car.tier = static_cast<world::SimulationTier>(tierValue);
    const auto getF = [&](const char* key, float& out) {
        const Value* field = value.find(key);
        return field != nullptr && field->getFloat(out);
    };
    const auto getU = [&](const char* key, std::uint32_t& out) {
        const Value* field = value.find(key);
        return field != nullptr && field->getUInt32(out);
    };
    const Value* velocity = value.find("velocity");
    if (velocity == nullptr || !readVec3(*velocity, car.velocity)) {
        return false;
    }
    return getF("heading", car.heading) && getF("speed", car.speed) &&
           getF("targetSpeed", car.targetSpeed) && getU("lane", car.lane) &&
           getF("laneDistance", car.laneDistance) && getF("lengthMeters", car.lengthMeters) &&
           getU("randomState", car.randomState);
}

bool readVehicle(const Value& value, physics::Vehicle::SavedState& state)
{
    if (!value.isObject()) {
        return false;
    }
    const Value* spawned = value.find("spawned");
    const Value* pos = value.find("position");
    const Value* rot = value.find("rotation");
    const Value* linear = value.find("linearVelocity");
    const Value* angular = value.find("angularVelocity");
    const Value* health = value.find("health");
    const Value* occupied = value.find("occupied");
    const Value* driverIndex = value.find("driverIndex");
    const Value* driverGeneration = value.find("driverGeneration");
    if (spawned == nullptr || pos == nullptr || rot == nullptr || linear == nullptr ||
        angular == nullptr || health == nullptr || occupied == nullptr || driverIndex == nullptr ||
        driverGeneration == nullptr) {
        return false;
    }
    state.spawned = spawned->asBool();
    std::uint64_t driver = 0;
    std::uint64_t generation = 0;
    if (!readDvec3(*pos, state.position) || !readQuat(*rot, state.rotation) ||
        !readVec3(*linear, state.linearVelocity) || !readVec3(*angular, state.angularVelocity) ||
        !health->getFloat(state.health) || !driverIndex->getUInt64(driver) ||
        !driverGeneration->getUInt64(generation)) {
        return false;
    }
    state.occupied = occupied->asBool();
    state.driverIndex =
        driver == 0xFFFFFFFFull ? kInvalidEntityIndex : static_cast<std::uint32_t>(driver);
    state.driverGeneration = static_cast<std::uint32_t>(generation);
    return true;
}

} // namespace

OpenWorldSave captureOpenWorld(const OpenWorldCaptureInput& input)
{
    OpenWorldSave save;
    save.version = kOpenWorldSaveVersion;
    save.label = input.label;
    if (input.scene != nullptr && input.registry != nullptr) {
        save.scene = captureSave(*input.scene, *input.registry, input.gameplay, input.label);
        if (input.timestamp != 0) {
            save.scene.timestamp = input.timestamp;
        }
    }
    save.loadedCells = input.loadedCells;
    if (input.origin != nullptr) {
        save.originOffset = input.origin->offset();
    }
    if (input.environment != nullptr) {
        save.hasEnvironment = true;
        save.environment = input.environment->captureState();
    }
    if (input.population != nullptr) {
        save.hasPopulation = true;
        save.population = input.population->captureState();
    }
    if (input.mission != nullptr) {
        save.hasMission = true;
        save.mission = input.mission->captureState();
    }
    save.vehicles.reserve(input.vehicles.size());
    for (const physics::Vehicle* vehicle : input.vehicles) {
        if (vehicle != nullptr) {
            save.vehicles.push_back(vehicle->captureState());
        }
    }
    return save;
}

bool restoreOpenWorld(const OpenWorldSave& save, const OpenWorldRestoreInput& input,
                      std::string* outError)
{
    if (save.version != kOpenWorldSaveVersion) {
        if (outError != nullptr) {
            *outError = "unsupported open-world save version " + std::to_string(save.version);
        }
        return false;
    }
    if (input.scene == nullptr || input.registry == nullptr) {
        if (outError != nullptr) {
            *outError = "open-world restore has no scene or registry";
        }
        return false;
    }
    LoadReport report;
    if (!restoreSave(save.scene, *input.scene, *input.registry, &report, outError)) {
        return false;
    }
    // The vehicles below resolve their drivers through the load's mapping.
    const std::map<std::uint32_t, Entity> loadedEntities = report.entitiesBySourceIndex;
    if (input.loadReport != nullptr) {
        *input.loadReport = std::move(report);
    }
    if (input.environment != nullptr && save.hasEnvironment) {
        input.environment->restoreState(save.environment);
    }
    if (input.population != nullptr && save.hasPopulation) {
        input.population->restoreState(save.population);
    }
    if (input.mission != nullptr && save.hasMission) {
        if (!input.mission->restoreState(save.mission, outError)) {
            return false;
        }
    }
    if (input.origin != nullptr) {
        input.origin->reset(save.originOffset);
    }
    for (std::size_t i = 0; i < save.vehicles.size() && i < input.vehicles.size(); ++i) {
        physics::Vehicle::SavedState state = save.vehicles[i];
        if (state.driverIndex != kInvalidEntityIndex) {
            // The saved driver index is the driver's source index in the scene
            // save. The load destroyed and recreated every entity, so the old
            // runtime handle (index and generation) no longer names it; the
            // load's mapping does.
            const auto found = loadedEntities.find(state.driverIndex);
            const Entity driver = found != loadedEntities.end() ? found->second : Entity{};
            if (driver.isValid() && input.scene->isAlive(driver)) {
                state.driver = driver;
            } else {
                state.driver = Entity{};
                state.occupied = false;
            }
        }
        if (input.vehicles[i] != nullptr && !input.vehicles[i]->restoreState(state)) {
            if (outError != nullptr) {
                *outError = "vehicle " + std::to_string(i) + " could not be restored";
            }
            return false;
        }
    }
    return true;
}

std::string OpenWorldSave::toJson() const
{
    Value root = Value::object();
    root.set("format", Value::string("ge.openworld"));
    root.set("version", Value::fromUInt(version));
    root.set("engineVersion", Value::string(engineVersion));
    root.set("label", Value::string(label));
    root.set("originOffset", dvec3Json(originOffset));

    Value sceneValue;
    std::string sceneError;
    if (json::parse(scene.toJson(), sceneValue, &sceneError)) {
        root.set("scene", std::move(sceneValue));
    }
    Value cells = Value::array();
    for (const world::CellCoord& cell : loadedCells) {
        Value c = Value::object();
        c.set("x", Value::fromInt(cell.x));
        c.set("z", Value::fromInt(cell.z));
        cells.push(std::move(c));
    }
    root.set("loadedCells", std::move(cells));

    if (hasEnvironment) {
        Value env = Value::object();
        env.set("timeOfDay", Value::fromFloat(environment.timeOfDay));
        env.set("elapsedSeconds", Value::fromFloat(environment.elapsedSeconds));
        env.set("current", weatherJson(environment.current));
        env.set("target", weatherJson(environment.target));
        env.set("transitionRemaining", Value::fromFloat(environment.transitionRemaining));
        env.set("transitionDuration", Value::fromFloat(environment.transitionDuration));
        root.set("environment", std::move(env));
    }

    if (hasPopulation) {
        Value populationValue = Value::object();
        populationValue.set("rngState", Value::fromUInt(population.rngState));
        populationValue.set("nextId", Value::fromUInt(population.nextId));
        Value peds = Value::array();
        for (const world::Pedestrian& ped : population.pedestrians) {
            peds.push(pedJson(ped));
        }
        populationValue.set("pedestrians", std::move(peds));
        Value cars = Value::array();
        for (const world::TrafficAgent& car : population.vehicles) {
            cars.push(carJson(car));
        }
        populationValue.set("vehicles", std::move(cars));
        root.set("population", std::move(populationValue));
    }

    if (hasMission) {
        Value missionValue = Value::object();
        missionValue.set("missionId", Value::string(mission.missionId));
        missionValue.set("status", Value::fromUInt(static_cast<std::uint64_t>(mission.status)));
        missionValue.set("elapsedSeconds", Value::fromFloat(mission.elapsedSeconds));
        Value checkpoints = Value::array();
        for (bool visited : mission.checkpointVisited) {
            checkpoints.push(Value::boolean(visited));
        }
        missionValue.set("checkpointVisited", std::move(checkpoints));
        Value counts = Value::array();
        for (std::int32_t count : mission.objectiveCounts) {
            counts.push(Value::fromInt(count));
        }
        missionValue.set("objectiveCounts", std::move(counts));
        Value completed = Value::array();
        for (bool value : mission.objectiveCompleted) {
            completed.push(Value::boolean(value));
        }
        missionValue.set("objectiveCompleted", std::move(completed));
        root.set("mission", std::move(missionValue));
    }

    Value vehiclesValue = Value::array();
    for (const physics::Vehicle::SavedState& vehicle : vehicles) {
        vehiclesValue.push(vehicleJson(vehicle));
    }
    root.set("vehicles", std::move(vehiclesValue));

    root.sortMembers(true);
    return json::write(root);
}

bool OpenWorldSave::fromJson(const std::string& text, OpenWorldSave& outSave, std::string* outError)
{
    Value root;
    if (!json::parse(text, root, outError) || !root.isObject()) {
        return false;
    }
    const Value* format = root.find("format");
    const Value* version = root.find("version");
    if (format == nullptr || !format->isString() || format->asString() != "ge.openworld" ||
        version == nullptr) {
        if (outError != nullptr) {
            *outError = "not an open-world save";
        }
        return false;
    }
    std::uint32_t versionValue = 0;
    if (!version->getUInt32(versionValue) || versionValue != kOpenWorldSaveVersion) {
        if (outError != nullptr) {
            *outError = "unsupported open-world save version";
        }
        return false;
    }

    OpenWorldSave save;
    save.version = versionValue;
    const Value* label = root.find("label");
    if (label != nullptr && label->isString()) {
        save.label = label->asString();
    }
    const Value* engine = root.find("engineVersion");
    if (engine != nullptr && engine->isString()) {
        save.engineVersion = engine->asString();
    }
    const Value* origin = root.find("originOffset");
    if (origin != nullptr) {
        readDvec3(*origin, save.originOffset);
    }
    const Value* scene = root.find("scene");
    if (scene != nullptr) {
        const std::string sceneText = json::write(*scene, json::WriteOptions{0, false});
        if (!SaveGame::fromJson(sceneText, save.scene, outError)) {
            return false;
        }
    }
    const Value* cells = root.find("loadedCells");
    if (cells != nullptr && cells->isArray()) {
        for (const Value& c : cells->items()) {
            const Value* x = c.find("x");
            const Value* z = c.find("z");
            std::int32_t cx = 0;
            std::int32_t cz = 0;
            if (x != nullptr && z != nullptr && x->getInt32(cx) && z->getInt32(cz)) {
                save.loadedCells.push_back({cx, cz});
            }
        }
    }
    const Value* environment = root.find("environment");
    if (environment != nullptr && environment->isObject()) {
        const Value* time = environment->find("timeOfDay");
        const Value* elapsed = environment->find("elapsedSeconds");
        const Value* current = environment->find("current");
        const Value* target = environment->find("target");
        const Value* remaining = environment->find("transitionRemaining");
        const Value* duration = environment->find("transitionDuration");
        if (time == nullptr || !time->getFloat(save.environment.timeOfDay) || elapsed == nullptr ||
            !elapsed->getFloat(save.environment.elapsedSeconds) || current == nullptr ||
            !readWeather(*current, save.environment.current) || target == nullptr ||
            !readWeather(*target, save.environment.target) || remaining == nullptr ||
            !remaining->getFloat(save.environment.transitionRemaining) || duration == nullptr ||
            !duration->getFloat(save.environment.transitionDuration)) {
            if (outError != nullptr) {
                *outError = "malformed environment save";
            }
            return false;
        }
        save.hasEnvironment = true;
    }
    const Value* population = root.find("population");
    if (population != nullptr && population->isObject()) {
        const Value* rng = population->find("rngState");
        const Value* nextId = population->find("nextId");
        if (rng == nullptr || !rng->getUInt64(save.population.rngState) || nextId == nullptr ||
            !nextId->getUInt64(save.population.nextId)) {
            if (outError != nullptr) {
                *outError = "malformed population save";
            }
            return false;
        }
        const Value* peds = population->find("pedestrians");
        if (peds != nullptr && peds->isArray()) {
            for (const Value& value : peds->items()) {
                world::Pedestrian ped;
                if (!readPed(value, ped)) {
                    if (outError != nullptr) {
                        *outError = "malformed pedestrian in save";
                    }
                    return false;
                }
                save.population.pedestrians.push_back(ped);
            }
        }
        const Value* cars = population->find("vehicles");
        if (cars != nullptr && cars->isArray()) {
            for (const Value& value : cars->items()) {
                world::TrafficAgent car;
                if (!readCar(value, car)) {
                    if (outError != nullptr) {
                        *outError = "malformed traffic agent in save";
                    }
                    return false;
                }
                save.population.vehicles.push_back(car);
            }
        }
        save.hasPopulation = true;
    }
    const Value* mission = root.find("mission");
    if (mission != nullptr && mission->isObject()) {
        const Value* id = mission->find("missionId");
        const Value* status = mission->find("status");
        const Value* elapsed = mission->find("elapsedSeconds");
        if (id == nullptr || !id->isString() || status == nullptr || elapsed == nullptr) {
            if (outError != nullptr) {
                *outError = "malformed mission save";
            }
            return false;
        }
        std::uint64_t statusValue = 0;
        if (!status->getUInt64(statusValue) || !elapsed->getFloat(save.mission.elapsedSeconds)) {
            if (outError != nullptr) {
                *outError = "malformed mission status";
            }
            return false;
        }
        save.mission.missionId = id->asString();
        save.mission.status = static_cast<MissionStatus>(statusValue);
        const Value* checkpoints = mission->find("checkpointVisited");
        if (checkpoints != nullptr && checkpoints->isArray()) {
            for (const Value& value : checkpoints->items()) {
                save.mission.checkpointVisited.push_back(value.asBool());
            }
        }
        const Value* counts = mission->find("objectiveCounts");
        if (counts != nullptr && counts->isArray()) {
            for (const Value& value : counts->items()) {
                std::int32_t count = 0;
                value.getInt32(count);
                save.mission.objectiveCounts.push_back(count);
            }
        }
        const Value* completed = mission->find("objectiveCompleted");
        if (completed != nullptr && completed->isArray()) {
            for (const Value& value : completed->items()) {
                save.mission.objectiveCompleted.push_back(value.asBool());
            }
        }
        save.hasMission = true;
    }
    const Value* vehicles = root.find("vehicles");
    if (vehicles != nullptr && vehicles->isArray()) {
        for (const Value& value : vehicles->items()) {
            physics::Vehicle::SavedState state;
            if (!readVehicle(value, state)) {
                if (outError != nullptr) {
                    *outError = "malformed vehicle save";
                }
                return false;
            }
            save.vehicles.push_back(state);
        }
    }
    outSave = std::move(save);
    return true;
}

} // namespace ge::gameplay
