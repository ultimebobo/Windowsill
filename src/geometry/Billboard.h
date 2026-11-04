#pragma once
#include "core/PortalMath.h"
#include <span>

namespace ws
{
// Numeric copies only: never retain or update exterior scene nodes indoors.
struct BillboardStep
{
    Mat4 local;
    unsigned mode{~0u};
};
inline bool SupportedBillboard(unsigned mode)
{
    return mode == 1 || mode == 3;
}
inline Vec3 BillboardCross(Vec3 a, Vec3 b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline float BillboardDot(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline Vec3 BillboardScale(Vec3 a, float s)
{
    return {a.x * s, a.y * s, a.z * s};
}
inline bool BillboardUnit(Vec3& v)
{
    const float length = std::sqrt(BillboardDot(v, v));
    if (!std::isfinite(length) || length < 1e-6f)
    {
        return false;
    }
    v = BillboardScale(v, 1 / length);
    return true;
}
inline Mat4 FaceBillboard(Mat4 model, unsigned mode, Vec3 eye)
{
    if (!SupportedBillboard(mode))
    {
        return model;
    }
    Vec3 normal = TransformDirection(model, {0, 0, 1}), up = TransformDirection(model, {0, 1, 0});
    Vec3 target = eye - Transform(model, {});
    if (!BillboardUnit(normal) || !BillboardUnit(up))
    {
        return model;
    }
    if (mode == 1)
    {
        target = target - BillboardScale(up, BillboardDot(target, up));
    }
    if (!BillboardUnit(target))
    {
        return model;
    }
    const Vec3 authoredRight = BillboardCross(up, normal);
    Vec3 right = BillboardCross(up, target);
    if (!BillboardUnit(right))
    {
        // At the up-axis pole, facing does not define roll. Keep the authored
        // right axis in the facing plane instead of amplifying a tiny cross product.
        right = authoredRight - BillboardScale(target, BillboardDot(authoredRight, target));
        if (!BillboardUnit(right))
        {
            return model;
        }
    }
    const Vec3 facingUp = BillboardCross(target, right);
    // Constrain roll with the authored up axis. A shortest-arc normal rotation
    // can turn a raised, rear-facing flame upside down. Change the whole basis
    // instead, keeping scale, handedness, pivot and descendant offsets intact.
    for (unsigned column = 0; column < 3; ++column)
    {
        Vec3 v{model.m[0][column], model.m[1][column], model.m[2][column]};
        v = BillboardScale(right, BillboardDot(authoredRight, v)) +
            BillboardScale(facingUp, BillboardDot(up, v)) + BillboardScale(target, BillboardDot(normal, v));
        model.m[0][column] = v.x;
        model.m[1][column] = v.y;
        model.m[2][column] = v.z;
    }
    return model;
}
inline Mat4 BillboardModel(std::span<const BillboardStep> steps, Mat4 parent, Vec3 eye)
{
    for (const auto& step : steps)
    {
        parent = FaceBillboard(parent * step.local, step.mode, eye);
    }
    return parent;
}
} // namespace ws
