#pragma once
#include <array>
#include <cmath>

namespace ws
{
struct Vec3
{
    float x{}, y{}, z{};
};
inline Vec3 operator+(Vec3 a, Vec3 b)
{
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
inline Vec3 operator-(Vec3 a, Vec3 b)
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
inline float Distance2(Vec3 a, Vec3 b)
{
    auto d = a - b;
    return d.x * d.x + d.y * d.y + d.z * d.z;
}
// Matrices are row-major, multiplied by column vectors in the shader.
struct Mat4
{
    float m[4][4]{};
    static Mat4 Identity()
    {
        Mat4 r;
        for (int i = 0; i < 4; ++i)
        {
            r.m[i][i] = 1;
        }
        return r;
    }
};
inline Mat4 operator*(const Mat4& a, const Mat4& b)
{
    Mat4 r;
    for (int i = 0; i < 4; ++i)
    {
        for (int j = 0; j < 4; ++j)
        {
            for (int k = 0; k < 4; ++k)
            {
                r.m[i][j] += a.m[i][k] * b.m[k][j];
            }
        }
    }
    return r;
}
inline bool Inverse(const Mat4& matrix, Mat4& result)
{
    double augmented[4][8]{};
    for (unsigned i = 0; i < 4; ++i)
    {
        for (unsigned j = 0; j < 4; ++j)
        {
            augmented[i][j] = matrix.m[i][j];
            augmented[i][j + 4] = i == j ? 1 : 0;
        }
    }
    for (unsigned column = 0; column < 4; ++column)
    {
        unsigned pivot = column;
        for (unsigned row = column + 1; row < 4; ++row)
        {
            if (std::abs(augmented[row][column]) > std::abs(augmented[pivot][column]))
            {
                pivot = row;
            }
        }
        if (!std::isfinite(augmented[pivot][column]) || std::abs(augmented[pivot][column]) < 1e-12)
        {
            return false;
        }
        for (unsigned j = 0; j < 8; ++j)
        {
            std::swap(augmented[column][j], augmented[pivot][j]);
        }
        const double divisor = augmented[column][column];
        for (unsigned j = 0; j < 8; ++j)
        {
            augmented[column][j] /= divisor;
        }
        for (unsigned row = 0; row < 4; ++row)
        {
            if (row != column)
            {
                const double factor = augmented[row][column];
                for (unsigned j = 0; j < 8; ++j)
                {
                    augmented[row][j] -= factor * augmented[column][j];
                }
            }
        }
    }
    for (unsigned i = 0; i < 4; ++i)
    {
        for (unsigned j = 0; j < 4; ++j)
        {
            result.m[i][j] = static_cast<float>(augmented[i][j + 4]);
            if (!std::isfinite(result.m[i][j]))
            {
                return false;
            }
        }
    }
    return true;
}
inline Vec3 Transform(const Mat4& a, Vec3 p)
{
    return {a.m[0][0] * p.x + a.m[0][1] * p.y + a.m[0][2] * p.z + a.m[0][3],
            a.m[1][0] * p.x + a.m[1][1] * p.y + a.m[1][2] * p.z + a.m[1][3],
            a.m[2][0] * p.x + a.m[2][1] * p.y + a.m[2][2] * p.z + a.m[2][3]};
}
inline Vec3 TransformDirection(const Mat4& a, Vec3 p)
{
    return {a.m[0][0] * p.x + a.m[0][1] * p.y + a.m[0][2] * p.z,
            a.m[1][0] * p.x + a.m[1][1] * p.y + a.m[1][2] * p.z,
            a.m[2][0] * p.x + a.m[2][1] * p.y + a.m[2][2] * p.z};
}
// Keep the room camera's screen coordinates, but give retained scenery its own
// infinite-far reversed depth range. A room's finite far plane is not an
// exterior visibility limit, and conventional depth loses distant cap detail.
inline Mat4 ExteriorDepthProjection(Mat4 view, float nearPlane)
{
    for (unsigned i = 0; i < 4; ++i)
    {
        view.m[2][i] = 0;
    }
    view.m[2][3] = nearPlane;
    return view;
}
class SphereFrustum
{
  public:
    explicit SphereFrustum(const Mat4& clip)
    {
        for (unsigned plane = 0; plane < planes.size(); ++plane)
        {
            auto& v = planes[plane];
            for (unsigned i = 0; i < 4; ++i)
            {
                if (plane < 4)
                {
                    v[i] = clip.m[3][i] + ((plane & 1) ? -1.0f : 1.0f) * clip.m[plane / 2][i];
                }
                else if (plane == 4)
                {
                    v[i] = clip.m[2][i];
                }
                else
                {
                    v[i] = clip.m[3][i] - clip.m[2][i];
                }
            }
            v[4] = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        }
    }
    bool Visible(Vec3 p, float radius) const
    {
        for (const auto& v : planes)
        {
            if (v[0] * p.x + v[1] * p.y + v[2] * p.z + v[3] < -radius * v[4])
            {
                return false;
            }
        }
        return true;
    }

  private:
    std::array<std::array<float, 5>, 6> planes{};
};
inline bool SphereVisible(const Mat4& clip, Vec3 p, float radius)
{
    return SphereFrustum(clip).Visible(p, radius);
}
// Skyrim door Z angles rotate clockwise about Z. Opposing door faces need a half turn.
// This maps outdoor geometry into the interior coordinate system.
inline Mat4 ExteriorToInterior(Vec3 inside, float insideYaw, Vec3 outside, float outsideYaw,
                               float yawCorrection = 0, float scale = 1)
{
    const float a = outsideYaw - insideYaw + 3.14159265358979323846f + yawCorrection;
    const float c = std::cos(a) * scale, s = std::sin(a) * scale;
    Mat4 r = Mat4::Identity();
    r.m[0][0] = c;
    r.m[0][1] = -s;
    r.m[1][0] = s;
    r.m[1][1] = c;
    r.m[2][2] = scale;
    auto p = Transform(r, outside);
    auto t = inside - p;
    r.m[0][3] = t.x;
    r.m[1][3] = t.y;
    r.m[2][3] = t.z;
    return r;
}
} // namespace ws
