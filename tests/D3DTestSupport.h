#pragma once
#include "TestSupport.h"
#include <d3d11_1.h>
#include <wrl/client.h>

namespace test
{
inline void CheckD3D(HRESULT result)
{
    if (FAILED(result))
    {
        throw std::runtime_error("D3D operation failed: " + std::to_string(static_cast<unsigned>(result)));
    }
}
struct SoftwareDevice
{
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
    SoftwareDevice()
    {
        CheckD3D(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                   &device, nullptr, &context));
    }
};
} // namespace test
