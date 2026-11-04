#include "TestSupport.h"
#include "environment/EnvironmentPolicy.h"
#include "environment/AnimationClock.h"
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace
{
using namespace ws;
using test::Require;
void RequireNear(float actual, float expected, const char* message)
{
    Require(std::abs(actual - expected) < 0.0001f, message);
}
class RecordedEnvironment final : public EnvironmentSource
{
  public:
    WeatherObservation observation;
    Environment current, previous;
    mutable TimeOfDayWeights lastWeights{};
    mutable float observedHour{};
    mutable bool observedOutdoors{};
    mutable unsigned evaluations{};
    WeatherObservation Observe(const Environment&, float hour, bool outdoors) const override
    {
        observedHour = hour;
        observedOutdoors = outdoors;
        return observation;
    }
    Environment EvaluateWeather(std::uint32_t id, float hour, const TimeOfDayWeights& weights) const override
    {
        lastWeights = weights;
        ++evaluations;
        Environment result;
        if (id && id == current.current)
        {
            result = current;
        }
        else if (id && id == previous.current)
        {
            result = previous;
        }
        result.hour = hour;
        return result;
    }
};
RecordedEnvironment MakeTransition()
{
    RecordedEnvironment source;
    source.observation.current = source.current.current = 100;
    source.observation.previous = source.previous.current = 50;
    source.observation.climate = 200;
    source.observation.blend = 0.25f;
    source.observation.gameHours = 400;
    source.current.directionalLighting = source.previous.directionalLighting = true;
    return source;
}
void CheckRecordBlending()
{
    auto source = MakeTransition();
    Float4 Environment::* fields[]{&Environment::upper,         &Environment::lower,
                                   &Environment::fogColor,      &Environment::fog,
                                   &Environment::sunlight,      &Environment::ambient,
                                   &Environment::precipitation, &Environment::precipitationWind,
                                   &Environment::sunDisk,       &Environment::fogNear,
                                   &Environment::skyMiddle,     &Environment::imageSpace,
                                   &Environment::imageGrade,    &Environment::imageTint};
    for (unsigned index = 0; index < std::size(fields); ++index)
    {
        source.current.*fields[index] = {float(index + 1), 20, 30, 40};
        source.previous.*fields[index] = {};
    }
    for (unsigned axis = 0; axis < 6; ++axis)
    {
        source.current.directionalAmbient[axis] = {float(axis + 1), 2, 3, 0};
        source.previous.directionalAmbient[axis] = {};
    }
    auto environment = EvaluateEnvironment(source, {}, 12, false);
    for (unsigned index = 0; index < std::size(fields); ++index)
    {
        const auto value = environment.*fields[index];
        RequireNear(value.x, (index + 1) * 0.25f, "a weather field did not blend between records");
        RequireNear(value.y, 5, "a weather color channel lost its weight");
        RequireNear(value.w, 10, "a weather parameter's fourth component was lost");
    }
    for (unsigned axis = 0; axis < 6; ++axis)
    {
        RequireNear(environment.directionalAmbient[axis].x, (axis + 1) * 0.25f,
                    "directional ambient did not blend");
    }
    Require(environment.current == 100 && environment.previous == 50 && environment.climate == 200,
            "weather identity was lost");
    Require(source.lastWeights == TimeWeights(12, {}), "record evaluation did not use the requested hour");
    source.observation.previous = source.observation.current;
    source.evaluations = 0;
    EvaluateEnvironment(source, {}, 12, false);
    Require(source.evaluations == 1, "the same weather record was blended twice");
}
void CheckLivePaletteAndOutdoorReference()
{
    auto source = MakeTransition();
    source.observation.freshColors = source.observation.engineWeather = true;
    source.observation.engineTimeWeights = {1, 0, 0, 0};
    source.observation.palette = {{9, 8, 7, 0}, {6, 5, 4, 0}, {3, 2, 1, 0}};
    source.current.fog = source.previous.fog = {10, 20, 1, 0.5f};
    source.current.sunlight = source.previous.sunlight = {0.25f, 0.5f, 0.75f, 0};
    source.current.imageGrade.z = source.previous.imageGrade.z = 2;
    source.observation.reinhardWhiteScale = 3;
    source.observation.precipitationWind = Float4{40, 50, 60, 0};
    OutdoorLighting outdoors;
    outdoors.solarAnchor = Float4{0, 1, 0, 12};
    outdoors.sunlight = {4, 5, 6, 0};
    outdoors.directionalAmbient.fill({7, 8, 9, 0});
    source.observation.outdoorLighting = outdoors;
    Environment retained;
    retained.current = 100;
    retained.solarAnchor = {1, 0, 0, 6};
    retained.engineSun = true;
    retained.precipitationWind = {7, 8, 9, 0};

    const auto interior = EvaluateEnvironment(source, retained, 12, false);
    Require(interior.engineColors && interior.engineWeather && interior.upper.x == 9 &&
                interior.lower.x == 6 && interior.skyMiddle.x == 3,
            "fresh engine sky colors were ignored");
    Require(interior.fog.x == 10 && interior.sunlight.x == 0.25f,
            "indoor observations replaced exterior fog or sunlight");
    Require(interior.solarAnchor.x == 1 && interior.precipitationWind.x == 7,
            "indoor observations changed retained exterior sun or wind");
    Require(interior.imageGrade.z == 6 && source.lastWeights[0] == 1,
            "image-space scale or live color timing was lost");

    const auto exterior = EvaluateEnvironment(source, retained, 12, true);
    Require(exterior.solarAnchor.y == 1 && exterior.precipitationWind.x == 40 && exterior.sunlight.x == 4,
            "outdoor observations did not update sun, wind and directional lighting");
    Require(exterior.directionalAmbient[5].x == 7, "outdoor directional ambient was not captured");
    RequireNear(exterior.sunDirection.y, 1, "solar direction did not follow the outdoor anchor");
    Require(exterior.lightDirection.z >= 0, "nocturnal directional light fell below the horizon");
}
void CheckFrozenAndLiveWeather()
{
    auto source = MakeTransition();
    source.observation.blend = 0.2f;
    source.observation.gameHours = 100;
    source.observation.freshColors = true;
    source.observation.engineTimeWeights = {1, 0, 0, 0};
    source.observation.palette.upper = {9, 0, 0, 0};
    source.current.upper = {1, 0, 0, 0};
    source.previous.upper = {};
    WeatherTransition transition;
    const auto captured = EvaluateEnvironment(source, {}, 12, true, &transition);
    RequireNear(captured.weatherBlend, 0.2f, "live capture advanced weather prematurely");
    source.observation.gameHours = 100.5f;
    const auto frozen = EvaluateEnvironment(source, captured, 12, false, &transition);
    RequireNear(frozen.weatherBlend, 0.7f, "frozen interior weather did not finish its retained transition");
    Require(!frozen.engineColors && source.lastWeights == TimeWeights(12, {}),
            "stale live colors were used after the retained blend advanced");
    RequireNear(frozen.upper.x, 0.7f, "record colors did not follow the advanced weather blend");
    source.observation.blend = 0.8f;
    source.observation.gameHours = 100.6f;
    const auto live = EvaluateEnvironment(source, captured, 12, false, &transition);
    RequireNear(live.weatherBlend, 0.8f, "changed engine weather did not take precedence");
    Require(live.engineColors && live.upper.x == 9, "fresh live colors did not resume with engine weather");
    source.observation.gameHours = 90;
    source.observation.blend = 0.4f;
    RequireNear(EvaluateEnvironment(source, captured, 12, false, &transition).weatherBlend, 0.4f,
                "clock rewind retained obsolete transition progress");
}
void CheckMissingWeatherAndClock()
{
    RecordedEnvironment source;
    source.observation.blend = std::numeric_limits<float>::quiet_NaN();
    source.observation.reinhardWhiteScale = std::numeric_limits<float>::infinity();
    const auto missing = EvaluateEnvironment(source, {}, -12, false);
    Require(missing.current == 0 && missing.hour == 12 && source.observedHour == 12 &&
                missing.weatherBlend == 1,
            "missing weather or invalid blend did not preserve the fallback");
    Require(missing.imageGrade.z == 1 && !missing.engineColors,
            "invalid white scale contaminated default lighting");
    using namespace std::chrono;
    const AnimationClock::TimePoint start{};
    AnimationClock clock(start);
    Require(clock.Advance(start + seconds(1), false, false, 2) == 2, "game speed was ignored");
    clock.Advance(start + seconds(2), true, false, 1);
    Require(clock.Advance(start + seconds(10), true, false, 1) == 2, "paused time advanced animation");
    Require(clock.Advance(start + seconds(11), false, false, 1) == 3, "resuming caught up paused time");
    clock.Advance(start + seconds(20), false, true, 1);
    Require(clock.Advance(start + seconds(21), false, false, 0.5f) == 3.5,
            "frozen time accumulated on resume");
    Require(clock.Advance(start + seconds(22), false, false, std::numeric_limits<float>::quiet_NaN()) == 4.5,
            "invalid speed did not use normal playback");
    Require(clock.Advance(start + seconds(23), false, false, -1) == 4.5, "negative speed reversed animation");
}
} // namespace
int main()
{
    try
    {
        return test::Run({
            {"record blending", [&] { CheckRecordBlending(); }},
            {"live sky and outdoor reference", [&] { CheckLivePaletteAndOutdoorReference(); }},
            {"frozen/live weather precedence", [&] { CheckFrozenAndLiveWeather(); }},
            {"fallbacks and animation clock", [&] { CheckMissingWeatherAndClock(); }},
        });
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
