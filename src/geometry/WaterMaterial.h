// Store outdoor water parameters and advance each wrapped normal-map layer.
#pragma once
#include "environment/Environment.h"
#include <numbers>

namespace ws
{
struct WaterMaterial
{
    Float4 deep{}, shallow{}, reflection{};
    Float4 lighting{};              // Fresnel floor, sun specular power, sparkle strength, vertex depth
    std::array<Float4, 3> layers{}; // spatial frequency, normal strength, scroll speed x/y
    std::array<std::array<float, 2>, 3> phases{};
    bool useVertexUV{};
};

// Convert the water record's bearing and cycles per second to a UV velocity.
inline std::array<float, 2> WaterScrollVelocity(float degrees, float speed)
{
    const float angle = degrees * (std::numbers::pi_v<float> / 180.f);
    return {std::sin(angle) * speed, std::cos(angle) * speed};
}

// Convert authored velocities to wrapped UV offsets without losing long-session precision.
inline std::array<Float4, 3> WaterLayersAt(const WaterMaterial& water, double time)
{
    auto layers = water.layers;
    for (std::size_t i = 0; i < layers.size(); ++i)
    {
        auto& layer = layers[i];
        layer.z =
            static_cast<float>(std::fmod(water.phases[i][0] + static_cast<double>(layer.z) * time, 1.0));
        layer.w =
            static_cast<float>(std::fmod(water.phases[i][1] + static_cast<double>(layer.w) * time, 1.0));
    }
    return layers;
}
} // namespace ws
