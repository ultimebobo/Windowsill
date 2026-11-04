#pragma once
#include "core/PCH.h"

namespace ws
{
// Restores the host context on every exit path and releases temporary pipeline bindings.
struct PipelineStateGuard
{
    ID3D11DeviceContext1* context;
    ComPtr<ID3DDeviceContextState> previous;
    PipelineStateGuard(ID3D11DeviceContext1* c, ID3DDeviceContextState* s) : context(c)
    {
        context->SwapDeviceContextState(s, &previous);
    }
    PipelineStateGuard(const PipelineStateGuard&) = delete;
    PipelineStateGuard& operator=(const PipelineStateGuard&) = delete;
    ~PipelineStateGuard()
    {
        context->ClearState();
        if (previous)
        {
            context->SwapDeviceContextState(previous.Get(), nullptr);
        }
    }
};
} // namespace ws
