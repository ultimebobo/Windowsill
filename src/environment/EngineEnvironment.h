#pragma once
#include "environment/EnvironmentSource.h"

namespace ws
{
// Production adapter; all singleton and form lookups stay behind this boundary.
const EnvironmentSource& GameEnvironmentSource();
} // namespace ws
