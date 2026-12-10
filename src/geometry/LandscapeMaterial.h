// Preserve the six authored terrain layers and the active material UV transform.
#pragma once
#include "environment/Environment.h"
#include <algorithm>
#include <array>
#include <d3d11.h>
#include <wrl/client.h>

namespace ws
{
struct LandscapeSurface
{
    std::array<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>, 6> diffuse, normal;
    Float4 flags{1, 0, 0, 0};
};

// Identify hardware sRGB decoding so each terrain layer preserves its authored color space.
inline bool IsSRGBTexture(ID3D11ShaderResourceView* view)
{
    if (!view)
    {
        return false;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC descriptor{};
    view->GetDesc(&descriptor);
    switch (descriptor.Format)
    {
    case DXGI_FORMAT_BC1_UNORM_SRGB:
    case DXGI_FORMAT_BC2_UNORM_SRGB:
    case DXGI_FORMAT_BC3_UNORM_SRGB:
    case DXGI_FORMAT_BC7_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
        return true;
    default:
        return false;
    }
}

// Select the same double-buffered transform that the exterior shader consumes.
template <class Material> Float4 MaterialUVTransform(const Material& material, unsigned currentBuffer)
{
    const unsigned index = currentBuffer & 1u;
    return {material.texCoordScale[index].x, material.texCoordScale[index].y,
            material.texCoordOffset[index].x, material.texCoordOffset[index].y};
}

// Retain each terrain slot in place: a missing base layer must not renumber its overlays.
template <class Material, class Retain>
LandscapeSurface CaptureLandscapeLayers(const Material& material, Retain retain)
{
    LandscapeSurface result;
    result.diffuse[0] = retain(material.diffuseTexture.get());
    result.normal[0] = retain(material.normalTexture.get());
    const unsigned count = std::min<unsigned>(material.numLandscapeTextures, 5);
    for (unsigned index = 0; index < count; ++index)
    {
        result.diffuse[index + 1] = retain(material.landscapeDiffuseTexture[index].get());
        result.normal[index + 1] = retain(material.landscapeNormalTexture[index].get());
    }
    unsigned diffuseMask = 0, srgbMask = 0, normalMask = 0;
    for (unsigned index = 0; index < result.diffuse.size(); ++index)
    {
        diffuseMask |= result.diffuse[index] ? 1u << index : 0;
        srgbMask |= IsSRGBTexture(result.diffuse[index].Get()) ? 1u << index : 0;
        normalMask |= result.normal[index] ? 1u << index : 0;
    }
    result.flags = {1, static_cast<float>(diffuseMask), static_cast<float>(srgbMask),
                    static_cast<float>(normalMask)};
    return result;
}
} // namespace ws
