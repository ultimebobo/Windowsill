// Select the current room and scene targets for each world frame.
#include "rendering/Renderer.h"
#include "rendering/RenderPipeline.h"
#include "scene/Scene.h"
#include "environment/EnvironmentSampling.h"
#include "config/SettingsStore.h"
#include "rendering/RoomDepth.h"
#include "rendering/SceneryViewImage.h"
#include <cstddef>

namespace ws
{
namespace
{
// The flat camera cache stores inline view data. The cross-runtime library type omits this payload.
struct FlatCameraCacheEntry
{
    const RE::NiCamera* camera;
    RE::BSGraphics::ViewData view;
    std::byte trailingEngineData[0x30];
};
static_assert(sizeof(FlatCameraCacheEntry) == 0x290 && offsetof(FlatCameraCacheEntry, view) == 0x10);

// Inspect the cached world camera even if another pass published a different camera afterward.
bool DesktopRoomDepthIsReversed(const RE::NiCamera& camera, const RE::BSGraphics::State& graphics,
                                float nearPlane, float farPlane)
{
    const auto& cache = graphics.GetRuntimeData().cameraDataCacheA;
    const auto* data = reinterpret_cast<const std::byte*>(cache.data());
    bool foundWorldCamera = false;
    for (std::size_t index = 0; data && index < cache.size(); ++index)
    {
        const auto* entry = data + index * sizeof(FlatCameraCacheEntry);
        const RE::NiCamera* entryCamera{};
        std::memcpy(&entryCamera, entry, sizeof(entryCamera));
        if (entryCamera != &camera)
        {
            continue;
        }
        foundWorldCamera = true;
        float projection[4][4];
        constexpr auto offset = offsetof(FlatCameraCacheEntry, view) + offsetof(RE::BSGraphics::ViewData, projMat);
        std::memcpy(projection, entry + offset, sizeof(projection));
        if (UsesReversedPerspectiveDepth(projection, nearPlane, farPlane))
        {
            return true;
        }
    }
    if (!foundWorldCamera)
    {
        if (auto* shadows = RE::BSGraphics::RendererShadowState::GetSingleton())
        {
            const auto view = shadows->GetRuntimeData().cameraData.getEye(0);
            return UsesReversedPerspectiveDepth(view.projMat.m, nearPlane, farPlane);
        }
    }
    return false;
}

// Reproduce the desktop world projection with the render pass's current jitter.
SceneCamera DesktopCamera(RE::NiCamera& camera, const RE::BSGraphics::State& graphics, bool floatRoomDepth)
{
    SceneCamera result;
    std::memcpy(result.view.m, camera.GetRuntimeData().worldToCam, sizeof(result.view.m));
    const auto& frustum = camera.GetRuntimeData2().viewFrustum;
    Mat4 stableView{};
    result.reconstructedJitter =
        !frustum.bOrtho && StablePresentationProjection(result.view, frustum.fLeft, frustum.fRight,
                                                        frustum.fBottom, frustum.fTop, stableView);
    if (result.reconstructedJitter)
    {
        result.view = ShiftProjection(stableView, SafeFloat(graphics.projectionPosScaleX, 0, -0.01f, 0.01f),
                                     SafeFloat(graphics.projectionPosScaleY, 0, -0.01f, 0.01f));
    }
    result.position = {camera.world.translate.x, camera.world.translate.y, camera.world.translate.z};
    result.nearPlane = camera.GetNearPlane();
    result.farPlane = frustum.fFar;
    result.glassView = result.view;
    if (!frustum.bOrtho && std::isfinite(result.farPlane) && result.nearPlane > 0 &&
        result.farPlane > result.nearPlane)
    {
        result.reversedRoomDepth = floatRoomDepth &&
                                   DesktopRoomDepthIsReversed(camera, graphics, result.nearPlane, result.farPlane);
        result.glassView = CameraRelativePerspective(result.view, result.nearPlane, result.farPlane,
                                                     result.reversedRoomDepth);
        result.glassOrigin = result.position;
    }
    return result;
}

// Read the jittered eye projections and preserve their native depth convention for the glass.
bool ReadStereoCameras(std::array<SceneCamera, 2>& cameras, bool floatRoomDepth)
{
    auto* shadows = RE::BSGraphics::RendererShadowState::GetSingleton();
    if (!shadows)
    {
        return false;
    }
    auto& state = shadows->GetVRRuntimeData();
    for (unsigned eye = 0; eye < cameras.size(); ++eye)
    {
        const auto position = state.posAdjust.getEye(eye);
        auto& camera = cameras[eye];
        camera.position = {position.x, position.y, position.z};
        const auto view = state.cameraData.getEye(eye);
        camera.view = AbsoluteEyeProjection(view.viewProjMat.m, camera.position);
        camera.glassView = RelativeEyeProjection(view.viewProjMat.m);
        camera.glassOrigin = camera.position;
        camera.nearPlane = state.viewNear;
        camera.farPlane = state.viewFar;
        camera.reversedRoomDepth =
            floatRoomDepth && UsesReversedPerspectiveDepth(view.projMat.m, camera.nearPlane, camera.farPlane);
        if (camera.reversedRoomDepth)
        {
            camera.view = ConventionalViewDepth(camera.view);
        }
        Mat4 inverse;
        if (!Inverse(camera.view, inverse))
        {
            return false;
        }
    }
    return true;
}
} // namespace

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
    const auto settings = live.Read().current;
    if (settings->diagnostics && !previousDiagnostics)
    {
        pipeline->RequestSceneryReplay();
        exteriorViewCaptured = false;
    }
    previousDiagnostics = settings->diagnostics;
    if (!settings->enabled)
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
    const bool captureExterior = settings->diagnostics && !exteriorViewCaptured && cell->IsExteriorCell();
    if ((!packet || packet->panes.empty() || !packet->exterior) && !captureExterior)
    {
        pipeline->ResetTransient();
        return;
    }
    if (packet && cell->GetFormID() != packet->cell)
    {
        return;
    }
    auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
    const auto* graphics = RE::BSGraphics::State::GetSingleton();
    if (!renderer || !graphics)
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
    const bool floatRoomDepth = HasFloatStencilDepth(*gameDepth);
    const auto& resolution = graphics->GetRuntimeData();
    const SceneView scene{gameColor,
                          gameDepth,
                          graphics->screenWidth,
                          graphics->screenHeight,
                          resolution.dynamicResolutionWidthRatio,
                          resolution.dynamicResolutionHeightRatio};
    std::array<SceneCamera, 2> cameras;
    const bool stereo = REL::Module::IsVR();
    if (stereo)
    {
        if (!ReadStereoCameras(cameras, floatRoomDepth))
        {
            return;
        }
    }
    else
    {
        auto* camera = RE::Main::WorldRootCamera();
        if (!camera)
        {
            return;
        }
        cameras.front() = DesktopCamera(*camera, *graphics, floatRoomDepth);
    }
    if (captureExterior)
    {
        if (const auto directory = SKSE::log::log_directory())
        {
            ComPtr<ID3D11Device> device;
            ComPtr<ID3D11DeviceContext> context;
            gameColor->GetDevice(&device);
            device->GetImmediateContext(&context);
            const auto result =
                SaveSceneryView(*context.Get(), *gameColor, *directory / "Windowsill-exterior-view.dds");
            const auto& camera = cameras.front();
            spdlog::info("Exterior diagnostic image: {:08X}; camera=({:.3f},{:.3f},{:.3f})",
                         static_cast<unsigned>(result), camera.position.x, camera.position.y, camera.position.z);
            spdlog::info("Exterior diagnostic forward=({:.6f},{:.6f},{:.6f})", camera.view.m[3][0],
                         camera.view.m[3][1], camera.view.m[3][2]);
            exteriorViewCaptured = SUCCEEDED(result);
        }
        pipeline->ResetTransient();
        return;
    }
    if (!packet)
    {
        return;
    }
    pipeline->Render(scene, packet, std::span(cameras).first(stereo ? 2 : 1), AnimationTime());
}
} // namespace ws
