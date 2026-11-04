#pragma once
#include "environment/EnvironmentSource.h"

namespace ws
{
// Chooses record/live colors, advances retained transitions, and derives lighting.
// The source supplies observations; this policy never modifies engine state.
Environment EvaluateEnvironment(const EnvironmentSource& source, const Environment& retained, float hour,
                                bool outdoors, WeatherTransition* transition = nullptr);
} // namespace ws
