#pragma once
#include <d3d11.h>
#include <wrl/client.h>

namespace ws
{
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
    if (!device || FAILED(device->CreateShaderResourceView(resource.Get(), &descriptor, &view)))
    {
        return {};
    }
    return view;
}
} // namespace ws
