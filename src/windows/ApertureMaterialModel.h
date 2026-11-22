// Classify pane material with shared learned rules, using D3D11 and no external inference dependency.
#pragma once
#include "ApertureMaterialModelSource.h"
#include "ApertureMaterialWeights.h"
#include "ApertureMaterialFeatures.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace ws
{
// Retain immutable bytecode while creating the compute shader on the caller's current device.
inline HRESULT CreateApertureMaterialShader(ID3D11Device* device, ID3D11ComputeShader** output)
{
    struct Compilation
    {
        Microsoft::WRL::ComPtr<ID3DBlob> code;
        HRESULT result;

        // Compile the generic feature-decision traversal once across material generation calls.
        Compilation()
        {
            Microsoft::WRL::ComPtr<ID3DBlob> errors;
            result =
                D3DCompile(apertureMaterialModelSource, sizeof(apertureMaterialModelSource),
                           "ApertureMaterialModel.hlsl", nullptr, nullptr, "ClassifyMaterial", "cs_5_0",
                           D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
        }
    };
    static const Compilation compilation;
    *output = nullptr;
    if (FAILED(compilation.result))
    {
        return compilation.result;
    }
    return device->CreateComputeShader(compilation.code->GetBufferPointer(),
                                       compilation.code->GetBufferSize(), nullptr, output);
}

// Upload bounded source evidence and evaluate every pixel with the same identity-free material rules.
inline HRESULT MakeApertureMaterialMask(ID3D11Device* device, ID3D11DeviceContext* context,
                                        const std::vector<ApertureDescriptor>& features, unsigned width,
                                        unsigned height, ID3D11UnorderedAccessView* output)
{
    using Microsoft::WRL::ComPtr;
    if (!output || !width || !height || features.size() != std::size_t(width) * height ||
        features.size() > 1048576)
    {
        return E_INVALIDARG;
    }
    ComPtr<ID3D11ComputeShader> shader;
    auto result = CreateApertureMaterialShader(device, &shader);
    if (FAILED(result))
    {
        return result;
    }
    D3D11_BUFFER_DESC description{};
    description.ByteWidth = unsigned(features.size() * sizeof(ApertureDescriptor));
    description.Usage = D3D11_USAGE_IMMUTABLE;
    description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    description.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    D3D11_SUBRESOURCE_DATA data{features.data(), 0, 0};
    ComPtr<ID3D11Buffer> evidence;
    ComPtr<ID3D11ShaderResourceView> evidenceView;
    result = device->CreateBuffer(&description, &data, &evidence);
    if (FAILED(result))
    {
        return result;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC input{};
    input.Format = DXGI_FORMAT_R32_TYPELESS;
    input.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    input.BufferEx.NumElements = description.ByteWidth / 4;
    input.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    result = device->CreateShaderResourceView(evidence.Get(), &input, &evidenceView);
    if (FAILED(result))
    {
        return result;
    }
    description.ByteWidth = sizeof(aperture_model::nodes);
    description.StructureByteStride = sizeof(aperture_model::Node);
    description.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    data.pSysMem = aperture_model::nodes;
    ComPtr<ID3D11Buffer> nodes, roots;
    ComPtr<ID3D11ShaderResourceView> nodeView, rootView;
    if (FAILED(result = device->CreateBuffer(&description, &data, &nodes)) ||
        FAILED(result = device->CreateShaderResourceView(nodes.Get(), nullptr, &nodeView)))
    {
        return result;
    }
    description.ByteWidth = sizeof(aperture_model::roots);
    description.StructureByteStride = sizeof(unsigned);
    data.pSysMem = aperture_model::roots;
    if (FAILED(result = device->CreateBuffer(&description, &data, &roots)) ||
        FAILED(result = device->CreateShaderResourceView(roots.Get(), nullptr, &rootView)))
    {
        return result;
    }
    const unsigned parameters[]{width, height, unsigned(std::size(aperture_model::roots)), 0};
    description = {};
    description.ByteWidth = sizeof(parameters);
    description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    data.pSysMem = parameters;
    ComPtr<ID3D11Buffer> constants;
    result = device->CreateBuffer(&description, &data, &constants);
    if (FAILED(result))
    {
        return result;
    }
    auto* buffer = constants.Get();
    context->CSSetConstantBuffers(0, 1, &buffer);
    ID3D11ShaderResourceView* inputs[]{evidenceView.Get(), nodeView.Get(), rootView.Get()};
    context->CSSetShaderResources(0, 3, inputs);
    context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
    context->CSSetShader(shader.Get(), nullptr, 0);
    context->Dispatch((width + 7) / 8, (height + 7) / 8, 1);
    output = nullptr;
    context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
    std::fill(std::begin(inputs), std::end(inputs), nullptr);
    context->CSSetShaderResources(0, 3, inputs);
    context->CSSetShader(nullptr, nullptr, 0);
    return S_OK;
}
} // namespace ws
