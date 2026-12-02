// Initialize Windowsill and connect its runtime components to SKSE.
#include "plugin/Windowsill.h"
#include "core/GameTaskPump.h"
#include "core/PerformanceProfiler.h"
#include "BuildIdentity.h"
#include "plugin/GlassTuning.h"
#include "rendering/SceneRenderHook.h"

SKSEPluginInfo(.Version = {1, 0, 0, 0}, .Name = "Windowsill"sv, .Author = "ultimebobo"sv,
               // CommonLibSSE-NG selects engine layouts for each runtime. Declaring this Dependent
               // without the post-629 flag makes SKSE reject the DLL before SKSEPlugin_Load is called.
               .StructCompatibility = SKSE::StructCompatibility::Independent,
               .RuntimeCompatibility = SKSE::VersionIndependence::AddressLibrary);

namespace
{
bool sceneHookInstalled{};

// Refresh console changes and scene state on the game thread.
void UpdateScene()
{
    const auto* profiler = ws::profiling::ActiveRecorder();
    auto* graphics = profiler ? RE::BSGraphics::State::GetSingleton() : nullptr;
    auto* ui = profiler ? RE::UI::GetSingleton() : nullptr;
    ws::profiling::Callback callback(ws::profiling::Phase::GameUpdate,
                                     graphics ? graphics->GetFrameCount() : 0, ui && ui->GameIsPaused());
    static bool first = true;
    if (first)
    {
        spdlog::info("Game-thread scene updates active");
        first = false;
    }
    {
        ws::profiling::Scope preview(ws::profiling::Phase::GlassPreview);
        ws::RefreshGlassPreview();
    }
    try
    {
        ws::Scene::Get().Tick();
    }
    catch (const std::exception& error)
    {
        spdlog::error("Scene update failed: {}", error.what());
    }
}

// Schedule scene updates independently of rendering.
void StartScenePump()
{
    const auto* tasks = SKSE::GetTaskInterface();
    if (!tasks)
    {
        spdlog::error("SKSE task interface unavailable; scene updates cannot run");
        return;
    }
    // A jthread destructor joins its worker. Keep the scheduler alive past DLL detach.
    if (ws::ProcessLifetime<ws::GameTaskPump>().Start([tasks](ws::GameTaskPump::Task task)
                                                      { tasks->AddTask(std::move(task)); }, UpdateScene))
    {
        spdlog::info("Started independent game-thread scene scheduler");
    }
}

// Install runtime integrations once engine data is ready and reset scenes on save transitions.
void OnSkseMessage(SKSE::MessagingInterface::Message* message)
{
    switch (message->type)
    {
    case SKSE::MessagingInterface::kPostPostLoad:
        sceneHookInstalled = ws::InstallSceneRenderHook();
        if (!sceneHookInstalled)
        {
            spdlog::error("Could not install D3D11 renderer; no window changes applied");
        }
        break;
    case SKSE::MessagingInterface::kDataLoaded:
        if (sceneHookInstalled)
        {
            ws::RegisterGlassConsole();
            ws::RegisterSettingsMenu();
        }
        StartScenePump();
        break;
    case SKSE::MessagingInterface::kPreLoadGame:
    case SKSE::MessagingInterface::kNewGame:
        ws::Scene::Get().Reset();
        break;
    default:
        break;
    }
}
} // namespace

// Load settings and register the lifecycle listener on supported Skyrim runtimes.
SKSEPluginLoad(const SKSE::LoadInterface* skse)
{
    SKSE::Init(skse, SKSE::InitInfo{.log = false, .trampoline = true, .trampolineSize = 32});
    const auto directory = SKSE::log::log_directory();
    if (directory)
    {
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(
            (*directory / L"Windowsill.log").string(), true);
        spdlog::set_default_logger(std::make_shared<spdlog::logger>("Windowsill", sink));
        spdlog::set_level(spdlog::level::info);
        spdlog::flush_on(spdlog::level::info);
    }
    const auto version = skse->RuntimeVersion();
    spdlog::info("Windowsill 1.0.0; runtime {}", version.string());
    const std::array supported{REL::Version{1, 5, 97, 0},   REL::Version{1, 6, 640, 0},
                               REL::Version{1, 6, 659, 0},  REL::Version{1, 6, 1170, 0},
                               REL::Version{1, 6, 1179, 0}, REL::Version{1, 7, 99, 0},
                               REL::Version{1, 7, 104, 0}};
    if (skse->IsEditor() || std::find(supported.begin(), supported.end(), version) == supported.end())
    {
        spdlog::error("Runtime is outside the target list; refusing to install hooks");
        return false;
    }
    spdlog::info("Build {}; module {}", ws::buildIdentifier, ws::profiling::ModulePath());
    ws::config.Load();
    if (directory)
    {
        ws::config.mappingLogDirectory = *directory;
    }
    if (ws::config.performanceProfiling && directory)
    {
        const auto trace = ws::profiling::Start(*directory, ws::buildIdentifier, version.string());
        spdlog::info("Gameplay profiling configured: {} (world callback cadence, not DXGI Present)",
                     trace.string());
    }
    auto* messaging = SKSE::GetMessagingInterface();
    return messaging && messaging->RegisterListener(OnSkseMessage);
}
