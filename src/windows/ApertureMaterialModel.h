// Classify pane material with shared learned rules, using D3D11 and no external inference dependency.
#pragma once
#include "ApertureMaterialModelBytecode.h"
#include "ApertureMaterialWeights.h"
#include "ApertureMaterialFeatures.h"
#include "core/IncrementalTask.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace ws
{
// Create the material shader from build-time bytecode on the caller's current device.
inline HRESULT CreateApertureMaterialShader(ID3D11Device* device, ID3D11ComputeShader** output)
{
    *output = nullptr;
    return device->CreateComputeShader(material_bytecode::ClassifyMaterial,
                                       sizeof(material_bytecode::ClassifyMaterial), nullptr, output);
}

// Upload evidence and evaluate the material rules in strips so a large atlas cannot monopolize a frame.
inline IncrementalTask MakeApertureMaterialMaskIncrementally(
    ID3D11Device* device, ID3D11DeviceContext* context, const std::vector<ApertureDescriptor>& features,
    unsigned width, unsigned height, ID3D11UnorderedAccessView* output, bool background, HRESULT& result)
{
    using Microsoft::WRL::ComPtr;
    if (!output || !width || !height || features.size() != std::size_t(width) * height ||
        features.size() > 1048576)
    {
        result = E_INVALIDARG;
        co_return;
    }
    ComPtr<ID3D11ComputeShader> shader;
    result = CreateApertureMaterialShader(device, &shader);
    if (FAILED(result))
    {
        co_return;
    }
    D3D11_BUFFER_DESC description{};
    description.ByteWidth = unsigned(features.size() * sizeof(ApertureDescriptor));
    description.Usage = background ? D3D11_USAGE_DEFAULT : D3D11_USAGE_IMMUTABLE;
    description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    description.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    D3D11_SUBRESOURCE_DATA data{features.data(), 0, 0};
    ComPtr<ID3D11Buffer> evidence;
    ComPtr<ID3D11ShaderResourceView> evidenceView;
    result = device->CreateBuffer(&description, background ? nullptr : &data, &evidence);
    if (FAILED(result))
    {
        co_return;
    }
    if (background)
    {
        // Upload the evidence before recording any dispatch that reads it. Updating this
        // private buffer on the immediate context does not replace the game's bindings.
        ComPtr<ID3D11DeviceContext> uploadContext = context;
        if (context->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED)
        {
            device->GetImmediateContext(uploadContext.ReleaseAndGetAddressOf());
        }
        constexpr unsigned uploadBytes = 4 * 1024 * 1024;
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(features.data());
        for (unsigned offset = 0; offset < description.ByteWidth;)
        {
            const auto end = std::min(offset + uploadBytes, description.ByteWidth);
            const D3D11_BOX range{offset, 0, 0, end, 1, 1};
            uploadContext->UpdateSubresource(evidence.Get(), 0, &range, bytes + offset, 0, 0);
            offset = end;
            co_await IncrementalTask::Pause{};
        }
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC input{};
    input.Format = DXGI_FORMAT_R32_TYPELESS;
    input.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    input.BufferEx.NumElements = description.ByteWidth / 4;
    input.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    result = device->CreateShaderResourceView(evidence.Get(), &input, &evidenceView);
    if (FAILED(result))
    {
        co_return;
    }
    description.ByteWidth = sizeof(aperture_model::nodes);
    description.Usage = D3D11_USAGE_IMMUTABLE;
    description.StructureByteStride = sizeof(aperture_model::Node);
    description.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    data.pSysMem = aperture_model::nodes;
    ComPtr<ID3D11Buffer> nodes, roots;
    ComPtr<ID3D11ShaderResourceView> nodeView, rootView;
    if (FAILED(result = device->CreateBuffer(&description, &data, &nodes)) ||
        FAILED(result = device->CreateShaderResourceView(nodes.Get(), nullptr, &nodeView)))
    {
        co_return;
    }
    description.ByteWidth = sizeof(aperture_model::roots);
    description.StructureByteStride = sizeof(unsigned);
    data.pSysMem = aperture_model::roots;
    if (FAILED(result = device->CreateBuffer(&description, &data, &roots)) ||
        FAILED(result = device->CreateShaderResourceView(roots.Get(), nullptr, &rootView)))
    {
        co_return;
    }
    unsigned parameters[]{width, height, unsigned(std::size(aperture_model::roots)), 0};
    description = {};
    description.ByteWidth = sizeof(parameters);
    description.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    data.pSysMem = parameters;
    ComPtr<ID3D11Buffer> constants;
    result = device->CreateBuffer(&description, &data, &constants);
    if (FAILED(result))
    {
        co_return;
    }
    constexpr unsigned pixelsPerFrame = 16 * 1024;
    const unsigned columns = (width + 7) / 8;
    const unsigned rowsPerDispatch = background ? std::max(1u, pixelsPerFrame / (64 * columns)) * 8 : height;
    for (unsigned row = 0; row < height; row += rowsPerDispatch)
    {
        parameters[3] = row;
        context->UpdateSubresource(constants.Get(), 0, nullptr, parameters, 0, 0);
        auto* buffer = constants.Get();
        context->CSSetConstantBuffers(0, 1, &buffer);
        ID3D11ShaderResourceView* inputs[]{evidenceView.Get(), nodeView.Get(), rootView.Get()};
        context->CSSetShaderResources(0, 3, inputs);
        context->CSSetUnorderedAccessViews(0, 1, &output, nullptr);
        context->CSSetShader(shader.Get(), nullptr, 0);
        const auto rows = std::min(rowsPerDispatch, height - row);
        context->Dispatch(columns, (rows + 7) / 8, 1);
        ID3D11UnorderedAccessView* empty = nullptr;
        context->CSSetUnorderedAccessViews(0, 1, &empty, nullptr);
        std::fill(std::begin(inputs), std::end(inputs), nullptr);
        context->CSSetShaderResources(0, 3, inputs);
        context->CSSetShader(nullptr, nullptr, 0);
        if (row + rows < height)
        {
            co_await IncrementalTask::Pause{};
        }
    }
    result = S_OK;
}

// Evaluate the same model in one dispatch for offline tools and fixtures.
inline HRESULT MakeApertureMaterialMask(ID3D11Device* device, ID3D11DeviceContext* context,
                                       const std::vector<ApertureDescriptor>& features, unsigned width,
                                       unsigned height, ID3D11UnorderedAccessView* output)
{
    HRESULT result = E_FAIL;
    auto task = MakeApertureMaterialMaskIncrementally(device, context, features, width, height, output,
                                                      false, result);
    task.Resume();
    return result;
}
} // namespace ws
