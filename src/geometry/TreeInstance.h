// Decode the native distant-tree instance stream into ordinary retained rigid transforms.
#pragma once
#include "core/PortalMath.h"
#include <DirectXPackedVector.h>
#include <optional>
#include <cstdint>
#include <span>
#include <algorithm>
#include <cstring>

namespace ws
{
struct TreePrototypeBounds
{
    Vec3 center;
    float radius;
};

// Measure the shared tree prototype rather than assigning the whole forest's sphere to every instance.
inline std::optional<TreePrototypeBounds> MeasureTreePrototype(std::span<const std::byte> bytes,
                                                               unsigned stride, unsigned count)
{
    if (stride < sizeof(Vec3) || !count || count > bytes.size() / stride)
    {
        return {};
    }
    Vec3 low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
    for (unsigned index = 0; index < count; ++index)
    {
        Vec3 point;
        std::memcpy(&point, bytes.data() + index * stride, sizeof(point));
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z))
        {
            return {};
        }
        low = {(std::min)(low.x, point.x), (std::min)(low.y, point.y), (std::min)(low.z, point.z)};
        high = {(std::max)(high.x, point.x), (std::max)(high.y, point.y), (std::max)(high.z, point.z)};
    }
    const Vec3 center{(low.x + high.x) * .5f, (low.y + high.y) * .5f, (low.z + high.z) * .5f};
    return TreePrototypeBounds{center, std::sqrt(Distance2(center, high))};
}

// Match the tree shader's translation, uniform scale, and authored sine/cosine rotation.
inline std::optional<Mat4> TreeInstanceTransform(std::span<const std::uint16_t, 8> packed)
{
    std::array<float, 8> values;
    for (unsigned index = 0; index < values.size(); ++index)
    {
        values[index] = DirectX::PackedVector::XMConvertHalfToFloat(packed[index]);
        if (!std::isfinite(values[index]))
        {
            return {};
        }
    }
    if (values[3] <= 0 || values[6] <= 0)
    {
        return {};
    }
    Mat4 result = Mat4::Identity();
    result.m[0][0] = values[3] * values[4];
    result.m[0][1] = -values[3] * values[5];
    result.m[1][0] = values[3] * values[5];
    result.m[1][1] = values[3] * values[4];
    result.m[2][2] = values[3];
    result.m[0][3] = values[0];
    result.m[1][3] = values[1];
    result.m[2][3] = values[2];
    return result;
}
} // namespace ws
