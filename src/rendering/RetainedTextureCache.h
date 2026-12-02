// Reuse independent texture views without keeping unloaded GPU resources alive in a cache.
#pragma once
#include "rendering/RetainedTexture.h"
#include <cstdint>
#include <map>
#include <memory>
#include <tuple>

namespace ws
{
struct RetainedTexture
{
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
};
using TextureLease = std::shared_ptr<const RetainedTexture>;

// Single game-thread cache. Draws own the leases; the index owns only weak references.
class RetainedTextureCache
{
  public:
    // Initialize the incremental cleanup cursor on an empty index.
    RetainedTextureCache() : next(entries.end()) {}
    RetainedTextureCache(const RetainedTextureCache&) = delete;
    RetainedTextureCache& operator=(const RetainedTextureCache&) = delete;

    // Share an independent view only while its resource, format and exposed mips match.
    TextureLease Acquire(ID3D11ShaderResourceView* source,
                         D3D11_SRV_DIMENSION dimension = D3D11_SRV_DIMENSION_TEXTURE2D)
    {
        if (!source ||
            (dimension != D3D11_SRV_DIMENSION_TEXTURE2D && dimension != D3D11_SRV_DIMENSION_TEXTURECUBE))
        {
            return {};
        }
        D3D11_SHADER_RESOURCE_VIEW_DESC descriptor{};
        source->GetDesc(&descriptor);
        if (descriptor.ViewDimension != dimension)
        {
            return {};
        }
        Microsoft::WRL::ComPtr<ID3D11Resource> resource;
        source->GetResource(&resource);
        if (!resource)
        {
            return {};
        }
        // Both supported dimensions describe a complete 2D texture or six cube faces.
        const auto mip = dimension == D3D11_SRV_DIMENSION_TEXTURE2D ? descriptor.Texture2D.MostDetailedMip
                                                                    : descriptor.TextureCube.MostDetailedMip;
        const auto levels = dimension == D3D11_SRV_DIMENSION_TEXTURE2D ? descriptor.Texture2D.MipLevels
                                                                       : descriptor.TextureCube.MipLevels;
        const Key key{reinterpret_cast<std::uintptr_t>(resource.Get()), descriptor.Format, dimension, mip,
                      levels};
        auto found = entries.find(key);
        if (found != entries.end())
        {
            if (auto retained = found->second.lock())
            {
                return retained;
            }
        }
        auto view = RetainTextureView(source, dimension);
        if (!view)
        {
            return {};
        }
        auto retained = std::make_shared<const RetainedTexture>(RetainedTexture{std::move(view)});
        entries.insert_or_assign(key, retained);
        return retained;
    }

    // Sweep a fixed amount of weak metadata per game update, never destroying GPU owners.
    void PruneExpired(std::size_t maximumEntries = 32)
    {
        for (std::size_t checked = 0; checked < maximumEntries && !entries.empty(); ++checked)
        {
            if (next == entries.end())
            {
                next = entries.begin();
            }
            auto candidate = next++;
            if (candidate->second.expired())
            {
                entries.erase(candidate);
            }
            if (next == entries.end())
            {
                break;
            }
        }
    }

    // Expose metadata count for lifetime and bounded-cleanup regression checks.
    std::size_t Size() const
    {
        return entries.size();
    }

  private:
    using Key = std::tuple<std::uintptr_t, DXGI_FORMAT, D3D11_SRV_DIMENSION, unsigned, unsigned>;
    std::map<Key, std::weak_ptr<const RetainedTexture>> entries;
    decltype(entries)::iterator next;
};
} // namespace ws
