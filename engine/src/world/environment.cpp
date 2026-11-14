// engine/src/world/environment.cpp
#include "world/environment.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string_view>

namespace ge::world
{
namespace
{

constexpr float kPi = 3.14159265358979323846f;

bool intersectSphere(const glm::dvec3& origin, const glm::dvec3& direction,
                     const glm::dvec3& center, double radius, double& t0, double& t1)
{
    const glm::dvec3 oc = origin - center;
    const double b = glm::dot(oc, direction);
    const double c = glm::dot(oc, oc) - radius * radius;
    const double discriminant = b * b - c;
    if (discriminant < 0.0) {
        return false;
    }
    const double root = std::sqrt(discriminant);
    t0 = -b - root;
    t1 = -b + root;
    return t1 > 0.0;
}


float rayleighPhase(float cosTheta)
{
    return (3.0f / (16.0f * kPi)) * (1.0f + cosTheta * cosTheta);
}

float miePhase(float cosTheta, float g)
{
    const float g2 = g * g;
    const float denom = std::pow(std::max(1.0f + g2 - 2.0f * g * cosTheta, 1.0e-4f), 1.5f);
    return (1.0f - g2) / (4.0f * kPi * denom);
}

std::uint32_t hashCell(std::int32_t x, std::int32_t z)
{
    std::uint32_t h = static_cast<std::uint32_t>(x) * 0x8DA6B343u ^
                      static_cast<std::uint32_t>(z) * 0xD8163841u;
    h ^= h >> 13u;
    h *= 0x85EBCA6Bu;
    h ^= h >> 16u;
    return h;
}

float hashToUnit(std::uint32_t h)
{
    return static_cast<float>(h & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

float valueNoise(float x, float z)
{
    const float fx = std::floor(x);
    const float fz = std::floor(z);
    const auto ix = static_cast<std::int32_t>(fx);
    const auto iz = static_cast<std::int32_t>(fz);
    const float tx = x - fx;
    const float tz = z - fz;
    const float sx = tx * tx * (3.0f - 2.0f * tx);
    const float sz = tz * tz * (3.0f - 2.0f * tz);
    const float a = hashToUnit(hashCell(ix, iz));
    const float b = hashToUnit(hashCell(ix + 1, iz));
    const float c = hashToUnit(hashCell(ix, iz + 1));
    const float d = hashToUnit(hashCell(ix + 1, iz + 1));
    return glm::mix(glm::mix(a, b, sx), glm::mix(c, d, sx), sz);
}

float fbm(float x, float z, int octaves)
{
    float sum = 0.0f;
    float amplitude = 0.5f;
    float frequency = 1.0f;
    for (int i = 0; i < octaves; ++i) {
        sum += valueNoise(x * frequency, z * frequency) * amplitude;
        frequency *= 2.03f;
        amplitude *= 0.5f;
    }
    return sum;
}

WeatherState makeWeather(std::string name, float cloudCoverage, float cloudDensity,
                         float fogDensity, float windSpeed, float rain, float snow,
                         float wetness, float temperature, float exposure)
{
    WeatherState w;
    w.name = std::move(name);
    w.cloudCoverage = cloudCoverage;
    w.cloudDensity = cloudDensity;
    w.fogDensity = fogDensity;
    w.windSpeed = windSpeed;
    w.rain = rain;
    w.snow = snow;
    w.wetness = wetness;
    w.temperatureCelsius = temperature;
    w.exposureEv100 = exposure;
    return w;
}

float smoothStep01(float t)
{
    t = glm::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

std::uint64_t hashBytes(std::uint64_t h, const void* data, std::size_t bytes)
{
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

} // namespace

SunPosition computeSunPosition(float hours, float latitudeDegrees, int dayOfYear) noexcept
{
    SunPosition result;
    const float latitude = glm::radians(glm::clamp(latitudeDegrees, -89.0f, 89.0f));
    const int day = glm::clamp(dayOfYear, 1, 365);
    const float dayAngle = (2.0f * kPi * static_cast<float>(day - 1)) / 365.0f;
    result.declinationRadians = 0.4093f * std::sin(dayAngle - 1.391f);
    const float hourAngle = (hours - 12.0f) * kPi / 12.0f;

    const float sinLat = std::sin(latitude);
    const float cosLat = std::cos(latitude);
    const float sinDec = std::sin(result.declinationRadians);
    const float cosDec = std::cos(result.declinationRadians);
    const float cosHour = std::cos(hourAngle);
    const float sinHour = std::sin(hourAngle);

    // +X = east, +Y = up, +Z = south.
    const glm::vec3 direction(-sinHour * cosDec,
                              sinLat * sinDec + cosLat * cosDec * cosHour,
                              sinLat * cosDec * cosHour - cosLat * sinDec);
    result.direction = glm::normalize(direction);
    result.elevationRadians = std::asin(glm::clamp(result.direction.y, -1.0f, 1.0f));
    result.azimuthRadians = std::atan2(result.direction.x, result.direction.z);
    result.aboveHorizon = result.direction.y > 0.0f;
    return result;
}

glm::vec3 atmosphereSkyRadiance(const AtmosphereParameters& atmosphere,
                                const glm::vec3& viewDirection,
                                const glm::vec3& sunDirection) noexcept
{
    const glm::dvec3 view = glm::normalize(glm::dvec3(viewDirection));
    const glm::dvec3 sun = glm::normalize(glm::dvec3(sunDirection));
    const double planetRadius = static_cast<double>(atmosphere.planetRadiusMeters);
    const double atmosphereRadius =
        planetRadius + static_cast<double>(atmosphere.atmosphereHeightMeters);
    const glm::dvec3 planetCenter(0.0, -planetRadius, 0.0);
    const glm::dvec3 camera(0.0, static_cast<double>(atmosphere.viewAltitudeMeters), 0.0);

    double atmosphereNear = 0.0;
    double atmosphereFar = 0.0;
    if (!intersectSphere(camera, view, planetCenter, atmosphereRadius, atmosphereNear,
                         atmosphereFar) ||
        atmosphereFar <= 0.0) {
        return glm::vec3(0.0f);
    }
    // The near intersection is behind the camera when it is inside the
    // atmosphere. Integrate only the segment in front of it.
    atmosphereNear = std::max(atmosphereNear, 0.0);

    double groundNear = 0.0;
    double groundFar = 0.0;
    if (intersectSphere(camera, view, planetCenter, planetRadius, groundNear, groundFar) &&
        groundNear > 0.0 && groundNear < atmosphereFar) {
        // Looking at the ground: a dim, sun-tinted surface, not a sky integral.
        const glm::dvec3 hit = camera + view * groundNear;
        double sunNear = 0.0;
        double sunFar = 0.0;
        const bool shadowed = intersectSphere(hit, sun, planetCenter, planetRadius, sunNear,
                                              sunFar) &&
                              sunNear > 0.0;
        const float lit = shadowed ? 0.08f : glm::clamp(static_cast<float>(sun.y), 0.0f, 1.0f);
        return glm::vec3(atmosphere.groundAlbedo * lit);
    }

    const glm::vec3 betaR = atmosphere.rayleighScattering;
    const glm::vec3 betaM = atmosphere.mieScattering;
    const double hr = std::max(1.0, static_cast<double>(atmosphere.rayleighScaleHeightMeters));
    const double hm = std::max(1.0, static_cast<double>(atmosphere.mieScaleHeightMeters));
    const float cosTheta = static_cast<float>(glm::dot(view, sun));
    const float phaseR = rayleighPhase(cosTheta);
    const float phaseM = miePhase(cosTheta, atmosphere.mieAnisotropy);

    const int viewSamples = 24;
    const int sunSamples = 10;
    glm::vec3 inScatter(0.0f);
    double accumulatedR = 0.0;
    double accumulatedM = 0.0;
    const double segment = (atmosphereFar - atmosphereNear) / viewSamples;

    for (int i = 0; i < viewSamples; ++i) {
        const double t = atmosphereNear + segment * (static_cast<double>(i) + 0.5);
        const glm::dvec3 p = camera + view * t;
        const double height = std::max(0.0, glm::length(p - planetCenter) - planetRadius);
        const double densityR = std::exp(-height / hr);
        const double densityM = std::exp(-height / hm);

        double sunNear = 0.0;
        double sunFar = 0.0;
        double sunODR = 0.0;
        double sunODM = 0.0;
        glm::vec3 sunTransmittance(0.0f);
        const bool planetBlocks =
            intersectSphere(p, sun, planetCenter, planetRadius, sunNear, sunFar) && sunNear > 0.0;
        if (!planetBlocks &&
            intersectSphere(p, sun, planetCenter, atmosphereRadius, sunNear, sunFar)) {
            sunNear = std::max(sunNear, 0.0);
            const double sunSegment = (sunFar - sunNear) / sunSamples;
            for (int j = 0; j < sunSamples; ++j) {
                const double st = sunNear + sunSegment * (static_cast<double>(j) + 0.5);
                const glm::dvec3 sp = p + sun * st;
                const double sh = std::max(0.0, glm::length(sp - planetCenter) - planetRadius);
                sunODR += std::exp(-sh / hr) * sunSegment;
                sunODM += std::exp(-sh / hm) * sunSegment;
            }
            sunTransmittance =
                glm::exp(-(betaR * static_cast<float>(sunODR) +
                           betaM * static_cast<float>(sunODM)));
        }

        const glm::vec3 viewTransmittance =
            glm::exp(-(betaR * static_cast<float>(accumulatedR) +
                       betaM * static_cast<float>(accumulatedM)));
        const glm::vec3 scatter = (betaR * static_cast<float>(densityR) * phaseR +
                                   betaM * static_cast<float>(densityM) * phaseM) *
                                  static_cast<float>(segment);
        inScatter += viewTransmittance * sunTransmittance * scatter;
        accumulatedR += densityR * segment;
        accumulatedM += densityM * segment;
    }

    const float sunStrength =
        atmosphere.sunIntensity * glm::clamp(static_cast<float>(sun.y) * 4.0f, 0.0f, 1.0f);
    glm::vec3 result = inScatter * sunStrength;
    // A small multiple-scattering ambient so a clear night is deep blue rather
    // than pure black.
    const float night = glm::clamp(1.0f - static_cast<float>(sun.y) * 3.0f, 0.0f, 1.0f);
    result += glm::vec3(0.0025f, 0.0045f, 0.0095f) * night;
    return glm::max(result, glm::vec3(0.0f));
}

glm::vec3 atmosphereSunTransmittance(const AtmosphereParameters& atmosphere,
                                     const glm::vec3& sunDirection) noexcept
{
    const glm::dvec3 sun = glm::normalize(glm::dvec3(sunDirection));
    const double planetRadius = static_cast<double>(atmosphere.planetRadiusMeters);
    const double atmosphereRadius =
        planetRadius + static_cast<double>(atmosphere.atmosphereHeightMeters);
    const glm::dvec3 planetCenter(0.0, -planetRadius, 0.0);
    const glm::dvec3 camera(0.0, static_cast<double>(atmosphere.viewAltitudeMeters), 0.0);
    if (sun.y <= 0.0) {
        return glm::vec3(0.0f);
    }
    double near = 0.0;
    double far = 0.0;
    if (!intersectSphere(camera, sun, planetCenter, atmosphereRadius, near, far)) {
        return glm::vec3(1.0f);
    }
    near = std::max(near, 0.0);
    const double hr = std::max(1.0, static_cast<double>(atmosphere.rayleighScaleHeightMeters));
    const double hm = std::max(1.0, static_cast<double>(atmosphere.mieScaleHeightMeters));
    const int samples = 16;
    const double segment = (far - near) / samples;
    double odR = 0.0;
    double odM = 0.0;
    for (int i = 0; i < samples; ++i) {
        const double t = near + segment * (static_cast<double>(i) + 0.5);
        const glm::dvec3 p = camera + sun * t;
        const double height = std::max(0.0, glm::length(p - planetCenter) - planetRadius);
        odR += std::exp(-height / hr) * segment;
        odM += std::exp(-height / hm) * segment;
    }
    return glm::exp(-(atmosphere.rayleighScattering * static_cast<float>(odR) +
                      atmosphere.mieScattering * static_cast<float>(odM)));
}

float cloudCoverageAt(const CloudLayer& layer, float worldX, float worldZ,
                      float timeSeconds) noexcept
{
    const float windX = layer.wind.x * timeSeconds;
    const float windZ = layer.wind.y * timeSeconds;
    const float scale = std::max(layer.noiseScale, 1.0e-6f);
    const float base = fbm((worldX + windX) * scale, (worldZ + windZ) * scale, 5);
    const float detail = fbm((worldX + windX * 0.4f) * layer.detailScale,
                             (worldZ + windZ * 0.4f) * layer.detailScale, 3);
    const float field = glm::clamp(base * 0.75f + detail * 0.25f, 0.0f, 1.0f);
    const float threshold = glm::clamp(1.0f - layer.coverage, 0.0f, 0.999f);
    const float shaped = glm::smoothstep(threshold, std::min(threshold + 0.25f, 1.0f), field);
    return glm::clamp(shaped * layer.density, 0.0f, 1.0f);
}

EnvironmentSystem::EnvironmentSystem(EnvironmentConfig config) : m_config(std::move(config))
{
    m_timeOfDay = glm::clamp(m_config.startingHour, 0.0f, 24.0f);
    if (m_config.clouds.empty()) {
        m_config.clouds.resize(2);
        m_config.clouds[0].altitudeMeters = 1400.0f;
        m_config.clouds[0].coverage = 0.35f;
        m_config.clouds[0].density = 0.45f;
        m_config.clouds[1].altitudeMeters = 3200.0f;
        m_config.clouds[1].coverage = 0.55f;
        m_config.clouds[1].density = 0.35f;
        m_config.clouds[1].wind = glm::vec2(2.0f, 0.8f);
        m_config.clouds[1].noiseScale = 1.0f / 1600.0f;
    }
    m_currentWeather = makeWeather("Clear", 0.3f, 0.45f, 0.0009f, 4.0f, 0.0f, 0.0f, 0.0f,
                                   16.0f, 0.0f);
    m_targetWeather = m_currentWeather;
    m_transitionStart = m_currentWeather;
    // The configured cloud layers define the clear-sky coverage baseline.
    float coverage = 0.0f;
    for (const CloudLayer& layer : m_config.clouds) {
        coverage = std::max(coverage, layer.coverage);
    }
    m_currentWeather.cloudCoverage = coverage;
    m_targetWeather.cloudCoverage = coverage;
    m_transitionStart.cloudCoverage = coverage;
}

void EnvironmentSystem::setTimeOfDay(float hours) noexcept
{
    m_timeOfDay = std::fmod(hours, 24.0f);
    if (m_timeOfDay < 0.0f) {
        m_timeOfDay += 24.0f;
    }
}

void EnvironmentSystem::setLatitude(float latitudeDegrees) noexcept
{
    m_config.latitudeDegrees = glm::clamp(latitudeDegrees, -89.0f, 89.0f);
}

void EnvironmentSystem::setDayOfYear(int dayOfYear) noexcept
{
    m_config.dayOfYear = glm::clamp(dayOfYear, 1, 365);
}

void EnvironmentSystem::update(float deltaSeconds)
{
    if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0f) {
        return;
    }
    m_elapsedSeconds += deltaSeconds;
    if (!m_config.paused) {
        m_timeOfDay += deltaSeconds * m_config.timeScale / 3600.0f;
        m_timeOfDay = std::fmod(m_timeOfDay, 24.0f);
        if (m_timeOfDay < 0.0f) {
            m_timeOfDay += 24.0f;
        }
    }
    if (m_transitionRemaining > 0.0f) {
        m_transitionRemaining = std::max(0.0f, m_transitionRemaining - deltaSeconds);
        applyWeatherBlend();
    }
}

void EnvironmentSystem::setWeather(const WeatherState& target, float transitionSeconds)
{
    m_transitionStart = m_currentWeather;
    m_targetWeather = target;
    m_transitionDuration = std::max(0.0f, transitionSeconds);
    m_transitionRemaining = m_transitionDuration;
    if (m_transitionDuration <= 0.0f) {
        m_currentWeather = target;
        m_transitionRemaining = 0.0f;
    }
}

void EnvironmentSystem::setWeatherPreset(std::string_view preset, float transitionSeconds)
{
    for (const WeatherState& p : weatherPresets()) {
        if (p.name == preset) {
            setWeather(p, transitionSeconds);
            return;
        }
    }
}

void EnvironmentSystem::applyWeatherBlend()
{
    if (m_transitionRemaining <= 0.0f) {
        m_currentWeather = m_targetWeather;
        return;
    }
    const float progress =
        1.0f - m_transitionRemaining / std::max(m_transitionDuration, 1.0e-4f);
    m_currentWeather = blend(m_transitionStart, m_targetWeather, smoothStep01(progress));
}

WeatherState EnvironmentSystem::blend(const WeatherState& a, const WeatherState& b, float t)
{
    WeatherState result = b;
    result.name = t >= 0.5f ? b.name : a.name;
    result.cloudCoverage = glm::mix(a.cloudCoverage, b.cloudCoverage, t);
    result.cloudDensity = glm::mix(a.cloudDensity, b.cloudDensity, t);
    result.fogDensity = glm::mix(a.fogDensity, b.fogDensity, t);
    result.fogHeightFalloff = glm::mix(a.fogHeightFalloff, b.fogHeightFalloff, t);
    result.windSpeed = glm::mix(a.windSpeed, b.windSpeed, t);
    result.rain = glm::mix(a.rain, b.rain, t);
    result.snow = glm::mix(a.snow, b.snow, t);
    result.wetness = glm::mix(a.wetness, b.wetness, t);
    result.temperatureCelsius = glm::mix(a.temperatureCelsius, b.temperatureCelsius, t);
    result.sunIntensityMultiplier =
        glm::mix(a.sunIntensityMultiplier, b.sunIntensityMultiplier, t);
    result.exposureEv100 = glm::mix(a.exposureEv100, b.exposureEv100, t);
    return result;
}

std::vector<WeatherState> EnvironmentSystem::weatherPresets()
{
    return {
        makeWeather("Clear", 0.25f, 0.35f, 0.0008f, 3.0f, 0.0f, 0.0f, 0.0f, 18.0f, 0.0f),
        makeWeather("Cloudy", 0.55f, 0.55f, 0.0012f, 5.0f, 0.0f, 0.0f, 0.05f, 15.0f, -0.2f),
        makeWeather("Overcast", 0.9f, 0.8f, 0.0022f, 7.0f, 0.0f, 0.0f, 0.2f, 12.0f, -0.5f),
        makeWeather("Rain", 0.95f, 0.9f, 0.006f, 9.0f, 0.8f, 0.0f, 0.85f, 10.0f, -0.9f),
        makeWeather("Storm", 1.0f, 1.0f, 0.012f, 18.0f, 1.0f, 0.0f, 1.0f, 8.0f, -1.2f),
        makeWeather("Fog", 0.7f, 0.7f, 0.03f, 1.0f, 0.0f, 0.0f, 0.4f, 7.0f, -0.7f),
        makeWeather("Snow", 0.9f, 0.85f, 0.01f, 6.0f, 0.0f, 0.9f, 0.3f, -3.0f, -0.4f),
    };
}

FarShadowSettings EnvironmentSystem::farShadowSettings() const
{
    FarShadowSettings settings;
    const float nearDistance = 40.0f;
    const float farDistance = 3000.0f;
    for (std::uint32_t i = 0; i < settings.cascadeCount && i < settings.splits.size(); ++i) {
        const float fraction = static_cast<float>(i + 1) /
                               static_cast<float>(settings.cascadeCount);
        const float logarithmic = nearDistance * std::pow(farDistance / nearDistance, fraction);
        const float uniform = nearDistance + (farDistance - nearDistance) * fraction;
        settings.splits[i] = glm::mix(uniform, logarithmic, settings.lambda);
    }
    // Higher sun means a longer useful shadow reach; low sun is limited by the
    // horizon and grazing angles.
    const SunPosition sun =
        computeSunPosition(m_timeOfDay, m_config.latitudeDegrees, m_config.dayOfYear);
    const float elevation = glm::clamp(sun.elevationRadians, 0.0f, 1.2f);
    settings.distanceMeters =
        glm::clamp(1200.0f + elevation * 2600.0f, 1200.0f, 3800.0f);
    for (float& split : settings.splits) {
        split = std::min(split, settings.distanceMeters);
    }
    settings.splits[settings.cascadeCount - 1] = settings.distanceMeters;
    return settings;
}

EnvironmentFrame EnvironmentSystem::frame() const
{
    return frameAt(m_timeOfDay);
}

EnvironmentFrame EnvironmentSystem::frameAt(float hours) const
{
    EnvironmentFrame frame;
    frame.timeOfDayHours = hours;
    frame.sun = computeSunPosition(hours, m_config.latitudeDegrees, m_config.dayOfYear);
    frame.lightDirection = -frame.sun.direction;

    const AtmosphereParameters& atmosphere = m_config.atmosphere;
    glm::vec3 sunTransmittance(0.0f);
    if (frame.sun.aboveHorizon) {
        sunTransmittance = atmosphereSunTransmittance(atmosphere, frame.sun.direction);
    }
    frame.sunColor = glm::clamp(sunTransmittance, glm::vec3(0.0f), glm::vec3(1.0f));
    const float elevation = glm::clamp(frame.sun.elevationRadians, 0.0f, 1.5707963f);
    frame.sunIntensity = 3.5f * std::sin(elevation) * m_currentWeather.sunIntensityMultiplier;
    if (!frame.sun.aboveHorizon) {
        frame.sunIntensity = 0.02f;
        frame.sunColor = glm::vec3(0.35f, 0.45f, 0.8f);
    }

    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const glm::vec3 horizonDir =
        frame.sun.aboveHorizon ? glm::normalize(glm::vec3(frame.sun.direction.x, 0.04f,
                                                         frame.sun.direction.z))
                               : glm::normalize(glm::vec3(-frame.sun.direction.x, 0.04f,
                                                          -frame.sun.direction.z));
    frame.skyZenith = atmosphereSkyRadiance(atmosphere, up, frame.sun.direction);
    frame.skyHorizon = atmosphereSkyRadiance(atmosphere, horizonDir, frame.sun.direction);
    const float overcast = glm::clamp(m_currentWeather.cloudCoverage, 0.0f, 1.0f);
    const float cloudLight = glm::clamp(0.85f - overcast * 0.45f, 0.25f, 0.85f);
    frame.skyZenith = glm::mix(frame.skyZenith, glm::vec3(0.18f, 0.20f, 0.24f) * cloudLight,
                               overcast * 0.7f);
    frame.skyHorizon = glm::mix(frame.skyHorizon, glm::vec3(0.45f, 0.47f, 0.50f) * cloudLight,
                                overcast * 0.65f);
    frame.groundColor = glm::vec3(atmosphere.groundAlbedo) *
                        (0.35f + 0.65f * glm::clamp(frame.sun.direction.y, 0.0f, 1.0f));
    frame.cloudColor = glm::mix(glm::vec3(1.0f), glm::vec3(0.55f, 0.57f, 0.60f), overcast);
    frame.cloudColor *= glm::mix(glm::vec3(0.25f, 0.28f, 0.36f),
                                 glm::vec3(1.0f, 0.96f, 0.92f),
                                 glm::clamp(frame.sun.direction.y * 4.0f, 0.0f, 1.0f));
    frame.cloudCoverage = overcast;
    frame.cloudDensity = m_currentWeather.cloudDensity;
    frame.fogDensity = m_currentWeather.fogDensity;
    frame.fogHeightFalloff = m_currentWeather.fogHeightFalloff;
    frame.fogColor = glm::mix(frame.skyHorizon, glm::vec3(0.58f, 0.62f, 0.68f),
                              m_currentWeather.rain * 0.3f + m_currentWeather.snow * 0.3f);
    frame.rain = m_currentWeather.rain;
    frame.snow = m_currentWeather.snow;
    frame.wetness = m_currentWeather.wetness;
    frame.wind = glm::vec3(m_currentWeather.windSpeed, 0.0f, m_currentWeather.windSpeed * 0.35f);
    frame.exposureEv100 = m_currentWeather.exposureEv100;
    frame.farShadows = farShadowSettings();
    return frame;
}

EnvironmentSystem::SavedState EnvironmentSystem::captureState() const
{
    return {m_timeOfDay, m_elapsedSeconds, m_currentWeather, m_targetWeather,
            m_transitionRemaining, m_transitionDuration};
}

void EnvironmentSystem::restoreState(const SavedState& state)
{
    m_timeOfDay = std::fmod(state.timeOfDay, 24.0f);
    if (m_timeOfDay < 0.0f) {
        m_timeOfDay += 24.0f;
    }
    m_elapsedSeconds = state.elapsedSeconds;
    m_currentWeather = state.current;
    m_targetWeather = state.target;
    m_transitionRemaining = std::max(0.0f, state.transitionRemaining);
    m_transitionDuration = std::max(0.0f, state.transitionDuration);
    if (m_transitionRemaining <= 0.0f) {
        m_currentWeather = m_targetWeather;
    }
}

WeatherState EnvironmentSystem::weatherFromName(std::string_view name, bool* found)
{
    if (found != nullptr) {
        *found = false;
    }
    for (const WeatherState& preset : weatherPresets()) {
        if (preset.name == name) {
            if (found != nullptr) {
                *found = true;
            }
            return preset;
        }
    }
    return {};
}

std::uint64_t EnvironmentSystem::stateHash() const
{    std::uint64_t h = 1469598103934665603ull;
    h = hashBytes(h, &m_timeOfDay, sizeof(m_timeOfDay));
    h = hashBytes(h, &m_config.latitudeDegrees, sizeof(m_config.latitudeDegrees));
    h = hashBytes(h, &m_config.dayOfYear, sizeof(m_config.dayOfYear));
    h = hashBytes(h, m_currentWeather.name.data(), m_currentWeather.name.size());
    h = hashBytes(h, &m_currentWeather.cloudCoverage, sizeof(m_currentWeather.cloudCoverage));
    h = hashBytes(h, &m_currentWeather.fogDensity, sizeof(m_currentWeather.fogDensity));
    h = hashBytes(h, &m_currentWeather.rain, sizeof(m_currentWeather.rain));
    h = hashBytes(h, &m_currentWeather.snow, sizeof(m_currentWeather.snow));
    h = hashBytes(h, &m_currentWeather.wetness, sizeof(m_currentWeather.wetness));
    return h;
}

} // namespace ge::world
