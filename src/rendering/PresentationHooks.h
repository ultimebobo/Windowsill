#pragma once
#include "core/PCH.h"

namespace ws
{
using PresentCallback = void (*)(void*, IDXGISwapChain*);
// Chains existing DXGI hooks and calls the compositor once per actual presentation.
// The callback receiver must remain alive for the installed hook's lifetime.
bool InstallPresentationHooks(IDXGISwapChain* swap, PresentCallback callback, void* receiver);
} // namespace ws
