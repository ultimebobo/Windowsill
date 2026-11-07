#pragma once
#include "core/PortalMath.h"
#include <algorithm>

namespace ws
{
inline unsigned ExteriorSampleScale(unsigned width, unsigned height, unsigned requested)
{
    // A 2x target in each dimension quadruples color and depth storage.
    constexpr unsigned maxDoubleDimension = 8192;
    constexpr unsigned autoPixelLimit = 1920 * 1080;
    if (requested == 1 || width > maxDoubleDimension || height > maxDoubleDimension)
    {
        return 1;
    }
    return requested == 2 || static_cast<unsigned long long>(width) * height <= autoPixelLimit ? 2 : 1;
}
inline Mat4 ShiftProjection(Mat4 matrix, float x, float y)
{
    for (unsigned i = 0; i < 4; ++i)
    {
        matrix.m[0][i] += x * matrix.m[3][i];
        matrix.m[1][i] += y * matrix.m[3][i];
    }
    return matrix;
}
// Perspective right/up axes are orthogonal to the forward (clip-W) axis. Their
// forward components encode lens shift. Restore the authored frustum's shift
// instead of guessing whether NiCamera already includes the engine's jitter.
inline bool StablePresentationProjection(const Mat4& camera, float left, float right, float bottom, float top,
                                         Mat4& presentation)
{
    if (!std::isfinite(left) || !std::isfinite(right) || !std::isfinite(bottom) || !std::isfinite(top) ||
        right <= left || top <= bottom)
    {
        return false;
    }
    for (const auto& row : camera.m)
    {
        for (float value : row)
        {
            if (!std::isfinite(value))
            {
                return false;
            }
        }
    }
    double length = 0, dx = 0, dy = 0;
    for (unsigned i = 0; i < 3; ++i)
    {
        length += double(camera.m[3][i]) * camera.m[3][i];
        dx += double(camera.m[0][i]) * camera.m[3][i];
        dy += double(camera.m[1][i]) * camera.m[3][i];
    }
    if (length < 0.000001)
    {
        return false;
    }
    const float x = float(dx / length) + (right + left) / (right - left);
    const float y = float(dy / length) + (top + bottom) / (top - bottom);
    if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 0.01f || std::abs(y) > 0.01f)
    {
        return false;
    }
    presentation = ShiftProjection(camera, -x, -y);
    return true;
}
} // namespace ws
