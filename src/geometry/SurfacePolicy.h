// Configure rasterization for retained surfaces and depth-biased overlays.
#pragma once
#include <d3d11.h>

namespace ws
{
// Preserve an exterior draw's sidedness while selecting its depth bias.
inline D3D11_RASTERIZER_DESC ExteriorRasterizer(bool decal = false, D3D11_CULL_MODE cull = D3D11_CULL_NONE)
{
    D3D11_RASTERIZER_DESC result{};
    result.FillMode = D3D11_FILL_SOLID;
    result.CullMode = cull;
    // Skyrim's right-handed camera projects the authored front faces counter-clockwise.
    // D3D's clockwise default rejects the terrain top surface and keeps its underside.
    result.FrontCounterClockwise = true;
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
