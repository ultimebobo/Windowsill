// Read exterior environment state and the shared gameplay animation clock.
#pragma once
#include "scene/SceneTypes.h"

namespace ws
{
// Resolve current exterior weather and lighting at the given hour.
Environment SampleEnvironment(const Snapshot* exterior, float hour, WeatherTransition* transition = nullptr);
// Populate the frame's cloud layers from its environment.
void SampleClouds(Frame& frame);
// Populate the frame's precipitation layers from its environment.
void SamplePrecipitation(Frame& frame);
// Sample time without advancing animation while the scene is suspended.
double AnimationTime(bool suspended = false);
} // namespace ws
