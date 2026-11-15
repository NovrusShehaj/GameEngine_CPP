// engine/include/world/environment.h
// M7-06 Sky and environment: physically based atmosphere, time of day,
// layered volumetric-style clouds, weather states, and large-distance sun
// shadows.
//
// The model is CPU-first so the headless server and the tests can advance the
// same environment as the client. The renderer consumes `EnvironmentFrame`:
// sun direction/colour, sky gradient, fog, cloud coverage/density, and the
// recommended far-shadow cascade splits. `EnvironmentRenderer` (non-headless)
// uploads the same values to the IBL and sky shaders.
#pragma once

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ge::world
{

struct AtmosphereParameters {
    float planetRadiusMeters = 6360000.0f;
    float atmosphereHeightMeters = 60000.0f;
    // Scattering coefficients per metre (clear-day Earth values).
    glm::vec3 rayleighScattering{5.5e-6f, 13.0e-6f, 22.4e-6f};
    float rayleighScaleHeightMeters = 8000.0f;
    glm::vec3 mieScattering{21.0e-6f};
    float mieScaleHeightMeters = 1200.0f;
    float mieAnisotropy = 0.76f;
    glm::vec3 ozoneAbsorption{0.0f, 0.0f, 0.0f};
    float groundAlbedo = 0.12f;
    float sunIntensity = 20.0f;
    // Altitude of the shading point above the planet surface.
    float viewAltitudeMeters = 100.0f;
};

struct SunPosition {
    // Unit vector from the surface toward the sun.
    glm::vec3 direction{0.0f, 1.0f, 0.0f};
    float elevationRadians = 1.5707963f;
    float azimuthRadians = 0.0f;
    float declinationRadians = 0.0f;
    bool aboveHorizon = true;
};

// `hours` is local solar time [0, 24). `latitudeDegrees` is north-positive.
// `dayOfYear` is 1..365. The model includes the Earth's axial tilt.
SunPosition computeSunPosition(float hours, float latitudeDegrees, int dayOfYear) noexcept;

// Single-scattering Rayleigh + Mie integral. Returns linear radiance (not
// tone-mapped). `viewDirection` and `sunDirection` point away from the viewer.
glm::vec3 atmosphereSkyRadiance(const AtmosphereParameters& atmosphere,
                                const glm::vec3& viewDirection,
                                const glm::vec3& sunDirection) noexcept;

// Transmittance from the ground toward the sun; useful for tinting the
// directional light (red at sunset, white at noon).
glm::vec3 atmosphereSunTransmittance(const AtmosphereParameters& atmosphere,
                                     const glm::vec3& sunDirection) noexcept;

struct CloudLayer {
    float altitudeMeters = 1800.0f;
    float thicknessMeters = 900.0f;
    // 0 = clear, 1 = fully covered.
    float coverage = 0.35f;
    float density = 0.5f;
    // Horizontal wind in metres/second.
    glm::vec2 wind{4.0f, 1.5f};
    float noiseScale = 1.0f / 900.0f;
    float detailScale = 1.0f / 220.0f;
    // Vertical shadow strength of this layer (0..1).
    float selfShadow = 0.4f;
};

// A named weather preset and the interpolated runtime state.
struct WeatherState {
    std::string name = "Clear";
    float cloudCoverage = 0.25f;
    float cloudDensity = 0.4f;
    float fogDensity = 0.0009f;
    float fogHeightFalloff = 0.05f;
    float windSpeed = 4.0f;
    float rain = 0.0f;
    float snow = 0.0f;
    float wetness = 0.0f;
    float temperatureCelsius = 16.0f;
    float sunIntensityMultiplier = 1.0f;
    float exposureEv100 = 0.0f;
};

// Approximate local cloud coverage at a world XZ position. Deterministic and
// continuous, so a shader can evaluate the same field per pixel.
float cloudCoverageAt(const CloudLayer& layer, float worldX, float worldZ,
                      float timeSeconds) noexcept;

struct FarShadowSettings {
    float distanceMeters = 3000.0f;
    std::uint32_t cascadeCount = 4;
    float lambda = 0.82f;
    std::array<float, 4> splits{60.0f, 320.0f, 1100.0f, 3000.0f};
};

struct EnvironmentFrame {
    float timeOfDayHours = 12.0f;
    SunPosition sun{};
    // Direction rays travel (from the sun toward the world), for a light.
    glm::vec3 lightDirection{0.0f, -1.0f, 0.0f};
    glm::vec3 sunColor{1.0f, 0.96f, 0.88f};
    float sunIntensity = 3.5f;
    glm::vec3 skyZenith{0.10f, 0.22f, 0.52f};
    glm::vec3 skyHorizon{0.62f, 0.73f, 0.90f};
    glm::vec3 groundColor{0.12f, 0.11f, 0.10f};
    glm::vec3 cloudColor{1.0f, 1.0f, 1.0f};
    glm::vec3 fogColor{0.58f, 0.68f, 0.82f};
    float cloudCoverage = 0.25f;
    float cloudDensity = 0.4f;
    float fogDensity = 0.0009f;
    float fogHeightFalloff = 0.05f;
    float rain = 0.0f;
    float snow = 0.0f;
    float wetness = 0.0f;
    glm::vec3 wind{4.0f, 0.0f, 1.5f};
    float exposureEv100 = 0.0f;
    FarShadowSettings farShadows{};
};

struct EnvironmentConfig {
    float latitudeDegrees = 45.0f;
    int dayOfYear = 172; // summer solstice in the northern hemisphere
    float startingHour = 12.0f;
    float dayLengthHours = 24.0f;
    // In-game seconds per real second. 60 means a full day in 24 minutes.
    float timeScale = 60.0f;
    bool paused = false;
    AtmosphereParameters atmosphere{};
    std::vector<CloudLayer> clouds;
};

class EnvironmentSystem
{
public:
    explicit EnvironmentSystem(EnvironmentConfig config = {});

    const EnvironmentConfig& config() const noexcept
    {
        return m_config;
    }
    EnvironmentConfig& config() noexcept
    {
        return m_config;
    }

    void setTimeOfDay(float hours) noexcept;
    float timeOfDay() const noexcept
    {
        return m_timeOfDay;
    }
    void setLatitude(float latitudeDegrees) noexcept;
    void setDayOfYear(int dayOfYear) noexcept;
    void setPaused(bool paused) noexcept
    {
        m_config.paused = paused;
    }
    bool paused() const noexcept
    {
        return m_config.paused;
    }

    // Advances time and the weather blend. Call once per frame (or fixed step).
    void update(float deltaSeconds);

    void setWeather(const WeatherState& target, float transitionSeconds);
    void setWeatherPreset(std::string_view preset, float transitionSeconds);
    const WeatherState& weather() const noexcept
    {
        return m_currentWeather;
    }
    const WeatherState& targetWeather() const noexcept
    {
        return m_targetWeather;
    }
    bool isTransitioning() const noexcept
    {
        return m_transitionRemaining > 0.0f;
    }
    static std::vector<WeatherState> weatherPresets();

    // The complete frame the renderer and gameplay read.
    EnvironmentFrame frame() const;
    // The frame at an explicit time, without mutating the system (tests).
    EnvironmentFrame frameAt(float hours) const;

    // Sun shadow splits, recomputed from the frame's sun elevation and the
    // configured maximum distance.
    FarShadowSettings farShadowSettings() const;

    // Deterministic state hash for save/load verification.
    std::uint64_t stateHash() const;

    // Complete environment state for a world save.
    struct SavedState {
        float timeOfDay = 12.0f;
        float elapsedSeconds = 0.0f;
        WeatherState current;
        WeatherState target;
        float transitionRemaining = 0.0f;
        float transitionDuration = 0.0f;
    };
    SavedState captureState() const;
    void restoreState(const SavedState& state);
    static WeatherState weatherFromName(std::string_view name, bool* found = nullptr);

private:
    void applyWeatherBlend();
    static WeatherState blend(const WeatherState& a, const WeatherState& b, float t);

    EnvironmentConfig m_config;
    float m_timeOfDay = 12.0f;
    WeatherState m_currentWeather;
    WeatherState m_targetWeather;
    WeatherState m_transitionStart;
    float m_transitionDuration = 0.0f;
    float m_transitionRemaining = 0.0f;
    float m_elapsedSeconds = 0.0f;
};

} // namespace ge::world
