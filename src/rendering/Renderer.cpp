#include "rendering/Renderer.h"
#include "rendering/RenderPipeline.h"
#include "scene/Scene.h"
#include "environment/EnvironmentSampling.h"
#include "rendering/PresentationHooks.h"

namespace ws
{
Renderer::Renderer(const Config& settings, FrameSource& frames)
    : frames(frames), pipeline(std::make_unique<RenderPipeline>(settings))
{
}
Renderer::~Renderer() = default;
Renderer& Renderer::Get()
{
    // Engine and GPU owners may be gone at DLL detach; see ProcessLifetime.h.
    static auto* instance = new Renderer(config, Scene::Get());
    return *instance;
}
bool Renderer::Install()
{
    auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
    if (!renderer)
    {
        return false;
    }
    auto* swap = reinterpret_cast<IDXGISwapChain*>(renderer->GetRuntimeData().renderWindows[0].swapChain);
    if (!swap)
    {
        return false;
    }
    return InstallPresentationHooks(
        swap, [](void* receiver, IDXGISwapChain* chain) { static_cast<Renderer*>(receiver)->Render(chain); },
        this);
}
void Renderer::Render(IDXGISwapChain* swap)
{
    if (auto* main = RE::Main::GetSingleton(); main && main->GetRuntimeData().quitGame)
    {
        return;
    }
    const double animationTime = AnimationTime();
    auto packet = frames.GetFrame();
    if (!packet || packet->panes.empty() || !packet->exterior)
    {
        pipeline->ResetTransient();
        return;
    }
    auto* ui = RE::UI::GetSingleton();
    if (!ui || ui->GameIsPaused() || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) ||
        ui->IsMenuOpen(RE::MapMenu::MENU_NAME) || ui->IsMenuOpen(RE::Console::MENU_NAME))
    {
        return;
    }
    auto* player = RE::PlayerCharacter::GetSingleton();
    auto* cell = player ? player->GetParentCell() : nullptr;
    if (!cell || !cell->IsAttached() || cell->GetFormID() != packet->cell)
    {
        return;
    }
    auto* camera = RE::Main::WorldRootCamera();
    auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
    if (!camera || !renderer)
    {
        return;
    }
    auto* gameDepth = reinterpret_cast<ID3D11ShaderResourceView*>(
        renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGET_DEPTHSTENCIL::kMAIN].depthSRV);
    if (!gameDepth)
    {
        return;
    }
    pipeline->Render(swap, packet, *camera, gameDepth, animationTime);
}
} // namespace ws
