#pragma once
#include "core/PCH.h"
#include "environment/Environment.h"

namespace ws
{
inline Float4 AuthoredColor(RE::Color color)
{
    // Interpolate Skyrim record colors before the shader decodes the combined result.
    return {color.red / 255.f, color.green / 255.f, color.blue / 255.f, 0};
}
inline Float4 AuthoredColor(RE::NiColor color)
{
    return {SafeFloat(color.red, 0, 0, 64), SafeFloat(color.green, 0, 0, 64), SafeFloat(color.blue, 0, 0, 64),
            0};
}
} // namespace ws
