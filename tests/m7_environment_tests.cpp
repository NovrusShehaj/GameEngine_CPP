// tests/m7_environment_tests.cpp
// M7-06 sky, atmosphere, time of day, clouds, weather and far shadows.
#include "testing_framework.h"
#include "world/environment.h"

#include <cmath>
#include <string>

using namespace ge::world;

TEST_CASE("M7-06 sun position follows the day and the seasons")
{
    const SunPosition morning = computeSunPosition(7.0f, 45.0f, 172);
    const SunPosition noon = computeSunPosition(12.0f, 45.0f, 172);
    const SunPosition evening = computeSunPosition(17.0f, 45.0f, 172);
    const SunPosition night = computeSunPosition(1.0f, 45.0f, 172);

    CHECK(morning.direction.x > 0.0f); // sun in the east in the morning
    CHECK(evening.direction.x < 0.0f); // and in the west in the evening
    CHECK(noon.elevationRadians > morning.elevationRadians);
    CHECK(noon.elevationRadians > evening.elevationRadians);
    CHECK(!night.aboveHorizon);
    CHECK(noon.aboveHorizon);
    CHECK(std::abs(glm::length(noon.direction) - 1.0f) < 1e-5f);

    const SunPosition winter = computeSunPosition(12.0f, 45.0f, 355);
    CHECK(noon.elevationRadians > winter.elevationRadians);

    const SunPosition arctic = computeSunPosition(12.0f, 80.0f, 172);
    // The high-latitude summer sun is up all day but never as high as at 45 N.
    CHECK(arctic.aboveHorizon);
    CHECK(arctic.elevationRadians < noon.elevationRadians);
}

TEST_CASE("M7-06 atmosphere is blue at noon and red at sunset")
{
    AtmosphereParameters atmosphere;
    const SunPosition noon = computeSunPosition(12.0f, 45.0f, 172);
    const glm::vec3 zenith =
        atmosphereSkyRadiance(atmosphere, glm::vec3(0.0f, 1.0f, 0.0f), noon.direction);
    CHECK(zenith.b > zenith.r);
    CHECK(zenith.z > zenith.y);
    CHECK(glm::length(zenith) > 0.0f);

    const SunPosition evening = computeSunPosition(19.0f, 45.0f, 172);
    const glm::vec3 sunsetDirection =
        glm::normalize(glm::vec3(evening.direction.x, 0.025f, evening.direction.z));
    const glm::vec3 sunset = atmosphereSkyRadiance(atmosphere, sunsetDirection, evening.direction);
    CHECK(sunset.r > sunset.b);

    const glm::vec3 noonTrans = atmosphereSunTransmittance(atmosphere, noon.direction);
    const glm::vec3 eveningTrans = atmosphereSunTransmittance(atmosphere, evening.direction);
    CHECK(glm::length(noonTrans) > glm::length(eveningTrans));
    CHECK(glm::length(eveningTrans) >= 0.0f);
    CHECK(glm::length(atmosphereSunTransmittance(atmosphere, -noon.direction)) < 1e-5f);
}

TEST_CASE("M7-06 clouds are deterministic, continuous and coverage-driven")
{
    CloudLayer clear;
    clear.coverage = 0.0f;
    clear.density = 1.0f;
    CloudLayer overcast;
    overcast.coverage = 1.0f;
    overcast.density = 1.0f;

    float clearSum = 0.0f;
    float overcastSum = 0.0f;
    for (int i = 0; i < 32; ++i) {
        const float x = static_cast<float>(i) * 37.0f;
        const float z = static_cast<float>(i) * -19.0f;
        clearSum += cloudCoverageAt(clear, x, z, 12.0f);
        overcastSum += cloudCoverageAt(overcast, x, z, 12.0f);
        CHECK(cloudCoverageAt(clear, x, z, 12.0f) == cloudCoverageAt(clear, x, z, 12.0f));
    }
    CHECK(clearSum < 0.01f);
    CHECK(overcastSum > 8.0f);

    CloudLayer moving;
    moving.coverage = 0.5f;
    moving.density = 1.0f;
    moving.wind = glm::vec2(20.0f, 0.0f);
    const float before = cloudCoverageAt(moving, 10.0f, 10.0f, 0.0f);
    const float after = cloudCoverageAt(moving, 10.0f, 10.0f, 45.0f);
    CHECK(before != after);
}

TEST_CASE("M7-06 time of day advances, wraps and can be paused")
{
    EnvironmentConfig config;
    config.startingHour = 23.5f;
    config.timeScale = 3600.0f; // one in-game hour per real second
    config.paused = false;
    EnvironmentSystem env(config);
    env.update(1.0f);
    CHECK(env.timeOfDay() > 0.0f);
    CHECK(env.timeOfDay() < 2.0f);

    env.setTimeOfDay(12.0f);
    env.setPaused(true);
    env.update(10.0f);
    CHECK(env.timeOfDay() == 12.0f);
    env.setPaused(false);
    env.update(0.25f);
    CHECK(env.timeOfDay() > 12.0f);
}

TEST_CASE("M7-06 weather transitions interpolate and preserve state")
{
    EnvironmentSystem env;
    const WeatherState clear = env.weather();
    const EnvironmentFrame clearFrame = env.frame();
    CHECK(clear.name == "Clear");
    CHECK(clearFrame.sunIntensity > 0.0f);

    env.setWeatherPreset("Rain", 10.0f);
    CHECK(env.isTransitioning());
    env.update(5.0f);
    CHECK(env.weather().rain > 0.1f);
    CHECK(env.weather().rain < 0.8f);
    const float midFog = env.weather().fogDensity;
    CHECK(midFog > clear.fogDensity);
    env.update(5.0f);
    CHECK(!env.isTransitioning());
    CHECK(env.weather().name == "Rain");
    CHECK(std::abs(env.weather().rain - 0.8f) < 1e-4f);

    env.setWeatherPreset("Snow", 2.0f);
    env.update(2.0f);
    CHECK(env.weather().snow > 0.8f);
    CHECK(env.weather().wetness > 0.0f);

    const std::uint64_t hash = env.stateHash();
    env.setTimeOfDay(4.0f);
    CHECK(env.stateHash() != hash);

    // An unknown preset is ignored rather than silently clearing the sky.
    const std::string before = env.weather().name;
    env.setWeatherPreset("NotAWeather", 1.0f);
    CHECK(env.weather().name == before);
}

TEST_CASE("M7-06 environment frame provides sky, fog and large-distance shadows")
{
    EnvironmentConfig config;
    config.startingHour = 12.0f;
    config.latitudeDegrees = 45.0f;
    config.dayOfYear = 172;
    EnvironmentSystem env(config);
    const EnvironmentFrame noon = env.frame();
    CHECK(noon.sun.aboveHorizon);
    CHECK(noon.sunIntensity > 2.0f);
    CHECK(glm::length(noon.lightDirection) > 0.99f);
    CHECK(glm::dot(noon.lightDirection, noon.sun.direction) < -0.99f);
    CHECK(noon.fogDensity >= 0.0f);
    CHECK(noon.skyZenith.b > noon.skyZenith.r);
    CHECK(noon.skyHorizon.b >= noon.skyHorizon.r);
    CHECK(noon.farShadows.cascadeCount == 4);
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(noon.farShadows.splits[i] > 0.0f);
        if (i > 0) {
            CHECK(noon.farShadows.splits[i] >= noon.farShadows.splits[i - 1]);
        }
    }
    CHECK(noon.farShadows.splits[3] == noon.farShadows.distanceMeters);
    CHECK(noon.farShadows.distanceMeters >= 2500.0f);
    CHECK(noon.farShadows.distanceMeters <= 3800.0f);

    env.setTimeOfDay(1.0f);
    const EnvironmentFrame night = env.frame();
    CHECK(!night.sun.aboveHorizon);
    CHECK(night.sunIntensity < 0.1f);
    CHECK(glm::length(night.skyZenith) > 0.0f);
    CHECK(night.farShadows.splits[3] >= 1200.0f);
}
