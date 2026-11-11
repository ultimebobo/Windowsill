// Select the current room, scene targets, and glass settings for each world frame.
#include "rendering/Renderer.h"
#include "rendering/RenderPipeline.h"
#include "scene/Scene.h"
#include "environment/EnvironmentSampling.h"
#include "plugin/GlassTuning.h"

namespace ws
{
// Bind the engine-facing renderer to its configuration and captured frames.
Renderer::Renderer(const Config& settings, FrameSource& frames)
    : frames(frames), pipeline(std::make_unique<RenderPipeline>(settings))
{
}
// Release the owned pipeline where normal destruction is safe.
Renderer::~Renderer() = default;

// Keep the renderer and its engine resources alive until process exit.
Renderer& Renderer::Get()
{
    // Engine and GPU owners may be gone at DLL detach; see ProcessLifetime.h.
    static auto* instance = new Renderer(config, Scene::Get());
    return *instance;
}
// Validate the current scene and pass a consistent glass preview to the pipeline.
void Renderer::Render()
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
    const auto preview = ReadGlassPreview();
    const auto glass = preview && !preview->compareWithIni ? std::optional{preview->values} : std::nullopt;
    const auto& resolution = graphics->GetRuntimeData();
    const SceneView scene{gameColor,
                          gameDepth,
                          graphics->screenWidth,
                          graphics->screenHeight,
                          resolution.dynamicResolutionWidthRatio,
                          resolution.dynamicResolutionHeightRatio,
                          graphics->projectionPosScaleX,
                          graphics->projectionPosScaleY};
    pipeline->Render(scene, packet, *camera, animationTime, glass);
}
} // namespace ws
