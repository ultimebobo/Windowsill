// Replay retained transform hierarchies and skin palettes without live scene nodes.
#pragma once
#include "geometry/AnimationTiming.h"
#include "geometry/Billboard.h"
#include <memory>
#include <utility>
#include <vector>

namespace ws
{
inline constexpr unsigned maxSkinBones = 80;
inline constexpr unsigned maxMotionNodes = 512;

struct TransformSample
{
    Vec3 position{};
    std::array<float, 4> rotation{1, 0, 0, 0};
    float scale{1};
};

struct TransformTrack
{
    unsigned cycle{};
    float begin{}, end{}, phase{}, frequency{1};
    double captureDelay{};
    std::vector<TransformSample> samples;

    // Interpolate position, scale, and the shortest arc between sampled rotations.
    Mat4 LocalAt(double elapsed) const
    {
        const auto [index, t] =
            AnimationSamples(cycle, begin, end, phase, frequency, elapsed - captureDelay, samples.size());
        const auto& a = samples[index];
        const auto& b = samples[index + 1];
        float dot = 0;
        for (unsigned i = 0; i < a.rotation.size(); ++i)
        {
            dot += a.rotation[i] * b.rotation[i];
        }
        std::array<float, 4> rotation{};
        float norm = 0;
        for (unsigned i = 0; i < rotation.size(); ++i)
        {
            rotation[i] = std::lerp(a.rotation[i], std::copysign(1.f, dot) * b.rotation[i], t);
            norm += rotation[i] * rotation[i];
        }
        const float inverse = 1 / std::sqrt(norm);
        const auto [w, x, y, z] = rotation;
        const float scale = std::lerp(a.scale, b.scale, t);
        const float k = 2 * scale * inverse * inverse;
        return {{{scale - k * (y * y + z * z), k * (x * y - w * z), k * (x * z + w * y),
                  std::lerp(a.position.x, b.position.x, t)},
                 {k * (x * y + w * z), scale - k * (x * x + z * z), k * (y * z - w * x),
                  std::lerp(a.position.y, b.position.y, t)},
                 {k * (x * z - w * y), k * (y * z + w * x), scale - k * (x * x + y * y),
                  std::lerp(a.position.z, b.position.z, t)},
                 {0, 0, 0, 1}}};
    }
};

struct MotionNode
{
    Mat4 local{};
    std::shared_ptr<const TransformTrack> track;
    unsigned parent{~0u}, billboard{~0u};
};

struct SkinBone
{
    Mat4 skinToBone{};
    unsigned node{};
    Vec3 center{};
    float radius{};
};

struct ObjectMotion
{
    // Parents precede children. Root steps are already in exterior world coordinates.
    std::vector<MotionNode> nodes;
    std::vector<SkinBone> bones;
    Vec3 localCenter{};
    float localRadius{};
};

// Compute the absolute scale of a retained uniform-scale transform.
inline float UniformScale(const Mat4& model)
{
    return std::sqrt(Distance2(TransformDirection(model, {1, 0, 0}), {}));
}

// Bound a skinned mesh by merging the animated bone spheres from its partition.
inline std::pair<Vec3, float> SkinBounds(const ObjectMotion& motion, std::span<const Mat4> transforms)
{
    const auto& first = motion.bones.front();
    const Vec3 center = Transform(transforms[first.node], first.center);
    float radius = 0;
    for (const auto& bone : motion.bones)
    {
        const auto& model = transforms[bone.node];
        radius = std::max(radius, std::sqrt(Distance2(Transform(model, bone.center), center)) +
                                      UniformScale(model) * bone.radius);
    }
    return {center, radius};
}

// Evaluate a single chain from its captured parent through the mesh or billboard.
inline Mat4 EvaluateRigid(const ObjectMotion& motion, Mat4 model, Vec3 eye, double elapsed)
{
    for (const auto& node : motion.nodes)
    {
        const auto local = node.track ? node.track->LocalAt(elapsed) : node.local;
        model = FaceBillboard(model * local, node.billboard, eye);
    }
    return model;
}

// Evaluate the transforms once in parent order, in the coordinate system of anchor.
inline void EvaluateMotion(const ObjectMotion& motion, Mat4 anchor, Vec3 eye, double elapsed,
                           std::span<Mat4> transforms)
{
    for (std::size_t i = 0; i < motion.nodes.size(); ++i)
    {
        const auto& node = motion.nodes[i];
        const auto local = node.track ? node.track->LocalAt(elapsed) : node.local;
        const auto& parent = node.parent == ~0u ? anchor : transforms[node.parent];
        transforms[i] = FaceBillboard(parent * local, node.billboard, eye);
    }
}

// Build a partition-local palette from the sampled world transforms and inverse bind matrices.
inline void EvaluateSkin(const ObjectMotion& motion, std::span<Mat4> palette,
                         std::span<const Mat4> transforms)
{
    for (std::size_t i = 0; i < motion.bones.size(); ++i)
    {
        const auto& bone = motion.bones[i];
        palette[i] = transforms[bone.node] * bone.skinToBone;
    }
}
} // namespace ws
