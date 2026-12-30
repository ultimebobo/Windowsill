// Resolve the room-depth view supplied by the game's shader resource bindings.
#pragma once
#include <d3d11.h>
#include <wrl/client.h>
#include <array>

namespace ws
{
// Recognize the room SRV format that can carry either float depth convention.
inline bool HasFloatStencilDepth(ID3D11ShaderResourceView& depth)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC description{};
    depth.GetDesc(&description);
    return description.Format == DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
}

// Resolve float room depth on the immediate context, where a renderer can provide a conventional copy.
template <class Context>
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ResolveRoomDepth(Context& immediate,
                                                                 ID3D11ShaderResourceView& depth,
                                                                 bool useReversedDepth)
{
    using Microsoft::WRL::ComPtr;
    if (useReversedDepth || !HasFloatStencilDepth(depth))
    {
        return &depth;
    }

    // Let depth providers substitute the SRV at bind time. Capture the effective view before
    // recording deferred draws, which do not go through the game's immediate-context bindings.
    constexpr unsigned depthSlot = 2;
    ComPtr<ID3D11ShaderResourceView> previous, resolved;
    immediate.PSGetShaderResources(depthSlot, 1, &previous);

    ComPtr<ID3D11DepthStencilView> output;
    immediate.OMGetRenderTargets(0, nullptr, &output);
    bool detach = false;
    if (output)
    {
        D3D11_DEPTH_STENCIL_VIEW_DESC outputDescription{};
        output->GetDesc(&outputDescription);
        ComPtr<ID3D11Resource> inputResource, outputResource;
        depth.GetResource(&inputResource);
        output->GetResource(&outputResource);
        detach = inputResource == outputResource && !(outputDescription.Flags & D3D11_DSV_READ_ONLY_DEPTH);
    }
    // Avoid a read/write hazard when the world pass leaves the writable room depth bound.
    std::array<ID3D11RenderTargetView*, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> targets{};
    unsigned targetCount = static_cast<unsigned>(targets.size());
    if (detach)
    {
        immediate.OMGetRenderTargets(targetCount, targets.data(), nullptr);
        while (targetCount && !targets[targetCount - 1])
        {
            --targetCount;
        }
        immediate.OMSetRenderTargetsAndUnorderedAccessViews(
            targetCount, targets.data(), nullptr, targetCount, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr,
            nullptr);
    }
    auto* requested = &depth;
    immediate.PSSetShaderResources(depthSlot, 1, &requested);
    immediate.PSGetShaderResources(depthSlot, 1, &resolved);
    auto* restore = previous.Get();
    immediate.PSSetShaderResources(depthSlot, 1, &restore);
    if (detach)
    {
        immediate.OMSetRenderTargetsAndUnorderedAccessViews(
            targetCount, targets.data(), output.Get(), targetCount, D3D11_KEEP_UNORDERED_ACCESS_VIEWS, nullptr,
            nullptr);
        for (auto* target : targets)
        {
            if (target)
            {
                target->Release();
            }
        }
    }
    return resolved;
}
} // namespace ws
