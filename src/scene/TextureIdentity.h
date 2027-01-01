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
struct Draw;
// Resolve optional aperture maps in separate capture steps, reusing cached resources.
IncrementalTask ResolveApertureMaps(Draw& draw);
} // namespace ws
