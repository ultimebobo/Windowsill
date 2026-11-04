#pragma once
#include "environment/Environment.h"
#include <optional>

namespace ws
{
using TimeOfDayWeights = std::array<float, 4>;

struct SkyPalette
{
    Float4 upper, horizon, middle;
};
struct OutdoorLighting
{
    std::optional<Float4> solarAnchor;
    std::array<Float4, 6> directionalAmbient;
    Float4 sunlight;
};
// A value snapshot: engine pointers and resource ownership stay in the adapter.
struct WeatherObservation
{
    std::uint32_t current{}, previous{}, climate{};
    ClimateTiming timing;
    float blend{1}, gameHours{}, reinhardWhiteScale{1};
    bool engineWeather{}, freshColors{};
    TimeOfDayWeights engineTimeWeights{};
    SkyPalette palette;
    std::optional<OutdoorLighting> outdoorLighting;
    std::optional<Float4> precipitationWind;
};
class EnvironmentSource
{
  public:
    virtual ~EnvironmentSource() = default;
    // Called on the game thread. Returned values do not retain engine objects.
    virtual WeatherObservation Observe(const Environment& retained, float hour, bool outdoors) const = 0;
    // Unknown IDs return default lighting at the requested hour, with current == 0.
    virtual Environment EvaluateWeather(std::uint32_t weather, float hour,
                                        const TimeOfDayWeights& weights) const = 0;
};
} // namespace ws
