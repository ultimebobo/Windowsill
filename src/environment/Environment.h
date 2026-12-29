// Define exterior environment data and the constants shared by the renderer and shaders.
#pragma once
#include "geometry/TerrainCoverage.h"
#include "core/PortalMath.h"
#include <algorithm>
#include <array>
#include <cstdint>

namespace ws
{
struct Float4
{
    float x{}, y{}, z{}, w{};
};
inline Float4 Mix(Float4 a, Float4 b, float t)
{
    return {std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t), std::lerp(a.z, b.z, t), std::lerp(a.w, b.w, t)};
}
struct ClimateTiming
{
    float sunriseBegin{6}, sunriseEnd{8}, sunsetBegin{18}, sunsetEnd{20};
};
inline ClimateTiming ValidTiming(ClimateTiming t)
{
    return 0 <= t.sunriseBegin && t.sunriseBegin < t.sunriseEnd && t.sunriseEnd <= t.sunsetBegin &&
                   t.sunsetBegin < t.sunsetEnd && t.sunsetEnd <= 24
               ? t
               : ClimateTiming{};
}
inline std::array<float, 4> TimeWeights(float hour, ClimateTiming timing)
{
    if (!std::isfinite(hour))
    {
        hour = 12;
    }
    hour = std::fmod(std::fmod(hour, 24.0f) + 24.0f, 24.0f);
    timing = ValidTiming(timing);
    const float dawn = (timing.sunriseBegin + timing.sunriseEnd) * 0.5f,
                dusk = (timing.sunsetBegin + timing.sunsetEnd) * 0.5f;
    const float keys[]{0,    timing.sunriseBegin, dawn, timing.sunriseEnd, timing.sunsetBegin,
                       dusk, timing.sunsetEnd,    24};
    const unsigned colors[]{3, 3, 0, 1, 1, 2, 3, 3};
    std::array<float, 4> weights{};
    for (unsigned i = 0; i < 7; ++i)
    {
        if (hour >= keys[i] && hour <= keys[i + 1] && keys[i + 1] > keys[i])
        {
            const float t = (hour - keys[i]) / (keys[i + 1] - keys[i]);
            weights[colors[i]] += 1 - t;
            weights[colors[i + 1]] += t;
            return weights;
        }
    }
    weights[3] = 1;
    return weights;
}
template <class T> inline T Weighted(const std::array<T, 4>& values, const std::array<float, 4>& weights)
{
    T result{};
    for (unsigned i = 0; i < 4; ++i)
    {
        result += values[i] * weights[i];
    }
    return result;
}
inline Float4 Weighted(const std::array<Float4, 4>& values, const std::array<float, 4>& weights)
{
    Float4 r{};
    for (unsigned i = 0; i < 4; ++i)
    {
        r.x += values[i].x * weights[i];
        r.y += values[i].y * weights[i];
        r.z += values[i].z * weights[i];
        r.w += values[i].w * weights[i];
    }
    return r;
}
inline float SafeFloat(float v, float fallback, float lo, float hi)
{
    return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}
inline float ParticleWeatherWeight(float blend, bool outgoing, unsigned fade)
{
    blend = SafeFloat(blend, 1, 0, 1);
    const float threshold = std::min(fade, 255u) / 255.f;
    return outgoing ? (threshold > 0 ? std::clamp(1 - blend / threshold, 0.f, 1.f) : (blend <= 0 ? 1.f : 0.f))
                    : (threshold < 1 ? std::clamp((blend - threshold) / (1 - threshold), 0.f, 1.f)
                                     : (blend >= 1 ? 1.f : 0.f));
}
inline float WrapHour(float hour)
{
    return std::isfinite(hour) ? std::fmod(std::fmod(hour, 24.0f) + 24.0f, 24.0f) : 12.0f;
}
// Include the night segment so non-twelve-hour climates wrap continuously.
inline float SolarPhase(float hour, ClimateTiming timing)
{
    timing = ValidTiming(timing);
    const float rise = (timing.sunriseBegin + timing.sunriseEnd) * 0.5f;
    const float set = (timing.sunsetBegin + timing.sunsetEnd) * 0.5f;
    const float day = SafeFloat(set - rise, 12, 1, 23), t = WrapHour(hour - rise);
    return t < day ? t / day * 3.14159265f : 3.14159265f + (t - day) / (24 - day) * 3.14159265f;
}
inline Float4 SolarDirection(float hour, ClimateTiming timing, Float4 anchor = {1, 0, 0, 6},
                             bool anchored = false)
{
    // Infer a changed tilt from the observed outdoor sun, including Sky Sync.
    float y = 0.08715574f, z = 0.9961947f, offset = 0;
    if (anchored && std::isfinite(anchor.x) && std::isfinite(anchor.y) && std::isfinite(anchor.z) &&
        std::isfinite(anchor.w))
    {
        const float yz = std::hypot(anchor.y, anchor.z);
        if (yz > 0.1f)
        {
            const float sign = anchor.z < 0 ? -1.f : 1.f;
            y = anchor.y / yz * sign;
            z = anchor.z / yz * sign;
        }
        offset = std::atan2(anchor.y * y + anchor.z * z, anchor.x) - SolarPhase(anchor.w, timing);
    }
    const float phase = SolarPhase(hour, timing) + offset;
    return {std::cos(phase), std::sin(phase) * y, std::sin(phase) * z, 0};
}
// Finish an in-flight blend when Sky freezes indoors. Absolute game hours
// handle waiting and sleep. Never invent subsequent random weather or alter Sky.
struct WeatherTransition
{
    std::uint32_t current{}, previous{};
    float observed{1}, progress{1}, rate{1}, lastHours{};
    bool initialized{};
    float Update(std::uint32_t now, std::uint32_t old, float blend, float hours, bool live)
    {
        blend = SafeFloat(blend, 1, 0, 1);
        if (!initialized || now != current || old != previous || !std::isfinite(hours) || hours < lastHours)
        {
            *this = {now, old, blend, blend, 1, hours, true};
            return progress;
        }
        const float elapsed = hours - lastHours;
        if (blend != observed)
        {
            if (elapsed > 0.00001f && blend > observed)
            {
                rate = SafeFloat((blend - observed) / elapsed, rate, 0.05f, 120);
            }
            progress = blend;
            observed = blend;
        }
        else if (live)
        {
            progress = blend;
        }
        else if (now && old && now != old)
        {
            progress = std::min(1.f, progress + std::max(0.f, elapsed) * rate);
        }
        lastHours = hours;
        return progress;
    }
};
inline Mat4 DirectionalShadowView(Vec3 center, Float4 light, float radius, unsigned resolution)
{
    const float length = std::sqrt(light.x * light.x + light.y * light.y + light.z * light.z);
    if (!std::isfinite(length) || length < 0.001f || radius <= 0 || !resolution)
    {
        return {};
    }
    Vec3 l{light.x / length, light.y / length, light.z / length};
    const Vec3 guide = std::abs(l.z) > 0.99f ? Vec3{0, 1, 0} : Vec3{0, 0, 1};
    Vec3 right{guide.y * l.z - guide.z * l.y, guide.z * l.x - guide.x * l.z, guide.x * l.y - guide.y * l.x};
    const float r = std::sqrt(Distance2(right, {}));
    right = {right.x / r, right.y / r, right.z / r};
    const Vec3 up{l.y * right.z - l.z * right.y, l.z * right.x - l.x * right.z,
                  l.x * right.y - l.y * right.x};
    const auto dot = [](Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    const float texel = 2 * radius / resolution;
    auto m = Mat4::Identity();
    m.m[0][0] = right.x / radius;
    m.m[0][1] = right.y / radius;
    m.m[0][2] = right.z / radius;
    m.m[1][0] = up.x / radius;
    m.m[1][1] = up.y / radius;
    m.m[1][2] = up.z / radius;
    m.m[0][3] = -std::round(dot(right, center) / texel) * texel / radius;
    m.m[1][3] = -std::round(dot(up, center) / texel) * texel / radius;
    m.m[2][0] = -l.x / (2 * radius);
    m.m[2][1] = -l.y / (2 * radius);
    m.m[2][2] = -l.z / (2 * radius);
    m.m[2][3] = 0.5f + dot(l, center) / (2 * radius);
    return m;
}
inline bool SameHour(float a, float b)
{
    if (!std::isfinite(a) || !std::isfinite(b))
    {
        return false;
    }
    return std::abs(std::remainder(a - b, 24.0f)) < 0.02f;
}
inline std::array<float, 4> ColorTimeWeights(unsigned first, unsigned second, const float* blend,
                                             std::array<float, 4> fallback)
{
    if (first >= 4 || second >= 4 || !std::isfinite(blend[0]) || !std::isfinite(blend[1]) || blend[0] < 0 ||
        blend[1] < 0 || std::abs(blend[0] + blend[1] - 1) > 0.001f)
    {
        return fallback;
    }
    std::array<float, 4> weights{};
    weights[first] += blend[0];
    weights[second] += blend[1];
    return weights;
}
struct Environment
{
    Float4 upper{0.15f, 0.15f, 0.15f, 0}, lower{0.2f, 0.2f, 0.2f, 0};
    Float4 fogColor{0.2f, 0.2f, 0.2f, 0}, fog{10000, 50000, 1, 1};
    Float4 sunlight{0.5f, 0.5f, 0.5f, 0}, ambient{0.2f, 0.2f, 0.2f, 0};
    Float4 sunDirection{0, 0, 1, 0};
    Float4 lightDirection{0, 0, 1, 0}, sunDisk{};
    Float4 solarAnchor{1, 0, 0, 6};
    std::array<Float4, 6> directionalAmbient{}; // +X, -X, +Y, -Y, +Z, -Z in exterior axes
    Float4 imageSpace{1, 0, 1, 1};              // sunlight scale, additive sky scale, saturation, brightness
    Float4 imageGrade{1, 0, 1, 0};              // contrast, tint amount, Reinhard white coefficient, unused
    Float4 imageTint{1, 1, 1, 0};
    Float4 fogNear{}, skyMiddle{};
    Float4 precipitation{};     // rain, snow, cloud coverage, night weight
    Float4 precipitationWind{}; // retained exterior wind velocity in game units/second
    float hour{12}, weatherBlend{1};
    std::uint32_t current{}, previous{}, climate{};
    std::array<float, 4> timeWeights{};
    bool engineWeather{}, engineColors{}, engineSun{}, directionalLighting{};
};
struct alignas(16) RenderParams
{
    Mat4 model{Mat4::Identity()}, view{Mat4::Identity()}, inverseView{Mat4::Identity()},
        skyBasis{Mat4::Identity()};
    Float4 settings{1.0f, 0.65f, 0.25f,
                    0.4f}; // brightness, source glass tint, reflection strength, distortion pixels
    Float4 viewport{};     // inverse target dimensions, depth tolerance, UV present
    Float4 uvTransform{1, 1, 0, 0};
    Float4 material{}; // normal map, environment map, aperture mode, diffuse SRV is sRGB
    Float4 camera{};   // xyz, animation seconds
    Float4 upper{}, lower{}, fogColor{}, fog{}, sunlight{}, ambient{}, sunDirection{}, precipitation{};
    Float4 glass{0.96f, 0.18f, 0.15f, 0}; // transmission, roughness, normal strength, legacy cutoff
    Float4 quality{};     // debug view, vertex colors present, reciprocal interior scale, linear output
    Float4 reflection{0.04f, 0.04f, 0.04f, 0.35f}; // interior ambient fallback RGB, original glass opacity
    Float4 surface{-1, 4, 1, 0};    // alpha-test threshold (-1 disables), comparison, material alpha
    std::array<Float4, 4> clouds{}; // opacity, UV speed x/y, enabled
    std::array<Float4, 4> cloudColors{};
    Mat4 hostVolume{};     // mapped interior world -> normalized exterior host bounds
    Float4 hostClipping{}; // LOD proxy clipping, reserved
    std::array<Float4, 6> directionalAmbient{};
    Float4 imageSpace{1, 0, 1, 1}, imageGrade{1, 0, 1, 0}, imageTint{1, 1, 1, 0};
    Float4 lightDirection{0, 0, 1, 0}, sunDisk{};
    Float4 fogNear{}, skyMiddle{};
    Mat4 shadowView{Mat4::Identity()};
    Float4 shadow{}; // enabled, inverse map size, depth bias, directional ambient enabled
    Float4 effect{}; // effect shader, palette color, palette alpha, color scale
    Float4 tint{1, 1, 1, 1};
    Float4 detail{}; // model-space normals, landscape normal swizzle, LOD noise, ignore vertex opacity
    Mat4 previousShadowView{Mat4::Identity()};
    float shadowBlend{1};  // interpolation between completed shadow maps
    float sceneOriginX{};  // horizontal color and depth origin for a packed stereo eye
    float reservedSceneConstants[2]{};
    Float4 exteriorDepth{}; // near plane, reversed projection, independent exterior view, scene output
    std::array<float, 4> exteriorClipPlane{}; // room-space plane facing out from the exterior facade
    Float4 depthJitter{};   // depth UV offset and active depth width/height (zero uses the full texture)
    Float4 particleShape{}, particleMotion{}, particleAtlas{}, particleVolume{}, particleVelocity{},
        particleCenter{};
    Float4 apertureCenter{}; // Room-space center and estimated aperture half height.
    Float4 apertureRight{};  // Room-space tangent and estimated aperture half width.
    Float4 waterDeep{}, waterShallow{}, waterReflection{}, waterLighting{};
    std::array<Float4, 3> waterLayers{}; // frequency, normal strength, wrapped scroll x/y
    Float4 stainedGlass{0.75f, 1, 0, 0}; // original stained glass opacity, room reveal blend
    Float4 landscapeLayers{};            // enabled, diffuse slots, sRGB slots, normal slots
    Mat4 terrainLODWorld{Mat4::Identity()}; // original outdoor model transform, before window mapping
    Float4 terrainLODRange{};               // captured outdoor loaded-region center XY and half extents
    Float4 projectedParameters{}, projectedColor{}, projectedTiling{}, projectedFlags{};
    TerrainCoverage terrainCoverage;
};
static_assert(sizeof(RenderParams) % 16 == 0);
} // namespace ws
