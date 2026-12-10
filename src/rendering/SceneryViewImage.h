// Save the actual pre-processing scene color for comparison with an offline scenery replay.
#pragma once
#include <ScreenGrab.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <filesystem>

namespace ws
{
// Preserve native HDR pixels in DDS without changing the engine's active graphics state.
inline HRESULT SaveSceneryView(ID3D11DeviceContext& context, ID3D11RenderTargetView& target,
                               const std::filesystem::path& path)
{
    Microsoft::WRL::ComPtr<ID3D11Resource> resource;
    target.GetResource(&resource);
    return resource ? DirectX::SaveDDSTextureToFile(&context, resource.Get(), path.c_str()) : E_POINTER;
}
} // namespace ws
