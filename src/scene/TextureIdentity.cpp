// Fingerprint loose and archived diffuse DDS assets through the game's resource system.
#include "scene/TextureIdentity.h"
#include <RE/B/BSResourceNiBinaryStream.h>
#include <bcrypt.h>

namespace ws
{
namespace
{
constexpr GUID textureDigestKey{0x5a955cdc, 0x67a7, 0x4638, {0x8e, 0x09, 0xca, 0xae, 0x18, 0xc9, 0xa5, 0x43}};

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
} // namespace ws
