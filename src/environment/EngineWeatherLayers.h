#pragma once
#include "environment/WeatherLayers.h"

namespace ws
{
const CloudSource& GameCloudSource();
const PrecipitationSource& GamePrecipitationSource();
const WeatherTextureSource& GameWeatherTextures();
} // namespace ws
