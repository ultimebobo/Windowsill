// Queue bounded before-transition buffer copies for comparison with the rendered scenery inputs.
#pragma once
#include "scene/SceneryDiagnostics.h"

namespace ws
{
// Freeze diagnostic bytes without replacing the buffers used by the production renderer.
inline void CaptureSceneryProbe(ID3D11DeviceContext& context, Draw& draw, unsigned& retainedBytes)
{
    constexpr unsigned maximumBytes = 16u * 1024 * 1024;
    if (!DiagnoseScenery(draw) || !draw.vertices || !draw.indices || retainedBytes >= maximumBytes)
    {
        return;
    }
    D3D11_BUFFER_DESC vertices{}, indices{};
    draw.vertices->GetDesc(&vertices);
    draw.indices->GetDesc(&indices);
    const auto size = std::uint64_t(vertices.ByteWidth) + indices.ByteWidth;
    if (size > maximumBytes - retainedBytes)
    {
        return;
    }
    ComPtr<ID3D11Device> device;
    context.GetDevice(&device);
    // Allocate and queue a copy while the caller owns the engine's renderer lock.
    const auto copy = [&](ID3D11Buffer* source, D3D11_BUFFER_DESC descriptor)
    {
        descriptor.Usage = D3D11_USAGE_STAGING;
        descriptor.BindFlags = descriptor.MiscFlags = descriptor.StructureByteStride = 0;
        descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> result;
        if (SUCCEEDED(device->CreateBuffer(&descriptor, nullptr, &result)))
        {
            context.CopyResource(result.Get(), source);
        }
        return result;
    };
    auto vertexCopy = copy(draw.vertices.Get(), vertices);
    auto indexCopy = copy(draw.indices.Get(), indices);
    if (vertexCopy && indexCopy)
    {
        draw.probeVertices = std::move(vertexCopy);
        draw.probeIndices = std::move(indexCopy);
        retainedBytes += static_cast<unsigned>(size);
    }
}
} // namespace ws
