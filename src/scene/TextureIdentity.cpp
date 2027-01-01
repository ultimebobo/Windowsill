// Resolve and fingerprint aperture inputs through Skyrim's resource system.
#include "scene/TextureIdentity.h"
#include "core/PerformanceProfiler.h"
#include <RE/B/BSResourceNiBinaryStream.h>
#include <DDSTextureLoader.h>
#include "core/IncrementalHash.h"
#include "core/IncrementalRead.h"
#include "scene/SceneTypes.h"

namespace ws
{
namespace
{
constexpr GUID textureDigestKey{0x5a955cdc, 0x67a7, 0x4638, {0x8e, 0x09, 0xca, 0xae, 0x18, 0xc9, 0xa5, 0x43}};
constexpr GUID apertureEnvironmentMaskKey{
    0xd5ddcdd2, 0x343a, 0x4aeb, {0xb8, 0x54, 0xd3, 0xc9, 0x06, 0x18, 0xc3, 0x90}};
constexpr GUID apertureGlowKey{0xbbc8cd11, 0x3989, 0x4a92, {0x81, 0x20, 0xfb, 0x23, 0x80, 0x3d, 0x8f, 0xd1}};
constexpr GUID apertureMaterialMaskKey{
    0xc7dc464b, 0x419a, 0x4554, {0xaf, 0x49, 0x4b, 0x2b, 0xec, 0x9b, 0x51, 0x9d}};

struct CachedTextureDigest
{
    TextureDigest digest{};
    std::uint8_t hasDigest{};
};

// Measure resource reads separately from hashing, preserving the original stream and byte count.
bool ReadTextureBytes(RE::BSResourceNiBinaryStream& stream, std::uint8_t* destination, std::uint32_t count)
{
    profiling::Scope read(profiling::Phase::DdsRead, count);
    const bool success = stream.read(destination, count);
    if (success)
    {
        profiling::Count(profiling::Phase::DdsBytesRead, count);
    }
    return success;
}

// Load a bounded 2D material map in its authored color space.
IncrementalTask LoadApertureMap(ComPtr<ID3D11ShaderResourceView>& result, ID3D11Resource& diffuse,
                                const std::string& path)
{
    co_await IncrementalTask::Pause{};
    profiling::Scope opening(profiling::Phase::DdsOpen);
    RE::BSResourceNiBinaryStream stream(path);
    opening.Finish();
    constexpr std::uint32_t maxFileBytes = 64 * 1024 * 1024;
    if (!stream.good() || !stream.stream->totalSize || stream.stream->totalSize > maxFileBytes)
    {
        co_return;
    }
    const auto size = stream.stream->totalSize;
    std::unique_ptr<std::uint8_t[]> bytes;
    co_await ReadIncrementally(bytes, size, [&](std::uint8_t* block, std::uint32_t count)
                               { return ReadTextureBytes(stream, block, count); });
    if (!bytes)
    {
        co_return;
    }
    co_await IncrementalTask::Pause{};
    ComPtr<ID3D11Device> device;
    diffuse.GetDevice(&device);
    ComPtr<ID3D11ShaderResourceView> view;
    profiling::Scope creation(profiling::Phase::ApertureMapCreation, size);
    if (FAILED(DirectX::CreateDDSTextureFromMemoryEx(device.Get(), bytes.get(), size, 2048,
                                                     D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0,
                                                     DirectX::DDS_LOADER_IGNORE_SRGB, nullptr, &view)))
    {
        co_return;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC descriptor{};
    view->GetDesc(&descriptor);
    if (descriptor.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
    {
        co_return;
    }
    result = std::move(view);
}
} // namespace

// Identify a loaded texture in cooperative steps and cache only complete results on its resource.
IncrementalTask IdentifyDiffuseTexture(std::optional<TextureDigest>& result,
                                       RE::NiPointer<RE::NiSourceTexture> texture,
                                       const std::vector<ApertureProfile>& profiles)
{
    result.reset();
    profiling::Scope identity(profiling::Phase::TextureDigest);
    if (!texture || texture->name.empty() || !texture->rendererTexture ||
        !texture->rendererTexture->resourceView ||
        std::none_of(profiles.begin(), profiles.end(),
                     [](const auto& profile) { return profile.diffuseDigest; }))
    {
        co_return;
    }
    ComPtr<ID3D11Resource> resource;
    reinterpret_cast<ID3D11ShaderResourceView*>(texture->rendererTexture->resourceView)
        ->GetResource(&resource);
    if (!resource)
    {
        co_return;
    }
    CachedTextureDigest cached;
    UINT cachedBytes = sizeof(cached);
    if (SUCCEEDED(resource->GetPrivateData(textureDigestKey, &cachedBytes, &cached)) &&
        cachedBytes == sizeof(cached))
    {
        result = cached.hasDigest ? std::optional{cached.digest} : std::nullopt;
        co_return;
    }
    auto path = NormalizeAssetPath(texture->name.c_str());
    if (!path.starts_with("textures/") || !path.ends_with(".dds"))
    {
        co_return;
    }
    std::replace(path.begin(), path.end(), '/', '\\');
    profiling::Scope opening(profiling::Phase::DdsOpen);
    RE::BSResourceNiBinaryStream stream(path);
    opening.Finish();
    if (!stream.good() || !stream.stream->totalSize)
    {
        co_return;
    }
    const auto size = stream.stream->totalSize;
    const bool hasPossibleMatch = std::any_of(
        profiles.begin(), profiles.end(), [size](const auto& profile)
        { return profile.diffuseDigest && (profile.diffuseBytes == 0 || profile.diffuseBytes == size); });
    if (!hasPossibleMatch)
    {
        resource->SetPrivateData(textureDigestKey, sizeof(cached), &cached);
        co_return;
    }
    identity.Finish();
    std::optional<TextureDigest> digest;
    co_await HashIncrementally(digest, size, [&](std::uint8_t* bytes, std::uint32_t count)
                               { return ReadTextureBytes(stream, bytes, count); });
    if (digest)
    {
        cached.digest = *digest;
        cached.hasDigest = true;
        resource->SetPrivateData(textureDigestKey, sizeof(cached), &cached);
    }
    result = digest;
}

namespace
{
// Probe a sibling in the effective Data tree once per loaded diffuse and map role.
IncrementalTask ResolveApertureMap(ComPtr<ID3D11ShaderResourceView>& view, ID3D11ShaderResourceView* diffuse,
                                   const std::string& textureName, const char* suffix, const GUID& key)
{
    if (view || !diffuse)
    {
        co_return;
    }
    auto path = NormalizeAssetPath(textureName);
    if (!path.starts_with("textures/") || !path.ends_with(".dds"))
    {
        co_return;
    }
    ComPtr<ID3D11Resource> resource;
    diffuse->GetResource(&resource);
    // Private data holds either the retained interface or a one-byte miss marker.
    ID3D11ShaderResourceView* cached = nullptr;
    UINT size = sizeof(cached);
    if (SUCCEEDED(resource->GetPrivateData(key, &size, &cached)))
    {
        if (size == sizeof(cached))
        {
            view.Attach(cached);
        }
        co_return;
    }
    path.insert(path.size() - 4, suffix);
    std::replace(path.begin(), path.end(), '/', '\\');
    co_await LoadApertureMap(view, *resource.Get(), path);
    if (view)
    {
        resource->SetPrivateDataInterface(key, view.Get());
    }
    else
    {
        const std::uint8_t missing = 0;
        resource->SetPrivateData(key, sizeof(missing), &missing);
    }
}
} // namespace
// Give the scheduler a budget check between sibling probes and texture uploads.
IncrementalTask ResolveApertureMaps(Draw& draw)
{
    co_await ResolveApertureMap(draw.apertureEnvironmentMask, draw.diffuse.Get(), draw.texture,
                                "_em", apertureEnvironmentMaskKey);
    co_await ResolveApertureMap(draw.apertureGlow, draw.diffuse.Get(), draw.texture, "_g", apertureGlowKey);
    co_await ResolveApertureMap(draw.apertureMaterialMask, draw.diffuse.Get(), draw.texture,
                                "_m", apertureMaterialMaskKey);
}
} // namespace ws
