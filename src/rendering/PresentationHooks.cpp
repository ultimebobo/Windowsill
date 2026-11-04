#include "rendering/PresentationHooks.h"
#include <dxgi1_2.h>

namespace ws
{
namespace
{
constexpr unsigned presentSlot = 8;
constexpr unsigned present1Slot = 22;
PresentCallback renderCallback{};
void* renderReceiver{};
using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
PresentFn originalPresent{};
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
Present1Fn originalPresent1{};
thread_local bool presenting = false;
void BeforePresent(IDXGISwapChain* swap, UINT flags)
{
    if (flags & DXGI_PRESENT_TEST || presenting)
    {
        return;
    }
    presenting = true;
    static std::atomic_bool first{true};
    if (first.exchange(false))
    {
        spdlog::info("Presentation callback active");
    }
    try
    {
        renderCallback(renderReceiver, swap);
    }
    catch (const std::exception& e)
    {
        spdlog::error("Render failed: {}", e.what());
    }
    presenting = false;
}
HRESULT STDMETHODCALLTYPE PresentHook(IDXGISwapChain* swap, UINT sync, UINT flags)
{
    BeforePresent(swap, flags);
    const bool previous = presenting;
    presenting = true;
    const auto result = originalPresent(swap, sync, flags);
    presenting = previous;
    return result;
}
HRESULT STDMETHODCALLTYPE Present1Hook(IDXGISwapChain1* swap, UINT sync, UINT flags,
                                       const DXGI_PRESENT_PARAMETERS* parameters)
{
    BeforePresent(swap, flags);
    // Some wrappers implement Present1 by calling Present; avoid compositing twice.
    const bool previous = presenting;
    presenting = true;
    const auto result = originalPresent1(swap, sync, flags, parameters);
    presenting = previous;
    return result;
}
} // namespace
bool InstallPresentationHooks(IDXGISwapChain* swap, PresentCallback callback, void* receiver)
{
    if (!swap || !callback)
    {
        return false;
    }
    renderCallback = callback;
    renderReceiver = receiver;
    auto** table = *reinterpret_cast<void***>(swap);
    if (table[presentSlot] == reinterpret_cast<void*>(&PresentHook))
    {
        return true;
    }
    DWORD old{};
    if (!VirtualProtect(&table[presentSlot], sizeof(void*), PAGE_READWRITE, &old))
    {
        return false;
    }
    originalPresent = reinterpret_cast<PresentFn>(table[presentSlot]);
    InterlockedExchangePointer(&table[presentSlot], reinterpret_cast<void*>(&PresentHook));
    DWORD ignored{};
    VirtualProtect(&table[presentSlot], sizeof(void*), old, &ignored);
    spdlog::info("Installed DXGI Present hook (chains to existing hook)");
    ComPtr<IDXGISwapChain1> swap1;
    if (SUCCEEDED(swap->QueryInterface(IID_PPV_ARGS(&swap1))))
    {
        auto** table1 = *reinterpret_cast<void***>(swap1.Get());
        if (table1[present1Slot] != reinterpret_cast<void*>(&Present1Hook) &&
            VirtualProtect(&table1[present1Slot], sizeof(void*), PAGE_READWRITE, &old))
        {
            originalPresent1 = reinterpret_cast<Present1Fn>(table1[present1Slot]);
            InterlockedExchangePointer(&table1[present1Slot], reinterpret_cast<void*>(&Present1Hook));
            VirtualProtect(&table1[present1Slot], sizeof(void*), old, &ignored);
            spdlog::info("Installed DXGI Present1 hook");
        }
    }
    return true;
}
} // namespace ws
