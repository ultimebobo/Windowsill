// Identify the effective diffuse DDS for authored aperture selection.
#pragma once
#include "config/Aperture.h"

namespace RE
{
class NiSourceTexture;
}

namespace ws
{
// Read the effective texture through Skyrim's resource system and cache its digest on the GPU resource.
std::optional<TextureDigest> IdentifyDiffuseTexture(const RE::NiSourceTexture* texture,
                                                    const std::vector<ApertureProfile>& profiles);
} // namespace ws
