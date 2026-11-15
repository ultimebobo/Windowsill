// Capture the exterior and publish interior frames from the game thread.
#include "scene/Scene.h"
#include "config/SettingsStore.h"
#include "scene/ExteriorCapture.h"
#include "environment/EnvironmentSampling.h"
#include "scene/SceneDiscovery.h"
#include "scene/SceneTraversal.h"
#include "core/ProcessLifetime.h"
#include <numbers>

namespace ws
{
// Return the process-wide scene manager.
Scene& Scene::Get()
{
    // Engine and GPU owners may be gone at DLL detach; see ProcessLifetime.h.
    static auto* instance = new Scene(config, GameSettings());
    return *instance;
}
// Stop publishing a renderable interior frame.
void Scene::ClearFrame()
{
    std::shared_ptr<const Frame> previous;
    {
        std::scoped_lock lock(mutex);
        previous = std::move(frame);
    }
}
// Drop scene state when the game or save changes.
void Scene::Reset()
{
    std::scoped_lock updateLock(updateMutex);
    transitioning = true;
    ClearFrame();
    snapshot.reset();
    panes.clear();
    currentCell = 0;
    anchorDoor = 0;
    interiorHeight = {};
    loggedWeather = 0;
    lastCapture = {};
    lastPanes = {};
    lastWeatherLog = {};
    transition = {};
    lastStatus.clear();
    weatherTransition = {};
}
// Share the current immutable frame with the renderer.
FramePublication Scene::GetFrame()
{
    std::scoped_lock lock(mutex);
    const bool waiting = transitioning;
    return {waiting ? nullptr : frame, waiting};
}
// Log a scene status when its text changes.
void Scene::Status(std::string message)
{
    if (message != lastStatus)
    {
        spdlog::info("Scene: {}", message);
        lastStatus = std::move(message);
    }
}
// Apply one settings snapshot for the entire capture or interior update.
void Scene::ApplySettings()
{
    auto latest = live.Read().current;
    if (latest == appliedSettings)
    {
        return;
    }
    if (CaptureInputsChanged(settings, *latest))
    {
        lastCapture = {};
    }
    if (DiscoveryInputsChanged(settings, *latest))
    {
        lastPanes = {};
    }
    static_cast<LiveSettings&>(settings) = *latest;
    appliedSettings = std::move(latest);
}

// Advance scene capture for the player's current cell.
void Scene::Tick()
{
    std::scoped_lock updateLock(updateMutex);
    // Do not release or acquire graphics resources once engine shutdown starts.
    if (auto* main = RE::Main::GetSingleton(); main && main->GetRuntimeData().quitGame)
    {
        return;
    }
    auto* player = RE::PlayerCharacter::GetSingleton();
    auto* ui = RE::UI::GetSingleton();
    const bool loading = !player || player->GetPlayerFlags().isLoading || !ui ||
                         ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) || ui->IsMenuOpen(RE::MainMenu::MENU_NAME);
    auto* cell = loading ? nullptr : player->GetParentCell();
    auto* tes = RE::TES::GetSingleton();
    // The loading menu can disappear while the player's parent and TES still
    // describe different sides of a door transition. Never walk that scene.
    const bool available = CellAvailable(loading, cell && cell->IsAttached(),
                                        cell && tes && tes->interiorCell == (cell->IsInteriorCell() ? cell : nullptr));
    if (ui && ui->GameIsPaused() && available)
    {
        AnimationTime();
        return;
    }
    const auto state = transition.Observe(cell ? cell->GetFormID() : 0, available);
    if (state == SceneTransition::State::Waiting)
    {
        transitioning = true;
        AnimationTime(true);
        Status(loading ? "paused or loading" : "waiting for stable attached destination cell");
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (state == SceneTransition::State::Arrived)
    {
        ClearFrame();
        if (currentCell)
        {
            currentCell = anchorDoor = 0;
            panes.clear();
            // Keep the previous complete outdoor capture available for a quick return.
            const auto* world = cell->IsExteriorCell() ? player->GetWorldspace() : nullptr;
            if (world && snapshot && snapshot->worldspace == world->GetFormID() &&
                Distance2(snapshot->origin, ToVector(player->GetPosition())) <= settings.doorRadius * settings.doorRadius)
            {
                lastCapture = now;
            }
        }
        transitioning = false;
    }
    ApplySettings();
    AnimationTime();
    if (!settings.enabled)
    {
        Status("disabled");
        ClearFrame();
        return;
    }
    if (cell->IsExteriorCell())
    {
        ClearFrame();
        currentCell = 0;
        anchorDoor = 0;
        panes.clear();
        if (std::chrono::duration<float>(now - lastCapture).count() < settings.captureSeconds)
        {
            return;
        }
        CaptureExterior(*player, *tes, *cell, now);
        return;
    }
    UpdateInterior(*player, *cell, now);
}

// Refresh the retained scenery and exterior entrances when capture is due.
void Scene::CaptureExterior(RE::PlayerCharacter& player, RE::TES& tes, RE::TESObjectCELL& cell,
                            std::chrono::steady_clock::time_point now)
{
    lastCapture = now;
    auto captured = CaptureExteriorSnapshot(player, tes, settings, weatherTransition);
    auto fresh = std::move(captured.snapshot);
    if (!fresh)
    {
        Status("exterior worldspace unavailable");
        return;
    }
    if (!fresh->candidateDraws)
    {
        Status(fmt::format("exterior {:08X}: no supported GPU geometry ({} entrances)", cell.GetFormID(),
                           fresh->doors.size()));
        return;
    }
    if (fresh->geometry.empty())
    {
        Status("exterior geometry exceeds retention budget");
        return;
    }
    if (settings.diagnostics && (!snapshot || snapshot->worldspace != fresh->worldspace))
    {
        LogTextureDiagnostics(*fresh);
    }
    const auto candidates = fresh->candidateDraws;
    const auto& selection = captured.selection;
    if (!snapshot || snapshot->worldspace != fresh->worldspace || settings.diagnostics)
    {
        spdlog::info("Exterior snapshot: {} of {} supported draws ({} distant LOD), {} entrances, {:.1f}/{} "
                     "MiB retained; {} draws dropped by resource/draw budgets; {} draws use geometric normals",
                     fresh->geometry.size(), candidates,
                     std::count_if(fresh->geometry.begin(), fresh->geometry.end(),
                                   [](const Draw& d) { return d.distant; }),
                     fresh->doors.size(), fresh->retainedBytes / (1024.0 * 1024.0), settings.maxRetainedMiB,
                     candidates - fresh->geometry.size(), fresh->omittedNormalMaps);
        spdlog::info(
            "Exterior detail selection: {} segmented meshes, {} mesh-LOD ranges, {} hidden triangles omitted",
            selection.segmented, selection.meshLOD, selection.hiddenTriangles);
        spdlog::info("Exterior effects: {} supported effect surfaces, {} heat-distortion surfaces and {} "
                     "unsupported effect-fade surfaces excluded from color capture",
                     selection.effects, selection.refraction, selection.effectFades);
    }

    Status(fmt::format("exterior {:08X}: snapshot ready", cell.GetFormID()));
    snapshot = std::move(fresh);
    spdlog::debug("Captured {} outdoor draws and {} entrances", snapshot->geometry.size(),
                  snapshot->doors.size());
}

// Resolve the room's entrance, refresh its pane inputs, and publish a frame.
void Scene::UpdateInterior(RE::PlayerCharacter& player, RE::TESObjectCELL& cell,
                           std::chrono::steady_clock::time_point now)
{
    if (!snapshot)
    {
        Status(
            fmt::format("interior {:08X}: no exterior snapshot; go outdoors and return", cell.GetFormID()));
        ClearFrame();
        return;
    }
    const Door* link = ResolveEntrance(player, cell);
    if (!link)
    {
        Status(fmt::format("interior {:08X}: no entrance matches captured world {:08X} ({} stored entrances)",
                           cell.GetFormID(), snapshot->worldspace, snapshot->doors.size()));
        ClearFrame();
        return;
    }
    anchorDoor = link->exterior;
    if (currentCell != cell.GetFormID() || std::chrono::duration<float>(now - lastPanes).count() > 1.0f)
    {
        RefreshPanes(cell, *link, now);
    }
    const auto facade = BindBuildingFacade(*link, snapshot->shells, snapshot->buildingEntrances,
                                           snapshot->doors, settings.interiorScale);
    interiorHeight = facade.interiorHeight;
    auto next = BuildFrame(cell, facade);
    next->playerPosition = ToVector(player.GetPosition());
    if (!next->environment.current)
    {
        Status("exterior weather unavailable; original windows retained");
        ClearFrame();
        return;
    }
    LogEnvironment(next->environment, now);
    std::shared_ptr<const Frame> published = std::move(next);
    {
        std::scoped_lock lock(mutex);
        frame.swap(published);
    }
}

// Refresh the cell's pane inputs and report discovery coverage.
void Scene::RefreshPanes(RE::TESObjectCELL& cell, const Door& link,
                         std::chrono::steady_clock::time_point now)
{
    const bool changed = currentCell != cell.GetFormID();
    currentCell = cell.GetFormID();
    lastPanes = now;
    panes.clear();
    auto discovered = DiscoverPanes(cell, settings, changed);
    panes = std::move(discovered.panes);
    if (changed)
    {
        spdlog::info("Interior {:08X}: {} qualifying panes; used exterior door {:08X}, local shell {:08X}",
                     currentCell, panes.size(), link.exterior, link.host);
        spdlog::info("Exterior coverage for {:08X}: {} of {} draws, {} of {} supported structures retained "
                     "({} enabled structure references with loaded roots)",
                     currentCell, snapshot->geometry.size(), snapshot->candidateDraws,
                     snapshot->retainedStructures, snapshot->supportedStructures, snapshot->structureReferences);
        for (const auto& structure : snapshot->missingStructures)
        {
            auto* reference = RE::TESForm::LookupByID<RE::TESObjectREFR>(structure.owner);
            auto* base = reference ? reference->GetBaseObject() : nullptr;
            spdlog::info("Exterior structure absent: {:08X} {} ({})", structure.owner,
                         base ? ModelName(base) : "",
                         structure.hadCandidate ? "capture budget" : "no eligible broad opaque draw");
        }
    }
    Status(fmt::format("interior {:08X}: {} panes, {} window textures, {} unsupported shapes, {} without "
                       "usable aperture inputs",
                       currentCell, panes.size(), discovered.windowTextures, discovered.unsupported,
                       discovered.unprofiled));
}
// Keep the room's entrance stable, recovering a missing link when needed.
const Door* Scene::ResolveEntrance(RE::PlayerCharacter& player, RE::TESObjectCELL& cell)
{
    const Door* link = nullptr;
    float best = 1e30f;
    const auto position = ToVector(player.GetPosition());
    for (const auto& door : snapshot->doors)
    {
        if (door.cell == cell.GetFormID())
        {
            if (currentCell == cell.GetFormID() && anchorDoor == door.exterior &&
                interiorHeight.Contains(position.z))
            {
                link = &door;
                break;
            }
            const auto distance = Distance2(position, door.inside);
            if (distance < best)
            {
                best = distance;
                link = &door;
            }
        }
    }
    if (!link)
    {
        auto recovered = RecoverEntrance(*snapshot, cell, player, settings);
        if (recovered)
        {
            auto updated = std::make_shared<Snapshot>(*snapshot);
            updated->doors.push_back(*recovered);
            snapshot = std::move(updated);
            link = &snapshot->doors.back();
            spdlog::info("Recovered entrance from loaded interior door {:08X}", link->interior);
        }
    }

    return link;
}
// Assemble render inputs for the current room and its connected exterior shells.
std::shared_ptr<Frame> Scene::BuildFrame(RE::TESObjectCELL& cell, const BuildingFacade& facade)
{
    auto next = std::make_shared<Frame>();
    next->exterior = snapshot;
    for (const auto& pane : panes)
    {
        if (facade.interiorHeight.Contains(pane.center.z, pane.radius))
        {
            next->panes.push_back(pane);
        }
    }
    next->cell = currentCell;
    const auto& anchor = facade.anchor;
    next->host = anchor.host;
    next->exteriorEntrance = anchor.outside;
    next->hostOwners = facade.owners;
    next->hostVolume = facade.volume;
    next->entranceVolume = facade.entranceVolume;
    next->interiorHeight = facade.interiorHeight;
    next->portal = ExteriorToInterior(anchor.inside, anchor.insideYaw, anchor.outside, anchor.outsideYaw,
                                      settings.yawCorrectionDegrees * std::numbers::pi_v<float> / 180,
                                      settings.interiorScale);
    next->interiorScale = settings.interiorScale;
    auto* calendar = RE::Calendar::GetSingleton();
    const float hour = calendar ? calendar->GetHour() : snapshot->hour;
    next->environment = SampleEnvironment(snapshot.get(), hour, &weatherTransition);
    SampleClouds(*next);
    SamplePrecipitation(*next);

    if (auto* lighting = cell.GetLighting())
    {
        const auto c = lighting->ambient;
        next->reflection = {std::pow(c.red / 255.0f, 2.2f), std::pow(c.green / 255.0f, 2.2f),
                            std::pow(c.blue / 255.0f, 2.2f), 0};
    }

    return next;
}
// Report exterior weather changes while the player is inside.
void Scene::LogEnvironment(const Environment& environment, std::chrono::steady_clock::time_point now)
{
    if (loggedWeather != environment.current ||
        (settings.diagnostics && now - lastWeatherLog > std::chrono::seconds(10)))
    {
        loggedWeather = environment.current;
        lastWeatherLog = now;
        auto* sky = RE::Sky::GetSingleton();
        spdlog::info("Exterior environment: weather={:08X}, previous={:08X}, blend={:.3f}, climate={:08X}, "
                     "hour={:.2f}, source={}, sky colors={}, sky mode={}, sky clock={:.2f}",
                     environment.current, environment.previous, environment.weatherBlend, environment.climate,
                     environment.hour, environment.engineWeather ? "engine weather" : "retained weather",
                     environment.engineColors ? "engine evaluated" : "record fallback",
                     sky ? static_cast<unsigned>(sky->mode.get()) : 0, sky ? sky->currentGameHour : 0);
    }
}
} // namespace ws
