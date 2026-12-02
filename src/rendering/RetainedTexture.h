// Retain independent texture views while preserving source descriptors and profiling creation costs.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include "core/PerformanceProfiler.h"

namespace ws
{
// Independent retained views of the same exposed texture pixels share analysis
// and aperture masks. A streaming mip/format change still invalidates them.
inline bool SameTexture2DView(ID3D11ShaderResourceView* a, ID3D11ShaderResourceView* b)
{
    if (a == b)
    {
        return true;
    }
    if (!a || !b)
    {
        return false;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC ad{}, bd{};
    a->GetDesc(&ad);
    b->GetDesc(&bd);
    if (ad.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || ad.ViewDimension != bd.ViewDimension ||
        ad.Format != bd.Format || ad.Texture2D.MostDetailedMip != bd.Texture2D.MostDetailedMip ||
        ad.Texture2D.MipLevels != bd.Texture2D.MipLevels)
    {
        return false;
    }
    Microsoft::WRL::ComPtr<ID3D11Resource> ar, br;
    a->GetResource(&ar);
    b->GetResource(&br);
    return ar && ar == br;
}

// The host's view can be replaced or retired when its texture owner unloads.
// Borrow it only during capture; retain our own view of the same GPU resource.
// Preserve the complete descriptor (format, exposed mips and cube faces).
inline Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>
RetainTextureView(ID3D11ShaderResourceView* source,
                  D3D11_SRV_DIMENSION dimension = D3D11_SRV_DIMENSION_TEXTURE2D)
{
    using Microsoft::WRL::ComPtr;
    if (!source)
    {
        return {};
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC descriptor{};
    source->GetDesc(&descriptor);
    if (descriptor.ViewDimension != dimension)
    {
        return {};
    }
    ComPtr<ID3D11Resource> resource;
    source->GetResource(&resource);
    if (!resource)
    {
        return {};
    }
    ComPtr<ID3D11Device> device;
    resource->GetDevice(&device);
    ComPtr<ID3D11ShaderResourceView> view;
    profiling::Scope creation(profiling::Phase::TextureViewCreation);
    if (!device || FAILED(device->CreateShaderResourceView(resource.Get(), &descriptor, &view)))
    {
        return {};
    }
    profiling::Count(profiling::Phase::TextureViewsCreated);
    return view;
}
} // namespace ws
