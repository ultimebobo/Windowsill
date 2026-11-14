// Identify the effective diffuse DDS and resolve its optional aperture maps.
#pragma once
#include "config/Aperture.h"
#include <d3d11.h>
#include <wrl/client.h>

namespace RE
{
class NiSourceTexture;
}

namespace ws
{
// Read the effective texture through Skyrim's resource system and cache its digest on the GPU resource.
std::optional<TextureDigest> IdentifyDiffuseTexture(const RE::NiSourceTexture* texture,
                                                    const std::vector<ApertureProfile>& profiles);
// Resolve and cache an optional environment mask DDS for this loaded diffuse resource.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ResolveApertureEnvironmentMask(ID3D11ShaderResourceView* diffuse,
                                                                             std::string textureName);
// Resolve and cache a sibling glow map for this loaded diffuse resource.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ResolveApertureGlow(ID3D11ShaderResourceView* diffuse,
                                                                   std::string textureName);
// Resolve and cache a sibling material mask for this loaded diffuse resource.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ResolveApertureMaterialMask(ID3D11ShaderResourceView* diffuse,
                                                                           std::string textureName);
} // namespace ws
