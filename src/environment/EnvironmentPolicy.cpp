#include "environment/EnvironmentPolicy.h"

namespace ws
{
namespace
{
void BlendWeather(Environment& current, const Environment& previous, float blend)
{
    current.upper = Mix(previous.upper, current.upper, blend);
    current.lower = Mix(previous.lower, current.lower, blend);
    current.fogColor = Mix(previous.fogColor, current.fogColor, blend);
    current.fog = Mix(previous.fog, current.fog, blend);
    current.sunlight = Mix(previous.sunlight, current.sunlight, blend);
    current.ambient = Mix(previous.ambient, current.ambient, blend);
    current.precipitation = Mix(previous.precipitation, current.precipitation, blend);
    current.precipitationWind = Mix(previous.precipitationWind, current.precipitationWind, blend);
    current.sunDisk = Mix(previous.sunDisk, current.sunDisk, blend);
    current.fogNear = Mix(previous.fogNear, current.fogNear, blend);
    current.skyMiddle = Mix(previous.skyMiddle, current.skyMiddle, blend);
    for (unsigned axis = 0; axis < current.directionalAmbient.size(); ++axis)
    {
        current.directionalAmbient[axis] =
            Mix(previous.directionalAmbient[axis], current.directionalAmbient[axis], blend);
    }
    current.imageSpace = Mix(previous.imageSpace, current.imageSpace, blend);
    current.imageGrade = Mix(previous.imageGrade, current.imageGrade, blend);
    current.imageTint = Mix(previous.imageTint, current.imageTint, blend);
}
float ResolveWeatherBlend(const WeatherObservation& observation, bool outdoors, WeatherTransition* transition)
{
    const float blend = SafeFloat(observation.blend, 1, 0, 1);
    if (!transition)
    {
        return blend;
    }
    return transition->Update(observation.current, observation.previous, blend, observation.gameHours,
                              outdoors);
}
void ApplyOutdoorReference(Environment& environment, const Environment& retained,
                           const WeatherObservation& observation, bool outdoors, bool freshColors)
{
    environment.solarAnchor = retained.solarAnchor;
    environment.engineSun = retained.engineSun;
    if (!outdoors && environment.current == retained.current)
    {
        environment.precipitationWind = retained.precipitationWind;
    }
    if (outdoors && observation.precipitationWind)
    {
        environment.precipitationWind = *observation.precipitationWind;
    }

    // Indoor north rotation and room lighting must not change the exterior reference.
    if (outdoors && freshColors && observation.outdoorLighting)
    {
        const auto& lighting = *observation.outdoorLighting;
        if (lighting.solarAnchor)
        {
            environment.solarAnchor = *lighting.solarAnchor;
            environment.engineSun = true;
        }
        environment.directionalAmbient = lighting.directionalAmbient;
        environment.sunlight = lighting.sunlight;
    }
}
} // namespace
Environment EvaluateEnvironment(const EnvironmentSource& source, const Environment& retained, float hour,
                                bool outdoors, WeatherTransition* transition)
{
    hour = WrapHour(hour);
    const auto observation = source.Observe(retained, hour, outdoors);
    const float engineBlend = SafeFloat(observation.blend, 1, 0, 1);
    const float blend = ResolveWeatherBlend(observation, outdoors, transition);
    const bool useLiveColors = observation.freshColors && std::abs(blend - engineBlend) < 0.0001f;
    const auto weights =
        useLiveColors ? observation.engineTimeWeights : TimeWeights(hour, observation.timing);

    auto environment = source.EvaluateWeather(observation.current, hour, weights);
    environment.timeWeights = weights;
    if (observation.current && observation.previous && observation.previous != observation.current &&
        blend < 1)
    {
        const auto previous = source.EvaluateWeather(observation.previous, hour, weights);
        BlendWeather(environment, previous, blend);
    }
    if (useLiveColors)
    {
        // Sky-dome interiors can supply sky colors while their ambient/fog belong to the room.
        environment.upper = observation.palette.upper;
        environment.lower = observation.palette.horizon;
        environment.skyMiddle = observation.palette.middle;
        environment.engineColors = true;
    }
    // Outdoor directional observations remain valid even if a retained blend advanced.
    ApplyOutdoorReference(environment, retained, observation, outdoors, observation.freshColors);
    environment.sunDirection =
        SolarDirection(hour, observation.timing, environment.solarAnchor, environment.engineSun);
    environment.lightDirection = environment.sunDirection;
    environment.lightDirection.z = std::abs(environment.lightDirection.z);
    environment.imageGrade.z *= SafeFloat(observation.reinhardWhiteScale, 1, 0, 64);
    environment.weatherBlend = blend;
    environment.previous = observation.previous;
    environment.climate = observation.climate;
    environment.engineWeather = observation.engineWeather;
    return environment;
}
} // namespace ws
