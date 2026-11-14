// Resolve and fingerprint aperture inputs through Skyrim's resource system.
#include "scene/TextureIdentity.h"
#include <RE/B/BSResourceNiBinaryStream.h>
#include <DDSTextureLoader.h>
#include <bcrypt.h>

namespace ws
{
namespace
{
constexpr GUID textureDigestKey{0x5a955cdc, 0x67a7, 0x4638, {0x8e, 0x09, 0xca, 0xae, 0x18, 0xc9, 0xa5, 0x43}};
constexpr GUID apertureEnvironmentMaskKey{
    0xd5ddcdd2, 0x343a, 0x4aeb, {0xb8, 0x54, 0xd3, 0xc9, 0x06, 0x18, 0xc3, 0x90}};
constexpr GUID apertureGlowKey{
    0xbbc8cd11, 0x3989, 0x4a92, {0x81, 0x20, 0xfb, 0x23, 0x80, 0x3d, 0x8f, 0xd1}};
constexpr GUID apertureMaterialMaskKey{
    0xc7dc464b, 0x419a, 0x4554, {0xaf, 0x49, 0x4b, 0x2b, 0xec, 0x9b, 0x51, 0x9d}};

struct CachedTextureDigest
{
    TextureDigest digest{};
    std::uint8_t hasDigest{};
};

// Hash the entire DDS, including its header and all mip levels.
std::optional<TextureDigest> HashTexture(RE::BSResourceNiBinaryStream& stream, std::uint32_t size)
{
    BCRYPT_ALG_HANDLE algorithm{};
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)))
    {
        return {};
    }
    BCRYPT_HASH_HANDLE hash{};
    const auto created = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0);
    std::optional<TextureDigest> result;
    if (BCRYPT_SUCCESS(created))
    {
        std::array<std::uint8_t, 64 * 1024> buffer;
        while (size > 0)
        {
            const auto count = std::min(size, static_cast<std::uint32_t>(buffer.size()));
            if (!stream.read(buffer.data(), count) || !BCRYPT_SUCCESS(BCryptHashData(hash, buffer.data(), count, 0)))
            {
                break;
            }
            size -= count;
        }
        TextureDigest digest{};
        if (size == 0 && BCRYPT_SUCCESS(BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0)))
        {
            result = digest;
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return result;
}

// Load a bounded 2D material map in its authored color space.
ComPtr<ID3D11ShaderResourceView> LoadApertureMap(ID3D11Resource& diffuse, const std::string& path)
{
    RE::BSResourceNiBinaryStream stream(path);
    constexpr std::uint32_t maxFileBytes = 64 * 1024 * 1024;
    if (!stream.good() || !stream.stream->totalSize || stream.stream->totalSize > maxFileBytes)
    {
        return {};
    }
    std::vector<std::uint8_t> bytes(stream.stream->totalSize);
    if (!stream.read(bytes.data(), static_cast<std::uint32_t>(bytes.size())))
    {
        return {};
    }
    ComPtr<ID3D11Device> device;
    diffuse.GetDevice(&device);
    ComPtr<ID3D11ShaderResourceView> view;
    if (FAILED(DirectX::CreateDDSTextureFromMemoryEx(device.Get(), bytes.data(), bytes.size(), 2048,
                                                    D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0,
                                                    DirectX::DDS_LOADER_IGNORE_SRGB, nullptr, &view)))
    {
        return {};
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC descriptor{};
    view->GetDesc(&descriptor);
    if (descriptor.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
    {
        return {};
    }
    return view;
}
} // namespace

// Resolve the source of the loaded texture. Cache successful reads and size mismatches for its lifetime.
std::optional<TextureDigest> IdentifyDiffuseTexture(const RE::NiSourceTexture* texture,
                                                    const std::vector<ApertureProfile>& profiles)
{
    if (!texture || texture->name.empty() || !texture->rendererTexture || !texture->rendererTexture->resourceView ||
        std::none_of(profiles.begin(), profiles.end(), [](const auto& profile) { return profile.diffuseDigest; }))
    {
        return {};
    }
    ComPtr<ID3D11Resource> resource;
    reinterpret_cast<ID3D11ShaderResourceView*>(texture->rendererTexture->resourceView)->GetResource(&resource);
    if (!resource)
    {
        return {};
    }
    CachedTextureDigest cached;
    UINT cachedBytes = sizeof(cached);
    if (SUCCEEDED(resource->GetPrivateData(textureDigestKey, &cachedBytes, &cached)) && cachedBytes == sizeof(cached))
    {
        return cached.hasDigest ? std::optional{cached.digest} : std::nullopt;
    }
    auto path = NormalizeAssetPath(texture->name.c_str());
    if (!path.starts_with("textures/") || !path.ends_with(".dds"))
    {
        return {};
    }
    std::replace(path.begin(), path.end(), '/', '\\');
    RE::BSResourceNiBinaryStream stream(path);
    if (!stream.good() || !stream.stream->totalSize)
    {
        return {};
    }
    const auto size = stream.stream->totalSize;
    const bool hasPossibleMatch = std::any_of(profiles.begin(), profiles.end(), [size](const auto& profile)
    { return profile.diffuseDigest && (profile.diffuseBytes == 0 || profile.diffuseBytes == size); });
    if (!hasPossibleMatch)
    {
        resource->SetPrivateData(textureDigestKey, sizeof(cached), &cached);
        return {};
    }
    const auto digest = HashTexture(stream, size);
    if (digest)
    {
        cached.digest = *digest;
        cached.hasDigest = true;
        resource->SetPrivateData(textureDigestKey, sizeof(cached), &cached);
    }
    return digest;
}

namespace
{
// Probe a sibling in the effective Data tree once per loaded diffuse and map role.
ComPtr<ID3D11ShaderResourceView> ResolveApertureMap(ID3D11ShaderResourceView* diffuse, std::string textureName,
                                                 const char* suffix, const GUID& key)
{
    if (!diffuse)
    {
        return {};
    }
    auto path = NormalizeAssetPath(std::move(textureName));
    if (!path.starts_with("textures/") || !path.ends_with(".dds"))
    {
        return {};
    }
    ComPtr<ID3D11Resource> resource;
    diffuse->GetResource(&resource);
    // Private data holds either the retained interface or a one-byte miss marker.
    ID3D11ShaderResourceView* cached = nullptr;
    UINT size = sizeof(cached);
    if (SUCCEEDED(resource->GetPrivateData(key, &size, &cached)))
    {
        ComPtr<ID3D11ShaderResourceView> view;
        if (size == sizeof(cached))
        {
            view.Attach(cached);
        }
        return view;
    }
    path.insert(path.size() - 4, suffix);
    std::replace(path.begin(), path.end(), '/', '\\');
    auto view = LoadApertureMap(*resource.Get(), path);
    if (view)
    {
        resource->SetPrivateDataInterface(key, view.Get());
    }
    else
    {
        const std::uint8_t missing = 0;
        resource->SetPrivateData(key, sizeof(missing), &missing);
    }
    return view;
}
} // namespace

// Resolve the optional reflection mask sibling.
ComPtr<ID3D11ShaderResourceView> ResolveApertureEnvironmentMask(ID3D11ShaderResourceView* diffuse,
                                                              std::string textureName)
{
    return ResolveApertureMap(diffuse, std::move(textureName), "_em", apertureEnvironmentMaskKey);
}

// Resolve the optional emissive sibling.
ComPtr<ID3D11ShaderResourceView> ResolveApertureGlow(ID3D11ShaderResourceView* diffuse, std::string textureName)
{
    return ResolveApertureMap(diffuse, std::move(textureName), "_g", apertureGlowKey);
}

// Resolve the optional material-mask sibling.
ComPtr<ID3D11ShaderResourceView> ResolveApertureMaterialMask(ID3D11ShaderResourceView* diffuse,
                                                            std::string textureName)
{
    return ResolveApertureMap(diffuse, std::move(textureName), "_m", apertureMaterialMaskKey);
}
} // namespace ws
