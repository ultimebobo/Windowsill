// Chain Skyrim's world-to-post-processing call without touching DXGI or image-space hooks.
#include "rendering/SceneRenderHook.h"
#include "rendering/Renderer.h"
#include "core/PerformanceProfiler.h"

namespace ws
{
namespace
{
using PostProcess = void (*)(std::uint32_t);
PostProcess nextPostProcess{};

// Resolve the unique direct call inside Main::Draw using its unwind bounds.
std::uintptr_t FindPostProcessCall(std::uintptr_t draw, std::uintptr_t postProcess)
{
    DWORD64 imageBase{};
    const auto* function = RtlLookupFunctionEntry(draw, &imageBase, nullptr);
    if (!function || imageBase != REL::Module::get().base() || imageBase + function->BeginAddress != draw)
    {
        return 0;
    }

    std::uintptr_t match{};
    constexpr auto callSize = 5;
    for (auto address = draw; address + callSize <= imageBase + function->EndAddress; ++address)
    {
        const auto* code = reinterpret_cast<const std::uint8_t*>(address);
        if (*code != 0xE8)
        {
            continue;
        }
        std::int32_t displacement{};
        std::memcpy(&displacement, code + 1, sizeof(displacement));
        if (address + callSize + displacement == postProcess)
        {
            if (match)
            {
                return 0;
            }
            match = address;
        }
    }
    return match;
}

// Composite the scene, then forward the engine call with its original argument.
void BeforePostProcess(std::uint32_t output)
{
    auto* graphics = profiling::ActiveRecorder() ? RE::BSGraphics::State::GetSingleton() : nullptr;
    const auto frame = graphics ? graphics->GetFrameCount() : 0;
    profiling::WorldFrame(frame);
    // End the plugin callback timer before invoking the engine post-processing call.
    {
        profiling::Callback callback(profiling::Phase::RenderCallback, frame);
        try
        {
            Renderer::Get().Render();
        }
        catch (const std::exception& error)
        {
            spdlog::error("Windowsill scene render failed: {}", error.what());
        }
    }
    nextPostProcess(output);
}
} // namespace

// Patch the world caller so detours on the post-processing function still run.
bool InstallSceneRenderHook()
{
    if (nextPostProcess)
    {
        return true;
    }
    // The VR Address Library maps the same IDs as SE to the corresponding VR functions.
    const auto draw = REL::RelocationID(35560, 36559, 35560).address();
    const auto postProcess = REL::RelocationID(100430, 107148, 100430).address();
    const auto call = FindPostProcessCall(draw, postProcess);
    if (!call)
    {
        spdlog::error("Could not locate the main world-to-post-processing call");
        return false;
    }
    nextPostProcess = reinterpret_cast<PostProcess>(postProcess);
    SKSE::GetTrampoline().write_call<5>(call, BeforePostProcess);
    spdlog::info("Installed scene-color hook before post-processing (Main::Draw + 0x{:X})", call - draw);
    return true;
}
} // namespace ws
