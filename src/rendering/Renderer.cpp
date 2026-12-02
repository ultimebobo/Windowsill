// Select the current room and scene targets for each world frame.
#include "rendering/Renderer.h"
#include "rendering/RenderPipeline.h"
#include "scene/Scene.h"
#include "environment/EnvironmentSampling.h"
#include "config/SettingsStore.h"

namespace ws
{
// Bind the engine-facing renderer to its configuration and captured frames.
Renderer::Renderer(const Config& settings, const SettingsStore& live, FrameSource& frames)
    : live(live), frames(frames), pipeline(std::make_unique<RenderPipeline>(settings, live))
{
}
// Release the owned pipeline where normal destruction is safe.
Renderer::~Renderer() = default;

// Keep the renderer and its engine resources alive until process exit.
Renderer& Renderer::Get()
{
    // Engine and GPU owners may be gone at DLL detach; see ProcessLifetime.h.
    static auto* instance = new Renderer(config, GameSettings(), Scene::Get());
    return *instance;
}
// Validate the current scene and pass active render targets to the pipeline.
void Renderer::Render()
{
    // Read the live switch before accessing scene frames or graphics resources.
    if (!live.Read().current->enabled)
    {
        return;
    }
    if (auto* main = RE::Main::GetSingleton(); main && main->GetRuntimeData().quitGame)
    {
        return;
    }
    auto* ui = RE::UI::GetSingleton();
    if (!ui || ui->GameIsPaused() || ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) ||
        ui->IsMenuOpen(RE::MainMenu::MENU_NAME) || ui->IsMenuOpen(RE::MapMenu::MENU_NAME) ||
        ui->IsMenuOpen(RE::Console::MENU_NAME))
    {
        return;
    }
    auto* player = RE::PlayerCharacter::GetSingleton();
    const bool loading = !player || player->GetPlayerFlags().isLoading;
    auto* cell = loading ? nullptr : player->GetParentCell();
    auto* tes = RE::TES::GetSingleton();
    if (!CellAvailable(loading, cell && cell->IsAttached(),
                       cell && tes && tes->interiorCell == (cell->IsInteriorCell() ? cell : nullptr)))
    {
        return;
    }
    auto [packet, transitioning] = frames.GetFrame();
    if (transitioning)
    {
        return;
    }
    if (!packet || packet->panes.empty() || !packet->exterior)
    {
        pipeline->ResetTransient();
        return;
    }
    if (cell->GetFormID() != packet->cell)
    {
        return;
    }
    auto* camera = RE::Main::WorldRootCamera();
    auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
    const auto* graphics = RE::BSGraphics::State::GetSingleton();
    if (!camera || !renderer || !graphics)
    {
        return;
    }
    auto* gameDepth = reinterpret_cast<ID3D11ShaderResourceView*>(
        renderer->GetDepthStencilData().depthStencils[RE::RENDER_TARGET_DEPTHSTENCIL::kMAIN].depthSRV);
    auto* gameColor = reinterpret_cast<ID3D11RenderTargetView*>(
        renderer->GetRuntimeData().renderTargets[RE::RENDER_TARGET::kMAIN].RTV);
    if (!gameColor || !gameDepth)
    {
        return;
    }
    const auto& resolution = graphics->GetRuntimeData();
    const SceneView scene{gameColor,
                          gameDepth,
                          graphics->screenWidth,
                          graphics->screenHeight,
                          resolution.dynamicResolutionWidthRatio,
                          resolution.dynamicResolutionHeightRatio,
                          graphics->projectionPosScaleX,
                          graphics->projectionPosScaleY};
    pipeline->Render(scene, packet, *camera, AnimationTime());
}
} // namespace ws
