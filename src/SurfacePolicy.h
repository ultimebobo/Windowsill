#pragma once
#include <d3d11.h>

namespace ws
{
inline D3D11_RASTERIZER_DESC ExteriorRasterizer(bool decal = false)
{
    D3D11_RASTERIZER_DESC result{};
    result.FillMode = D3D11_FILL_SOLID;
    result.CullMode = D3D11_CULL_NONE;
    result.DepthClipEnable = true;
    // Decals lie on their base mesh. With reversed depth, positive bias brings
    // the overlay forward. Keep it bounded and never write its biased depth.
    if (decal)
    {
        result.DepthBias = 16;
        result.SlopeScaledDepthBias = 0.5f;
        result.DepthBiasClamp = 0.000001f;
    }
    return result;
}
} // namespace ws
