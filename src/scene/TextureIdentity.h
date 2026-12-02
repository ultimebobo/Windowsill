// Identify the effective diffuse DDS and resolve its optional aperture maps.
#pragma once
#include "config/Aperture.h"
#include "core/IncrementalTask.h"
#include <RE/N/NiSourceTexture.h>
#include <d3d11.h>
#include <wrl/client.h>

namespace RE
{
class NiSourceTexture;
}

namespace ws
{
// Read the effective DDS in cooperative steps and cache only a complete digest on its GPU resource.
IncrementalTask IdentifyDiffuseTexture(std::optional<TextureDigest>& result,
                                       RE::NiPointer<RE::NiSourceTexture> texture,
                                       const std::vector<ApertureProfile>& profiles);
// Resolve and cache an optional environment mask DDS for this loaded diffuse resource.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>
ResolveApertureEnvironmentMask(ID3D11ShaderResourceView* diffuse, std::string textureName);
// Resolve and cache a sibling glow map for this loaded diffuse resource.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ResolveApertureGlow(ID3D11ShaderResourceView* diffuse,
                                                                     std::string textureName);
// Resolve and cache a sibling material mask for this loaded diffuse resource.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>
ResolveApertureMaterialMask(ID3D11ShaderResourceView* diffuse, std::string textureName);
} // namespace ws
