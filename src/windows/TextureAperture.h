// Generate bounded glass masks from diffuse, normal, and optional environment masks.
#pragma once
#include "TextureApertureSource.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>

namespace ws
{
// Compile the detector shared by the renderer and offline DDS helper.
inline HRESULT CompileTextureAperture(ID3DBlob** code, ID3DBlob** errors, const char* entry = "MakeMask")
{
    return D3DCompile(textureApertureSource, sizeof(textureApertureSource), "TextureAperture.hlsl",
                      nullptr, nullptr, entry, "cs_5_0",
                      D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code, errors);
}

// Call only inside the renderer's isolated state, before setting draw state.
// The SRV's exposed mip and dimensions are respected, including streamed views.
inline HRESULT MakeTextureAperture(ID3D11Device* device, ID3D11DeviceContext* context,
                                   ID3D11ComputeShader* shader, ID3D11ShaderResourceView* diffuse,
                                   ID3D11ShaderResourceView* normal, bool srgb,
                                   ID3D11ShaderResourceView** output,
                                   ID3D11ShaderResourceView* environmentMask = nullptr,
                                   ID3D11ComputeShader* environmentMaskCheck = nullptr)
{
    using Microsoft::WRL::ComPtr;
    *output = nullptr;
    if (!diffuse || !shader)
    {
        return E_INVALIDARG;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    diffuse->GetDesc(&view);
    if (view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
    {
        return E_INVALIDARG;
    }
    ComPtr<ID3D11Resource> resource;
    diffuse->GetResource(&resource);
    ComPtr<ID3D11Texture2D> source;
    auto hr = resource.As(&source);
    if (FAILED(hr))
    {
        return hr;
    }
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    const auto mip = std::min(view.Texture2D.MostDetailedMip, 31u);
    unsigned w = std::max(1u, desc.Width >> mip), h = std::max(1u, desc.Height >> mip);
    const float scale = std::min(1.f, 1024.f / std::max(w, h));
    desc = {};
    desc.Width = std::max(1u, static_cast<unsigned>(w * scale));
    desc.Height = std::max(1u, static_cast<unsigned>(h * scale));
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    struct MaskTarget
    {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11UnorderedAccessView> target;
        ComPtr<ID3D11ShaderResourceView> view;
    };
    std::array<MaskTarget, 2> masks;
    for (auto& mask : masks)
    {
        hr = device->CreateTexture2D(&desc, nullptr, &mask.texture);
        if (FAILED(hr))
        {
            return hr;
        }
        hr = device->CreateUnorderedAccessView(mask.texture.Get(), nullptr, &mask.target);
        if (FAILED(hr))
        {
            return hr;
        }
        hr = device->CreateShaderResourceView(mask.texture.Get(), nullptr, &mask.view);
        if (FAILED(hr))
        {
            return hr;
        }
    }
    const bool hasEnvironmentMask = environmentMask && environmentMaskCheck;
    ComPtr<ID3D11ShaderResourceView> evidence;
    ComPtr<ID3D11UnorderedAccessView> decision;
    if (hasEnvironmentMask)
    {
        auto evidenceDesc = desc;
        evidenceDesc.Width = evidenceDesc.Height = 1;
        evidenceDesc.Format = DXGI_FORMAT_R32_UINT;
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(hr = device->CreateTexture2D(&evidenceDesc, nullptr, &texture)) ||
            FAILED(hr = device->CreateShaderResourceView(texture.Get(), nullptr, &evidence)) ||
            FAILED(hr = device->CreateUnorderedAccessView(texture.Get(), nullptr, &decision)))
        {
            return hr;
        }
    }
    unsigned options[]{normal ? 1u : 0u, srgb ? 1u : 0u, 0, hasEnvironmentMask ? 1u : 0u};
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(options);
    cb.Usage = D3D11_USAGE_DEFAULT;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA init{options, 0, 0};
    ComPtr<ID3D11Buffer> constants;
    hr = device->CreateBuffer(&cb, &init, &constants);
    if (FAILED(hr))
    {
        return hr;
    }
    D3D11_SAMPLER_DESC sampling{};
    sampling.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampling.AddressU = sampling.AddressV = sampling.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampling.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;
    hr = device->CreateSamplerState(&sampling, &sampler);
    if (FAILED(hr))
    {
        return hr;
    }
    auto* buffer = constants.Get();
    context->CSSetConstantBuffers(0, 1, &buffer);
    auto* point = sampler.Get();
    context->CSSetSamplers(0, 1, &point);
    ID3D11ShaderResourceView* inputs[]{diffuse, normal, nullptr,
                                      hasEnvironmentMask ? environmentMask : nullptr, nullptr};
    context->CSSetShaderResources(0, 5, inputs);
    if (hasEnvironmentMask)
    {
        context->CSSetShader(environmentMaskCheck, nullptr, 0);
        auto* target = decision.Get();
        context->CSSetUnorderedAccessViews(1, 1, &target, nullptr);
        context->Dispatch(1, 1, 1);
        target = nullptr;
        context->CSSetUnorderedAccessViews(1, 1, &target, nullptr);
        inputs[4] = evidence.Get();
        context->CSSetShaderResources(4, 1, inputs + 4);
    }
    context->CSSetShader(shader, nullptr, 0);
    for (unsigned stage = 0; stage < masks.size(); ++stage)
    {
        if (stage)
        {
            inputs[0] = inputs[1] = nullptr;
            inputs[2] = masks[0].view.Get();
            inputs[3] = nullptr;
            context->CSSetShaderResources(0, 4, inputs);
            options[2] = 1;
            context->UpdateSubresource(constants.Get(), 0, nullptr, options, 0, 0);
        }
        auto* uav = masks[stage].target.Get();
        context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
        context->Dispatch((desc.Width + 7) / 8, (desc.Height + 7) / 8, 1);
        uav = nullptr;
        context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    }
    std::fill(std::begin(inputs), std::end(inputs), nullptr);
    context->CSSetShaderResources(0, 5, inputs);
    context->CSSetShader(nullptr, nullptr, 0);
    *output = masks[1].view.Detach();
    return S_OK;
}
} // namespace ws
