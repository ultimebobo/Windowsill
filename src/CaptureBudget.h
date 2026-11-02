#pragma once
#include "Config.h"
#include "SceneTypes.h"

namespace ws
{
// Charges shared GPU resources once and reserves a bounded share for the skyline.
void RetainWithinBudget(Snapshot& snapshot, const Config& settings);
} // namespace ws
