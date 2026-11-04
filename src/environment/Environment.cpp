#include "environment/EnvironmentSampling.h"
#include "environment/EnvironmentPolicy.h"
#include "environment/EngineEnvironment.h"
#include "environment/EngineWeatherLayers.h"

namespace ws
{
Environment SampleEnvironment(const Snapshot* exterior, float hour, WeatherTransition* transition)
{
    const auto retained = exterior ? exterior->environment : Environment{};
    return EvaluateEnvironment(GameEnvironmentSource(), retained, hour, !exterior, transition);
}
void SampleClouds(Frame& frame)
{
    SampleCloudLayers(frame, GameCloudSource(), GameWeatherTextures());
}
void SamplePrecipitation(Frame& frame)
{
    SampleWeatherParticles(frame, GamePrecipitationSource(), GameWeatherTextures());
}
} // namespace ws
