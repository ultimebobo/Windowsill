// Capture the exterior and publish interior frames from the game thread.
#include "scene/Scene.h"
#include "scene/SceneryDiagnostics.h"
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
// Stop suspended scene reads and transfer their retained collections into gradual cleanup.
void Scene::CancelCapture(profiling::CancelReason reason)
{
    profiling::CaptureContext context(exteriorJob ? exteriorJob->profilingId : 0,
                                      exteriorJob ? exteriorJob->result.profilingStage
                                                  : profiling::CaptureStage::None);
    profiling::Scope cancellation(profiling::Phase::Cancellation, 0, exteriorJob || paneJob);
    if (exteriorJob)
    {
        profiling::Observe(profiling::Phase::CaptureCancelled, static_cast<std::uint64_t>(reason),
                           exteriorJob->result.snapshot ? exteriorJob->result.snapshot->geometry.size() : 0,
                           true);
    }
    if (exteriorJob && exteriorJob->result.snapshot)
    {
        retiredSnapshots.push_back(std::move(exteriorJob->result.snapshot));
    }
    if (paneJob)
    {
        retiredResources.Retire(paneJob->result.panes);
    }
    exteriorJob.reset();
    paneJob.reset();
}
// Release cancelled collections and unused snapshots under one game-thread cleanup deadline.
void Scene::RetireSnapshots()
{
    profiling::Scope retirement(profiling::Phase::Retirement, retiredSnapshots.size());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(500);
    retiredResources.ReleaseUntil([] { return std::chrono::steady_clock::now(); }, deadline);
    for (auto current = retiredSnapshots.begin(); current != retiredSnapshots.end();)
    {
        if (current->use_count() != 1)
        {
            ++current;
            continue;
        }
        auto snapshot = std::const_pointer_cast<Snapshot>(*current);
        for (auto* geometry : {&snapshot->geometry,
                               snapshot->placementGeometry ? &*snapshot->placementGeometry : nullptr})
        {
            while (geometry && !geometry->empty())
            {
                if (std::chrono::steady_clock::now() >= deadline)
                {
                    return;
                }
                profiling::Scope release(profiling::Phase::RetireDraw);
                geometry->pop_back();
            }
        }
        current = retiredSnapshots.erase(current);
    }
}
// Drop scene state when the game or save changes.
void Scene::Reset()
{
    std::scoped_lock updateLock(updateMutex);
    transitioning = true;
    CancelCapture(profiling::CancelReason::SaveReset);
    paneCache.Clear();
    ClearFrame();
    if (snapshot)
    {
        retiredSnapshots.push_back(std::move(snapshot));
    }
    workFrame.Reset();
    lastEnvironmentSample = {};
    lastInteriorAttempt = {};
    panes.clear();
    currentCell = 0;
    anchorDoor = 0;
    crossings.clear();
    linkedRooms.clear();
    activeLinkedRoom.reset();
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
    if (!latest->enabled)
    {
        CancelCapture(profiling::CancelReason::Disabled);
        ClearFrame();
        Status("disabled");
    }
    else if (CaptureInputsChanged(settings, *latest) || DiscoveryInputsChanged(settings, *latest))
    {
        CancelCapture(profiling::CancelReason::SettingsChanged);
    }
    if (CaptureInputsChanged(settings, *latest))
    {
        lastCapture = {};
    }
    if (DiscoveryInputsChanged(settings, *latest))
    {
        lastPanes = {};
        paneCache.Clear();
    }
    static_cast<LiveSettings&>(settings) = *latest;
    appliedSettings = std::move(latest);
}

// Advance scene capture for the player's current cell.
void Scene::Tick()
{
    profiling::Scope tick(profiling::Phase::SceneTick);
    std::unique_lock updateLock(updateMutex, std::defer_lock);
    {
        profiling::Scope waiting(profiling::Phase::UpdateLock);
        updateLock.lock();
    }
    // Do not release or acquire graphics resources once engine shutdown starts.
    if (auto* main = RE::Main::GetSingleton(); main && main->GetRuntimeData().quitGame)
    {
        return;
    }
    // Apply the master switch even while paused and skip scene work while it is off.
    ApplySettings();
    if (auto* graphics = RE::BSGraphics::State::GetSingleton())
    {
        if (!workFrame.Enter(graphics->GetFrameCount()))
        {
            return;
        }
    }
    // Cleanup only releases retained owners, so it can progress while capture is disabled or loading.
    RetireSnapshots();
    if (!settings.enabled)
    {
        profiling::SetGameplay(false);
        return;
    }
    auto* player = RE::PlayerCharacter::GetSingleton();
    auto* ui = RE::UI::GetSingleton();
    const bool loading = !player || player->GetPlayerFlags().isLoading || !ui ||
                         ui->IsMenuOpen(RE::LoadingMenu::MENU_NAME) ||
                         ui->IsMenuOpen(RE::MainMenu::MENU_NAME);
    auto* cell = loading ? nullptr : player->GetParentCell();
    auto* tes = RE::TES::GetSingleton();
    // The loading menu can disappear while the player's parent and TES still
    // describe different sides of a door transition. Never walk that scene.
    const bool available =
        CellAvailable(loading, cell && cell->IsAttached(),
                      cell && tes && tes->interiorCell == (cell->IsInteriorCell() ? cell : nullptr));
    if (available && !(ui && ui->GameIsPaused()) && settings.enabled)
    {
        profiling::SetGameplay(true);
    }
    if (ui && ui->GameIsPaused() && available)
    {
        AnimationTime();
        profiling::SetGameplay(false);
        return;
    }
    const auto state = transition.Observe(cell ? cell->GetFormID() : 0, available);
    if (state == SceneTransition::State::Waiting)
    {
        transitioning = true;
        CancelCapture(profiling::CancelReason::UnstableScene);
        AnimationTime(true);
        Status(loading ? "paused or loading" : "waiting for stable attached destination cell");
        if (loading)
        {
            profiling::SetGameplay(false);
        }
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (state == SceneTransition::State::Arrived)
    {
        activeLinkedRoom.reset();
        if (cell->IsExteriorCell())
        {
            linkedRooms.clear();
            crossings.clear();
        }
        CancelCapture(profiling::CancelReason::CellChanged);
        paneCache.Clear();
        lastPanes = {};
        ClearFrame();
        if (currentCell)
        {
            currentCell = anchorDoor = 0;
            panes.clear();
            // Keep the previous complete outdoor capture available for a quick return.
            const auto* world = cell->IsExteriorCell() ? player->GetWorldspace() : nullptr;
            if (world && snapshot && snapshot->worldspace == world->GetFormID() &&
                Distance2(snapshot->origin, ToVector(player->GetPosition())) <=
                    settings.doorRadius * settings.doorRadius)
            {
                lastCapture = now;
            }
        }
        transitioning = false;
    }
    textureCache.PruneExpired();
    AnimationTime();
    if (cell->IsExteriorCell())
    {
        const auto* world = player->GetWorldspace();
        if (snapshot && world && snapshot->worldspace != world->GetFormID())
        {
            retiredSnapshots.push_back(std::move(snapshot));
            lastCapture = {};
        }
        ClearFrame();
        currentCell = 0;
        anchorDoor = 0;
        panes.clear();
        if (!exteriorJob && std::chrono::duration<float>(now - lastCapture).count() < settings.captureSeconds)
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
    profiling::Scope coordinator(profiling::Phase::CaptureCoordinator);
    if (!exteriorJob)
    {
        profiling::Scope construction(profiling::Phase::CaptureConstruction);
        exteriorJob = std::make_unique<ExteriorJob>(settings, player, tes, weatherTransition, textureCache,
                                                   retiredResources);
    }
    profiling::CaptureContext context(exteriorJob->profilingId, exteriorJob->result.profilingStage);
    try
    {
        profiling::Scope slice(profiling::Phase::CaptureSlice);
        exteriorJob->task.RunSlice([] { return std::chrono::steady_clock::now(); },
                                   std::chrono::milliseconds(2));
    }
    catch (...)
    {
        CancelCapture(profiling::CancelReason::Failure);
        lastCapture = now;
        throw;
    }
    if (exteriorJob->task)
    {
        return;
    }
    profiling::Scope publication(profiling::Phase::CapturePublication);
    auto completed = std::move(exteriorJob);
    auto& captured = completed->result;
    auto fresh = std::move(captured.snapshot);
    lastCapture = std::chrono::steady_clock::now();
    if (fresh)
    {
        profiling::Observe(profiling::Phase::CaptureFinished, fresh->geometry.size(), fresh->retainedBytes);
    }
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
        std::vector<const Draw*> draws;
        draws.reserve(fresh->geometry.size());
        for (const auto& draw : fresh->geometry)
        {
            draws.push_back(&draw);
        }
        LogSceneryDiagnostics("capture", std::move(draws));
    }
    const auto candidates = fresh->candidateDraws;
    const auto& selection = captured.selection;
    if (!snapshot || snapshot->worldspace != fresh->worldspace || settings.diagnostics)
    {
        spdlog::info(
            "Exterior snapshot: {} of {} supported draws ({} distant LOD), {} entrances, {:.1f}/{} "
            "MiB retained; {} draws dropped by resource/draw budgets; {} draws use geometric normals",
            fresh->geometry.size(), candidates,
            std::count_if(fresh->geometry.begin(), fresh->geometry.end(),
                          [](const Draw& d) { return d.distant; }),
            fresh->doors.size(), fresh->retainedBytes / (1024.0 * 1024.0), settings.maxRetainedMiB,
            candidates - fresh->geometry.size(), fresh->omittedNormalMaps);
        spdlog::info("Exterior placement retained {} inputs with {} building owners over the placement budget",
                     fresh->PlacementGeometry().size(), fresh->incompletePlacementOwners.size());
        spdlog::info(
            "Exterior detail selection: {} segmented meshes, {} mesh-LOD ranges, {} hidden triangles omitted",
            selection.segmented, selection.meshLOD, selection.hiddenTriangles);
        spdlog::info("Exterior segment visibility: {} clean renderer caches, {} dirty authored sets",
                     selection.segmentCaches, selection.dirtySegments);
        spdlog::info("Distant tree capture: {} candidates, {} source buffers, {} valid layouts, {} atlas "
                     "materials, {} instance buffers, {} retained instances",
                     selection.treeCaptureStages[0], selection.treeCaptureStages[1],
                     selection.treeCaptureStages[2], selection.treeCaptureStages[3],
                     selection.treeCaptureStages[4], selection.treeCaptureStages[5]);
        spdlog::info("Exterior LOD roots: {} terrain draws, {} distant object draws, {} tree instances, {} "
                     "master-root draws",
                     selection.lodRootDraws[0] + selection.lodRootDraws[1], selection.lodRootDraws[2],
                     selection.lodRootDraws[3], selection.lodRootDraws[4]);
        if (selection.captureProbes)
        {
            for (unsigned root = 0; root < selection.lodRootPresent.size(); ++root)
            {
                spdlog::info(
                    "Exterior LOD root {}: present={} culled={} children={} geometry={} hiddenGeometry={}", root,
                    selection.lodRootPresent[root], selection.lodRootCulled[root],
                    selection.lodRootChildren[root], selection.lodRootGeometries[root],
                    selection.lodRootHiddenGeometry[root]);
            }
        }
        spdlog::info("Exterior effects: {} supported effect surfaces, {} heat-distortion surfaces and {} "
                     "unsupported effect-fade surfaces excluded from color capture",
                     selection.effects, selection.refraction, selection.effectFades);
        spdlog::info("Scenery capture omissions: {} materials without retained diffuse, {} materials "
                     "select an engine render target",
                     selection.missingDiffuse, selection.renderTargetMaterials);
        for (unsigned type = 0; type < selection.unsupportedGeometry.size(); ++type)
        {
            if (selection.unsupportedGeometry[type])
            {
                spdlog::info("Scenery unsupported geometry type {}: {}", type,
                             selection.unsupportedGeometry[type]);
            }
        }
    }

    Status(fmt::format("exterior {:08X}: snapshot ready", cell.GetFormID()));
    if (snapshot)
    {
        retiredSnapshots.push_back(std::move(snapshot));
    }
    snapshot = std::move(fresh);
    spdlog::debug("Captured {} outdoor draws and {} entrances", snapshot->geometry.size(),
                  snapshot->doors.size());
}

// Resolve the room's entrance, refresh its pane inputs, and publish a frame.
void Scene::UpdateInterior(RE::PlayerCharacter& player, RE::TESObjectCELL& cell,
                           std::chrono::steady_clock::time_point now)
{
    if (!paneJob && now - lastInteriorAttempt < std::chrono::milliseconds(100))
    {
        return;
    }
    lastInteriorAttempt = now;
    if (!snapshot)
    {
        Status(
            fmt::format("interior {:08X}: no exterior snapshot; go outdoors and return", cell.GetFormID()));
        ClearFrame();
        return;
    }
    const Door* link = activeLinkedRoom ? &activeLinkedRoom->anchor : ResolveEntrance(player, cell);
    if (!link)
    {
        Status(fmt::format("interior {:08X}: no entrance matches captured world {:08X} ({} stored entrances)",
                           cell.GetFormID(), snapshot->worldspace, snapshot->doors.size()));
        ClearFrame();
        return;
    }
    anchorDoor = link->exterior;
    if (paneJob || currentCell != cell.GetFormID() || lastPanes == std::chrono::steady_clock::time_point{} ||
        std::chrono::duration<float>(now - lastPanes).count() > 1.0f)
    {
        RefreshPanes(cell, *link, now);
    }
    if (currentCell != cell.GetFormID())
    {
        return;
    }
    if (now - lastEnvironmentSample < std::chrono::milliseconds(100))
    {
        return;
    }
    lastEnvironmentSample = now;
    profiling::Scope publication(profiling::Phase::FramePublication);
    const auto facade = activeLinkedRoom ? *activeLinkedRoom :
        BindBuildingFacade(*link, snapshot->shells, snapshot->buildingEntrances,
                           snapshot->doors, settings.interiorScale);
    interiorHeight = facade.interiorHeight;
    for (const auto& crossing : crossings)
    {
        if (!interiorHeight.Contains(crossing.outside.z))
        {
            continue;
        }
        const auto known = std::ranges::find_if(linkedRooms, [&](const BuildingFacade& room)
        { return room.anchor.interior == crossing.interior; });
        if (known == linkedRooms.end())
        {
            const float correction = settings.yawCorrectionDegrees * std::numbers::pi_v<float> / 180;
            linkedRooms.push_back(ContinueBuildingFacade(facade, crossing, settings.interiorScale, correction));
        }
    }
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
void Scene::RefreshPanes(RE::TESObjectCELL& cell, const Door& link, std::chrono::steady_clock::time_point now)
{
    if (!paneJob)
    {
        paneJob = std::make_unique<PaneJob>(settings, cell, currentCell != cell.GetFormID(), paneCache,
                                            textureCache, retiredResources);
    }
    try
    {
        profiling::Scope discovery(profiling::Phase::PaneDiscovery);
        paneJob->task.RunSlice([] { return std::chrono::steady_clock::now(); }, std::chrono::milliseconds(2));
    }
    catch (...)
    {
        CancelCapture(profiling::CancelReason::Failure);
        throw;
    }
    if (paneJob->task)
    {
        return;
    }
    auto completed = std::move(paneJob);
    const bool changed = completed->changed;
    auto& discovered = completed->result;
    currentCell = cell.GetFormID();
    lastPanes = std::chrono::steady_clock::now();
    lastEnvironmentSample = {};
    panes = std::move(discovered.panes);
    crossings = std::move(discovered.crossings);
    if (changed)
    {
        spdlog::info("Interior {:08X}: {} qualifying panes; used exterior door {:08X}, local shell {:08X}",
                     currentCell, panes.size(), link.exterior, link.host);
        spdlog::info("Exterior coverage for {:08X}: {} of {} draws, {} of {} supported structures retained "
                     "({} enabled structure references with loaded roots)",
                     currentCell, snapshot->geometry.size(), snapshot->candidateDraws,
                     snapshot->retainedStructures, snapshot->supportedStructures,
                     snapshot->structureReferences);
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
            retiredSnapshots.push_back(std::move(snapshot));
            snapshot = std::move(updated);
            link = &snapshot->doors.back();
            spdlog::info("Recovered entrance from loaded interior door {:08X}", link->interior);
        }
    }

    // Keep virtual thresholds separate from real exterior entrances and shell ownership evidence.
    if (!link)
    {
        for (const auto& room : linkedRooms)
        {
            const auto distance = Distance2(position, room.anchor.inside);
            if (room.anchor.cell == cell.GetFormID() && distance < best)
            {
                best = distance;
                activeLinkedRoom = room;
                link = &activeLinkedRoom->anchor;
            }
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
