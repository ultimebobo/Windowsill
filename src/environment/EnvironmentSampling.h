#pragma once
#include "scene/SceneTypes.h"

namespace ws
{
Environment SampleEnvironment(const Snapshot* exterior, float hour, WeatherTransition* transition = nullptr);
void SampleClouds(Frame& frame);
void SamplePrecipitation(Frame& frame);
double AnimationTime();
} // namespace ws
