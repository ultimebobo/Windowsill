// Preserve the exterior shader's projected surface coating independently of its base material.
#pragma once
#include "environment/Environment.h"
#include <array>
#include <d3d11.h>
#include <wrl/client.h>

namespace ws
{
struct ProjectedSurface
{
    std::array<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>, 4> textures;
    Float4 parameters{}; // noise amount, enabled, noise frequency, coverage threshold
    Float4 color{};
    Float4 tiling{}; // diffuse/normal frequency, detail frequency, textured coating enabled, sRGB
    Float4 flags{};  // ignore vertex opacity, HD object LOD, normal available, detail normal available
};

// Match the native property's alpha-dependent coverage controls without altering the base UVs.
inline Float4 ProjectedCoverage(const Float4& authored)
{
    return {(1 - authored.w) * authored.x, 1, authored.z, (1 - authored.w) * authored.y + authored.w};
}

// Freeze the snow texture mode and frequencies from the engine's preference collection.
// These Display options live in SkyrimPrefs, separately from the general INI collection.
template <class Preferences>
Float4 CaptureProjectedTiling(Preferences* preferences, bool diffuseAvailable, bool diffuseSRGB)
{
    Float4 tiling{1, 1, 0, diffuseSRGB ? 1.f : 0.f};
    if (!preferences)
    {
        return tiling;
    }
    const auto* enabled = preferences->GetSetting("bEnableProjecteUVDiffuseNormals:Display");
    const auto* diffuseScale = preferences->GetSetting("fProjectedUVDiffuseNormalTilingScale:Display");
    const auto* detailScale = preferences->GetSetting("fProjectedUVNormalDetailTilingScale:Display");
    tiling.x = diffuseScale ? diffuseScale->data.f : 1.f;
    tiling.y = detailScale ? detailScale->data.f : 1.f;
    tiling.z = enabled && enabled->data.b && diffuseAvailable ? 1.f : 0.f;
    return tiling;
}
} // namespace ws
