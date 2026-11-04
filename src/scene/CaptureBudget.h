#pragma once
#include "config/Config.h"
#include "scene/SceneTypes.h"

namespace ws
{
// Charges shared GPU resources once and reserves a bounded share for the skyline.
void RetainWithinBudget(Snapshot& snapshot, const Config& settings);
} // namespace ws
