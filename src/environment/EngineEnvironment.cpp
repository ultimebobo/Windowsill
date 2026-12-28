// Read outdoor weather, lighting, and precipitation from the live scene.
#include "environment/EngineEnvironment.h"
#include "environment/EngineColors.h"
#include "core/EngineClass.h"
#include "core/ProcessLifetime.h"
#include <RE/B/BSParticleShaderProperty.h>
#include <RE/B/BSParticleShaderCubeEmitter.h>
#include <RE/P/Precipitation.h>

namespace ws
{
namespace
{
ClimateTiming ReadClimateTiming(RE::TESClimate* climate)
{
    if (!climate)
    {
        return {};
    }
    return {climate->timing.sunrise.begin / 6.0f, climate->timing.sunrise.end / 6.0f,
            climate->timing.sunset.begin / 6.0f, climate->timing.sunset.end / 6.0f};
}
Float4 WeatherColor(RE::TESWeather* weather, unsigned type, const std::array<float, 4>& weights)
{
    std::array<Float4, 4> colors;
    for (unsigned i = 0; i < 4; ++i)
    {
        colors[i] = AuthoredColor(weather->colorData[type][i]);
    }
    return Weighted(colors, weights);
}
void ReadDirectionalLighting(Environment& environment, const RE::TESWeather& weather,
                             const TimeOfDayWeights& weights)
{
    for (unsigned time = 0; time < 4; ++time)
    {
        const auto& directional = weather.directionalAmbientLightingColors[time].directional;
        const RE::Color colors[]{directional.x.max, directional.x.min, directional.y.max,
                                 directional.y.min, directional.z.max, directional.z.min};
        for (unsigned axis = 0; axis < 6; ++axis)
        {
            const auto color = AuthoredColor(colors[axis]);
            auto& ambient = environment.directionalAmbient[axis];
            ambient.x += color.x * weights[time];
            ambient.y += color.y * weights[time];
            ambient.z += color.z * weights[time];
        }
        const auto* image = weather.imageSpaces[time];
        const auto& data = image ? image->data : RE::ImageSpaceBaseData{};
        const Float4 space = image ? Float4{SafeFloat(data.hdr.sunlightScale, 1, 0, 64),
                                            SafeFloat(data.hdr.skyScale, 0, 0, 16),
                                            SafeFloat(data.cinematic.saturation, 1, 0, 4),
                                            SafeFloat(data.cinematic.brightness, 1, 0, 16)}
                                   : Float4{1, 0, 1, 1};
        const Float4 grade =
            image ? Float4{SafeFloat(data.cinematic.contrast, 1, 0, 4), SafeFloat(data.tint.amount, 0, 0, 1),
                           SafeFloat(data.hdr.white, 1, 0, 64), 0}
                  : Float4{1, 0, 1, 0};
        const auto tint = image ? AuthoredColor(data.tint.color) : Float4{1, 1, 1, 0};
        environment.imageSpace.x += space.x * weights[time];
        environment.imageSpace.y += space.y * weights[time];
        environment.imageSpace.z += space.z * weights[time];
        environment.imageSpace.w += space.w * weights[time];
        environment.imageGrade.x += grade.x * weights[time];
        environment.imageGrade.y += grade.y * weights[time];
        environment.imageGrade.z += grade.z * weights[time];
        environment.imageTint.x += tint.x * weights[time];
        environment.imageTint.y += tint.y * weights[time];
        environment.imageTint.z += tint.z * weights[time];
    }
}
Environment EvaluateWeatherRecord(RE::TESWeather* weather, float hour, const std::array<float, 4>& weights)
{
    Environment environment;
    environment.hour = hour;
    if (!weather)
    {
        return environment;
    }
    environment.current = weather->GetFormID();
    using ColorType = RE::TESWeather::ColorTypes;
    environment.upper = WeatherColor(weather, ColorType::kSkyUpper, weights);
    environment.lower = WeatherColor(weather, ColorType::kHorizon, weights);
    environment.fogColor = WeatherColor(weather, ColorType::kFogFar, weights);
    environment.sunlight = WeatherColor(weather, ColorType::kSunlight, weights);
    environment.ambient = WeatherColor(weather, ColorType::kAmbient, weights);
    environment.fogNear = WeatherColor(weather, ColorType::kFogNear, weights);
    environment.skyMiddle = WeatherColor(weather, ColorType::kSkyLower, weights);
    environment.sunDisk = WeatherColor(weather, ColorType::kSun, weights);
    environment.directionalLighting = true;
    environment.imageSpace = {};
    environment.imageGrade = {};
    environment.imageTint = {};
    ReadDirectionalLighting(environment, *weather, weights);
    const auto& fog = weather->fogData;
    const float day = 1 - weights[3];
    environment.fog = {SafeFloat(std::lerp(fog.nightNear, fog.dayNear, day), 10000, 0, 1e7f),
                       SafeFloat(std::lerp(fog.nightFar, fog.dayFar, day), 50000, 1, 1e7f),
                       SafeFloat(std::lerp(fog.nightPower, fog.dayPower, day), 1, 0.01f, 16),
                       SafeFloat(std::lerp(fog.nightMax, fog.dayMax, day), 1, 0, 1)};
    environment.fog.y = std::max(environment.fog.x + 1, environment.fog.y);
    using WeatherFlag = RE::TESWeather::WeatherDataFlag;
    environment.precipitation = {weather->data.flags.any(WeatherFlag::kRainy) ? 1.0f : 0.0f,
                                 weather->data.flags.any(WeatherFlag::kSnow) ? 1.0f : 0.0f,
                                 weather->data.flags.any(WeatherFlag::kRainy, WeatherFlag::kSnow) ? 0.95f
                                 : weather->data.flags.any(WeatherFlag::kCloudy)                  ? 0.75f
                                                                                                  : 0.2f,
                                 weights[3]};
    const float wind = weather->data.windSpeed / 255.f * 500;
    const float angle = static_cast<std::uint8_t>(weather->data.windDirection) / 256.f * 6.2831853f;
    environment.precipitationWind = {std::cos(angle) * wind, std::sin(angle) * wind, 0, 0};
    return environment;
}

// Use live wind from a compatible rain or snow emitter when one is present.
std::optional<Float4> ReadPrecipitationWind(RE::Sky* sky)
{
    if (!sky || !sky->precip || !sky->precip->currentPrecip)
    {
        return {};
    }
    auto* geometry = sky->precip->currentPrecip.get();
    auto* property = netimmerse_cast<RE::BSParticleShaderProperty*>(
        geometry->GetGeometryRuntimeData().shaderProperty.get());
    if (!property)
    {
        return {};
    }
    using EmitterType = RE::BSParticleShaderEmitter::EMITTER_TYPE;
    for (const auto& emitter : property->particleEmitters)
    {
        if (!emitter ||
            (emitter->emitterType != EmitterType::kRain && emitter->emitterType != EmitterType::kSnow))
        {
            continue;
        }
        const auto* cubeEmitter = CheckedEngineCast<RE::BSParticleShaderCubeEmitter>(emitter.get());
        if (!cubeEmitter)
        {
            continue;
        }
        const auto wind = cubeEmitter->windVelocity;
        if (std::isfinite(wind.x) && std::isfinite(wind.y) && std::isfinite(wind.z))
        {
            return Float4{wind.x, wind.y, wind.z, 0};
        }
        break;
    }
    return {};
}
std::optional<OutdoorLighting> ReadOutdoorLighting(RE::Sky* sky, float hour)
{
    if (!sky || !sky->sun || !sky->sun->root || !sky->root)
    {
        return {};
    }
    OutdoorLighting lighting;
    const auto delta = sky->sun->root->world.translate - sky->root->world.translate;
    const float length = std::sqrt(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
    if (std::isfinite(length) && length > 0.01f)
    {
        lighting.solarAnchor = Float4{delta.x / length, delta.y / length, delta.z / length, hour};
    }
    for (unsigned axis = 0; axis < lighting.directionalAmbient.size(); ++axis)
    {
        lighting.directionalAmbient[axis] = AuthoredColor(sky->directionalAmbientColors[axis / 2][axis % 2]);
    }
    lighting.sunlight = AuthoredColor(sky->skyColor[RE::TESWeather::ColorTypes::kSunlight]);
    return lighting;
}
void ReadLivePalette(WeatherObservation& observation, RE::Sky& sky, RE::TESWeather* weather, float hour)
{
    RE::Sky::COLOR_BLEND colors{};
    RE::TESWeather::ColorTime first{}, second{};
    sky.FillColorBlend(colors, weather, 1.0f, first, second);
    observation.engineTimeWeights =
        ColorTimeWeights(first, second, colors.blend, TimeWeights(hour, observation.timing));
    using ColorType = RE::TESWeather::ColorTypes;
    observation.palette = {AuthoredColor(sky.skyColor[ColorType::kSkyUpper]),
                           AuthoredColor(sky.skyColor[ColorType::kHorizon]),
                           AuthoredColor(sky.skyColor[ColorType::kSkyLower])};
}
class EngineEnvironmentSource final : public EnvironmentSource
{
  public:
    WeatherObservation Observe(const Environment& retained, float hour, bool outdoors) const override
    {
        auto* sky = RE::Sky::GetSingleton();
        auto* climate = outdoors ? (sky ? sky->currentClimate : nullptr)
                                 : RE::TESForm::LookupByID<RE::TESClimate>(retained.climate);
        const bool matching =
            sky && (outdoors || (climate && sky->currentClimate == climate) || sky->overrideWeather);
        auto* current = matching && sky->currentWeather
                            ? sky->currentWeather
                            : RE::TESForm::LookupByID<RE::TESWeather>(retained.current);
        auto* previous = matching && sky->currentWeather
                             ? sky->lastWeather
                             : RE::TESForm::LookupByID<RE::TESWeather>(retained.previous);
        WeatherObservation observation;
        observation.current = current ? current->GetFormID() : 0;
        observation.previous = previous ? previous->GetFormID() : 0;
        observation.climate = climate ? climate->GetFormID() : 0;
        observation.timing = ReadClimateTiming(climate);
        observation.blend = SafeFloat(
            matching && sky->currentWeather ? sky->currentWeatherPct : retained.weatherBlend, 1, 0, 1);
        observation.engineWeather = matching && sky->currentWeather;
        auto* calendar = RE::Calendar::GetSingleton();
        observation.gameHours = calendar ? calendar->GetHoursPassed() : hour;
        observation.freshColors =
            matching && current && SameHour(hour, sky->currentGameHour) &&
            (sky->mode.get() == RE::Sky::Mode::kFull || sky->mode.get() == RE::Sky::Mode::kSkyDomeOnly);
        if (observation.freshColors)
        {
            ReadLivePalette(observation, *sky, current, hour);
        }
        if (outdoors)
        {
            observation.precipitationWind = ReadPrecipitationWind(sky);
            if (observation.freshColors)
            {
                observation.outdoorLighting = ReadOutdoorLighting(sky, hour);
            }
        }
        if (auto* scale = RE::GetINISetting("fReinhardWhiteScale:Display"))
        {
            observation.reinhardWhiteScale = scale->GetFloat();
        }
        return observation;
    }
    Environment EvaluateWeather(std::uint32_t id, float hour, const TimeOfDayWeights& weights) const override
    {
        return EvaluateWeatherRecord(RE::TESForm::LookupByID<RE::TESWeather>(id), hour, weights);
    }
};
} // namespace
const EnvironmentSource& GameEnvironmentSource()
{
    return ProcessLifetime<EngineEnvironmentSource>();
}
} // namespace ws
