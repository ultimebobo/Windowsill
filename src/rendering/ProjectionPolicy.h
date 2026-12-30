// Size the window passes and reconstruct Skyrim's perspective projection.
#pragma once
#include "core/PortalMath.h"
#include "environment/Environment.h"
#include <algorithm>

namespace ws
{
// Resolve the top-left scene viewport for both resized textures and subrect rendering.
inline unsigned SceneViewportExtent(unsigned textureExtent, unsigned screenExtent, float resolutionRatio)
{
    if (!textureExtent)
    {
        return 0;
    }
    const unsigned nominal = screenExtent ? screenExtent : textureExtent;
    const float ratio = std::isfinite(resolutionRatio) && resolutionRatio > 0
                            ? std::min(resolutionRatio, 1.f)
                            : 1.f;
    const auto pixels = static_cast<unsigned>(std::round(nominal * double(ratio)));
    return std::clamp(pixels, 1u, textureExtent);
}

struct SceneViewport
{
    unsigned x, width, height;
};

// Divide the active scene rectangle into one desktop view or two packed VR eyes.
inline SceneViewport SceneViewportForEye(unsigned activeWidth, unsigned activeHeight, unsigned eyeCount,
                                         unsigned eye)
{
    const unsigned left = activeWidth * eye / eyeCount;
    const unsigned right = activeWidth * (eye + 1) / eyeCount;
    return {left, right - left, activeHeight};
}

// Convert a row-vector engine projection to the renderer's column-vector convention.
inline Mat4 RelativeEyeProjection(const float (&relative)[4][4])
{
    Mat4 view;
    for (unsigned row = 0; row < 4; ++row)
    {
        for (unsigned column = 0; column < 4; ++column)
        {
            view.m[row][column] = relative[column][row];
        }
    }
    return view;
}

// Convert an eye-relative projection to world coordinates for culling and scenery.
inline Mat4 AbsoluteEyeProjection(const float (&relative)[4][4], Vec3 eyePosition)
{
    auto view = RelativeEyeProjection(relative);
    for (auto& row : view.m)
    {
        row[3] = row[3] - row[0] * eyePosition.x - row[1] * eyePosition.y - row[2] * eyePosition.z;
    }
    return view;
}

// Identify a reversed perspective by its projected near and far planes in either matrix layout.
inline bool UsesReversedPerspectiveDepth(const float (&projection)[4][4], float nearPlane,
                                          float farPlane)
{
    if (!(nearPlane > 0 && farPlane > nearPlane) || std::abs(projection[3][3]) > 0.0001f)
    {
        return false;
    }
    for (unsigned wRow : {2u, 3u})
    {
        const unsigned wColumn = 5u - wRow;
        const float clipW = projection[wRow][wColumn];
        if (std::abs(std::abs(clipW) - 1.f) > 0.001f)
        {
            continue;
        }
        const float scale = projection[2][2] / clipW;
        const float offset = projection[wColumn][wRow] / std::abs(clipW);
        const float nearDepth = scale + offset / nearPlane;
        const float farDepth = scale + offset / farPlane;
        if (std::abs(nearDepth - 1.f) < 0.01f && std::abs(farDepth) < 0.01f)
        {
            return true;
        }
    }
    return false;
}

// Convert a native reversed view to conventional clip depth for exterior and sky calculations.
inline Mat4 ConventionalViewDepth(Mat4 reversed)
{
    for (unsigned column = 0; column < 4; ++column)
    {
        reversed.m[2][column] = reversed.m[3][column] - reversed.m[2][column];
    }
    return reversed;
}

// Keep lens and jitter while rebuilding the room's depth convention at the camera origin.
inline Mat4 CameraRelativePerspective(Mat4 view, float nearPlane, float farPlane,
                                       bool reversedDepth = false)
{
    const float range = farPlane - nearPlane;
    const float depthScale = (reversedDepth ? -nearPlane : farPlane) / range;
    for (unsigned axis = 0; axis < 3; ++axis)
    {
        view.m[2][axis] = depthScale * view.m[3][axis];
    }
    // The absolute depth row already lost precision by combining the near plane with
    // the camera's world translation. Rebuild that term from the frustum distances.
    view.m[0][3] = view.m[1][3] = view.m[3][3] = 0;
    view.m[2][3] = (reversedDepth ? nearPlane : -nearPlane) * (farPlane / range);
    return view;
}

// Move a pane's affine transform to the origin used by the glass projection.
inline Mat4 CameraRelativeModel(Mat4 model, Vec3 origin)
{
    model.m[0][3] -= origin.x;
    model.m[1][3] -= origin.y;
    model.m[2][3] -= origin.z;
    return model;
}

// Put depth reconstruction, aperture coordinates, and reflection into the pane's coordinate space.
inline void ApplyGlassProjection(RenderParams& params, const Mat4& view, const Mat4& inverseView,
                                 Vec3 origin)
{
    params.view = view;
    params.inverseView = inverseView;
    params.camera.x -= origin.x;
    params.camera.y -= origin.y;
    params.camera.z -= origin.z;
    params.apertureCenter.x -= origin.x;
    params.apertureCenter.y -= origin.y;
    params.apertureCenter.z -= origin.z;
}

// Select the spatial sampling rate for Windowsill's private targets.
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
// Offset clip coordinates by a fraction of the projection's width and height.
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
