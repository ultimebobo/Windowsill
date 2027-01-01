// Capture the exterior scene and retain the geometry used to resolve window facades.
#include "scene/ExteriorCapture.h"
#include "scene/CaptureBudget.h"
#include "environment/EnvironmentSampling.h"
#include "scene/SceneDiscovery.h"
#include "scene/SceneTraversal.h"
#include "geometry/GeometryPolicy.h"
#include "geometry/MotionCapture.h"
#include "scene/ExteriorLODGlobals.h"
#include "scene/ExteriorLODRoots.h"
#include <REL/Offset2ID.h>
#include <RE/T/TESObjectLAND.h>

namespace ws
{
namespace
{
// Retain the current exterior LOD branches while the capture coroutine is suspended.
std::array<TerrainLODRoot, 5> RetainExteriorLODRoots(RE::TES& tes)
{
    if (!REL::Module::IsVR())
    {
        return {TerrainLODRoot{tes.lodLandRoot}, RE::BGSTerrainManager::GetLODLandRoot(),
                RE::BGSTerrainManager::GetLODObjectRoot(), RE::BGSTerrainManager::GetTreeNode(),
                RE::BGSTerrainManager::GetLODRoot()};
    }

    // Cache the global slots, whose current scene nodes can change between captures.
    static const auto globals = []
    {
        const REL::Offset2ID mappings;
        const auto& module = REL::Module::get();
        return FindVRTerrainLODGlobals({mappings.begin(), mappings.end()}, module.base(), module.version());
    }();
    std::array<TerrainLODRoot, 5> roots{TerrainLODRoot{tes.lodLandRoot}};
    for (std::size_t index = 0; index < globals.size(); ++index)
    {
        if (const auto* global = globals[index])
        {
            roots[index + 1] = *global;
        }
    }
    return roots;
}

// Label resumed work without measuring wall time while its coroutine is suspended.
void SetCaptureStage(ExteriorCapture& capture, profiling::CaptureStage stage)
{
    capture.profilingStage = stage;
    profiling::SetStage(stage);
}

// Identify scenery that can supply stationary facade geometry.
bool IsStationaryFacadeSurface(const Draw& draw)
{
    return !draw.water && !draw.motion && draw.billboards.empty() && !draw.distant &&
           !draw.decal && !draw.objectLODProxy && draw.effect.x == 0;
}
} // namespace

// Capture one exterior visit's loaded world geometry and matching doorway data.
IncrementalTask CaptureExteriorSnapshot(ExteriorCapture& result, RE::PlayerCharacter& player, RE::TES& tes,
                                        const Config& settings, WeatherTransition& transition,
                                        RetainedTextureCache& textures, DeferredReleaseQueue& retirement)
{
    auto* world = player.GetWorldspace();
    if (!world)
    {
        co_return;
    }
    auto fresh = std::make_shared<Snapshot>();
    result.snapshot = fresh;
    const auto candidateLimit = CaptureCandidateLimit(settings);
    fresh->geometry.reserve(candidateLimit);
    fresh->worldspace = world->GetFormID();
    fresh->origin = ToVector(player.GetPosition());
    fresh->captureRadius = settings.captureRadius;
    fresh->animationTime = AnimationTime();
    if (auto* calendar = RE::Calendar::GetSingleton())
    {
        fresh->hour = calendar->GetHour();
    }
    fresh->environment = SampleEnvironment(nullptr, fresh->hour, &transition);
    SetCaptureStage(result, profiling::CaptureStage::References);
    DeferredContainer<std::vector<RE::NiPointer<RE::TESObjectREFR>>> retainedReferences(&retirement);
    auto& references = retainedReferences.Get();
    co_await CollectExteriorReferences(tes, *world, player.GetPosition(),
                                       std::max(settings.captureRadius, settings.doorRadius + 4096),
                                       references);
    SetCaptureStage(result, profiling::CaptureStage::Doors);
    for (const auto& reference : references)
    {
        co_await IncrementalTask::Pause{};
        if (Distance2(ToVector(reference->GetPosition()), fresh->origin) >
            settings.doorRadius * settings.doorRadius)
        {
            continue;
        }
        if (auto door = DoorLink(reference.get()))
        {
            fresh->doors.push_back(*door);
        }
    }
    DeferredContainer<std::unordered_map<RE::BSGeometry*, RE::NiPointer<RE::BSGeometry>>>
        retainedGeometry(&retirement);
    auto& seen = retainedGeometry.Get();
    DeferredContainer<std::unordered_set<RE::FormID>> retainedStructures(&retirement);
    auto& structureRefs = retainedStructures.Get();
    const auto rootOwners = RetainExteriorLODRoots(tes);
    const std::array<RE::NiNode*, 5> sourceRoots{rootOwners[0].get(), rootOwners[1].get(), rootOwners[2].get(),
                                                 rootOwners[3].get(), rootOwners[4].get()};
    DeferredContainer<std::unordered_map<RE::BSGeometry*, std::pair<RE::NiPointer<RE::BSGeometry>, TerrainPatch>>>
        nativeTerrain(&retirement);
    const auto gridLength = tes.gridCells ? tes.gridCells->length : 0;
    for (unsigned x = 0; x < gridLength; ++x)
    {
        for (unsigned y = 0; y < gridLength; ++y)
        {
            co_await IncrementalTask::Pause{};
            auto* cell = tes.gridCells ? tes.gridCells->GetCell(x, y) : nullptr;
            const auto* coordinates = cell && cell->IsAttached() ? cell->GetCoordinates() : nullptr;
            const auto* land = coordinates ? cell->GetLand() : nullptr;
            if (!land || !land->loadedData)
            {
                continue;
            }
            for (const auto& shape : land->loadedData->geom)
            {
                if (shape)
                {
                    const auto center = shape->worldBound.center;
                    const TerrainPatch patch{
                        2 * coordinates->cellX + int(center.x >= coordinates->worldX + TerrainPatch::width),
                        2 * coordinates->cellY + int(center.y >= coordinates->worldY + TerrainPatch::width)};
                    nativeTerrain.Get().try_emplace(shape.get(), RE::NiPointer<RE::BSGeometry>{shape.get()}, patch);
                }
            }
        }
    }
    DeferredContainer<std::unordered_map<RE::NiNode*, std::pair<RE::NiPointer<RE::NiNode>, unsigned>>>
        objectBranches(&retirement);
    DeferredContainer<std::unordered_map<RE::FormID, unsigned>> objectReferences(&retirement);
    unsigned nextObjectGroup = 1;
    MotionCapture motion(fresh->animationTime, &retirement);
    unsigned skinGroup = 0;
    auto& selection = result.selection;
    selection.captureProbes = settings.diagnostics;
    // Capture one scenery shape and its supported animation and material data.
    auto collect = [&](RE::BSGeometry* geometry, RE::FormID owner, bool distant, bool staticDetail = false,
                       const RE::TESWaterForm* waterType = nullptr) -> IncrementalTask
    {
        if (fresh->geometry.size() >= candidateLimit || seen.contains(geometry))
        {
            co_return;
        }
        const float range = settings.captureRadius + geometry->worldBound.radius;
        if (!distant && Distance2(ToVector(geometry->worldBound.center), fresh->origin) > range * range)
        {
            co_return;
        }
        seen.emplace(geometry, RE::NiPointer<RE::BSGeometry>{geometry});
        if (geometry->GetType().get() == RE::BSGeometry::Type::kMultiStreamInstanceTriShape)
        {
            auto trees = CaptureDistantTrees(*geometry, &selection, &textures);
            for (auto& tree : trees)
            {
                co_await IncrementalTask::Pause{};
                if (fresh->geometry.size() < candidateLimit)
                {
                    fresh->geometry.push_back(std::move(tree));
                }
            }
            co_return;
        }
        auto property = geometry->GetGeometryRuntimeData().shaderProperty;
        if (!property || !property->material)
        {
            co_return;
        }
        if (property->GetMaterialType() != RE::BSShaderMaterial::Type::kWater)
        {
            co_await motion.Prepare(*geometry);
        }
        std::vector<EffectCurve> animation;
        if (property->GetMaterialType() == RE::BSShaderMaterial::Type::kEffect)
        {
            co_await CaptureEffectAnimationIncrementally(animation, property, fresh->animationTime);
        }
        if (property != geometry->GetGeometryRuntimeData().shaderProperty)
        {
            co_return;
        }
        if (geometry->GetGeometryRuntimeData().skinInstance)
        {
            auto parts = CaptureSkinnedGeometry(*geometry, owner, motion, &selection, &animation, &textures);
            if (parts.size() <= candidateLimit - fresh->geometry.size())
            {
                ++skinGroup;
                for (auto& part : parts)
                {
                    co_await IncrementalTask::Pause{};
                    part.captureDelay = AnimationTime() - fresh->animationTime;
                    part.distant |= distant;
                    part.skinGroup = skinGroup;
                    fresh->geometry.push_back(std::move(part));
                }
            }
        }
        else if (auto draw = CaptureGeometry(geometry, owner, GeometryUse::Exterior, &selection, &motion,
                                             waterType, &animation, &textures))
        {
            draw->captureDelay = AnimationTime() - fresh->animationTime;
            draw->distant |= distant;
            draw->facadeDetail = staticDetail && IsStationaryFacadeSurface(*draw);
            if (const auto patch = nativeTerrain.Get().find(geometry);
                draw->landscape && !draw->distant && patch != nativeTerrain.Get().end())
            {
                draw->terrainPatch = patch->second.second;
            }
            if (draw->distant && draw->objectLODProxy)
            {
                if (owner)
                {
                    const auto [entry, inserted] = objectReferences.Get().try_emplace(owner, nextObjectGroup);
                    draw->objectLODGroup = entry->second;
                    nextObjectGroup += inserted;
                }
                else if (auto* parent = geometry->parent; parent && parent != tes.objRoot &&
                         !std::ranges::contains(sourceRoots, parent))
                {
                    const auto [entry, inserted] = objectBranches.Get().try_emplace(
                        parent, RE::NiPointer<RE::NiNode>{parent}, nextObjectGroup);
                    draw->objectLODGroup = entry->second.second;
                    nextObjectGroup += inserted;
                }
            }
            fresh->geometry.push_back(std::move(*draw));
        }
    };
    SetCaptureStage(result, profiling::CaptureStage::Skyline);
    // Loaded landscape LOD forms the mountain skyline. Collect it before local
    // clutter can exhaust either the candidate limit or the retention budget.
    const auto collectLOD = [&](RE::BSGeometry* geometry, RE::FormID owner)
    { return collect(geometry, owner, true); };
    const auto lodRoots = ExteriorLODRoots(sourceRoots);
    for (unsigned index = 0; index < sourceRoots.size(); ++index)
    {
        const auto* root = sourceRoots[index];
        selection.lodRootPresent[index] = root != nullptr;
        selection.lodRootCulled[index] = root && root->GetAppCulled();
        selection.lodRootChildren[index] = root ? root->GetChildren().size() : 0;
    }
    for (auto* root : lodRoots)
    {
        const unsigned kind = static_cast<unsigned>(std::find(sourceRoots.begin(), sourceRoots.end(), root) -
                                                    sourceRoots.begin());
        if (settings.diagnostics)
        {
            co_await VisitGeometryIncrementally(
                RE::NiPointer<RE::NiAVObject>{root}, 0,
                [&](RE::BSGeometry* geometry, RE::FormID)
                {
                    ++selection.lodRootGeometries[kind];
                    selection.lodRootHiddenGeometry[kind] += geometry->GetAppCulled();
                },
                GeometryVisibility::IncludeCulled);
        }
        const auto before = fresh->geometry.size();
        co_await VisitGeometryIncrementally(RE::NiPointer<RE::NiAVObject>{root}, 0, collectLOD,
                                            GeometryVisibility::RespectCulling);
        selection.lodRootDraws[kind] += static_cast<unsigned>(fresh->geometry.size() - before);
    }
    const auto collectWater = [&](RE::BSGeometry* geometry, RE::FormID owner, bool distant,
                                  const RE::TESWaterForm* type) -> IncrementalTask
    {
        auto* property = geometry->GetGeometryRuntimeData().shaderProperty.get();
        if (property && property->GetMaterialType() == RE::BSShaderMaterial::Type::kWater)
        {
            return collect(geometry, owner, distant, false, type);
        }
        return {};
    };
    SetCaptureStage(result, profiling::CaptureStage::Water);
    // Copy loaded water surfaces even when the exterior camera does not face them.
    if (auto* water = RE::TESWaterSystem::GetSingleton())
    {
        struct WaterGeometry
        {
            RE::NiPointer<RE::BSGeometry> shape;
            const RE::TESWaterForm* type;
            RE::FormID owner;
        };
        DeferredContainer<std::vector<WaterGeometry>> retainedWater(&retirement);
        auto& surfaces = retainedWater.Get();
        RE::NiPointer<RE::NiAVObject> waterRoot;
        {
            const RE::BSSpinLockGuard guard(water->lock);
            if (water->worldSpace == world)
            {
                for (const auto& object : water->waterObjects)
                {
                    if (object && object->shape)
                    {
                        surfaces.push_back(
                            {RE::NiPointer<RE::BSGeometry>{object->shape.get()}, object->waterType, 0});
                    }
                }
                waterRoot = water->waterRoot;
            }
        }
        for (const auto& [shape, type, owner] : surfaces)
        {
            co_await IncrementalTask::Pause{};
            co_await collectWater(shape.get(), owner, false, type);
        }
        co_await VisitGeometryIncrementally(
            waterRoot, 0, [&](RE::BSGeometry* geometry, RE::FormID owner)
            { return collectWater(geometry, owner, false, nullptr); }, GeometryVisibility::IncludeCulled);
    }
    co_await VisitGeometryIncrementally(
        RE::NiPointer<RE::NiAVObject>{tes.objLODWaterRoot}, 0, [&](RE::BSGeometry* geometry, RE::FormID owner)
        { return collectWater(geometry, owner, true, world->lodWater); },
        GeometryVisibility::IncludeStructureBounds);
    co_await VisitGeometryIncrementally(RE::NiPointer<RE::NiAVObject>{tes.objLODWaterRoot}, 0, collectLOD,
                                        GeometryVisibility::RespectCulling);
    // Visit known references first. Root-only walks can retain static geometry
    // without a reference owner, making the host-shell exclusion ineffective.
    struct ExteriorDetail
    {
        RE::NiPointer<RE::NiAVObject> root;
        RE::FormID owner;
        bool staticDetail;
        bool tree;
    };
    SetCaptureStage(result, profiling::CaptureStage::Structures);
    DeferredContainer<std::vector<ExteriorDetail>> retainedDetails(&retirement);
    auto& detailRefs = retainedDetails.Get();
    detailRefs.reserve(references.size());
    for (const auto& ref : references)
    {
        co_await IncrementalTask::Pause{};
        // Detached actor roots can lose their user data before the later detail traversal.
        if (!CanCaptureReferenceGeometry(ref->GetFormType()))
        {
            continue;
        }
        if (Distance2(ToVector(ref->GetPosition()), fresh->origin) >
            settings.captureRadius * settings.captureRadius)
        {
            continue;
        }
        auto* root = ref->Get3D();
        auto* base = ref->GetBaseObject();
        if (!root || !base || IsEditorMarker(base) || ref->IsDisabled() || ref->IsDeleted())
        {
            continue;
        }
        const auto owner = ref->GetFormID();
        const auto radius = root->worldBound.radius;
        const bool staticDetail = base->Is(RE::FormType::Static, RE::FormType::MovableStatic);
        if (radius >= 256 && staticDetail && IsExteriorStructure(ModelName(base), radius))
        {
            if (structureRefs.insert(owner).second)
            {
                co_await VisitGeometryIncrementally(
                    RE::NiPointer<RE::NiAVObject>{root}, owner, [&](RE::BSGeometry* geometry, RE::FormID id)
                    { return collect(geometry, id, false); },
                    GeometryVisibility::IncludeStructureBounds);
            }
        }
        else
        {
            detailRefs.push_back(
                {RE::NiPointer<RE::NiAVObject>{root}, owner, staticDetail, base->Is(RE::FormType::Tree)});
        }
    }
    SetCaptureStage(result, profiling::CaptureStage::Details);
    const auto collectDetail = [&](RE::BSGeometry* geometry, RE::FormID owner)
    { return collect(geometry, owner, false); };
    for (const auto& [root, owner, staticDetail, tree] : detailRefs)
    {
        co_await IncrementalTask::Pause{};
        const bool recoverAnimatedRoot = staticDetail && root->GetAppCulled() && root->HasAnimation();
        co_await VisitGeometryIncrementally(
            root, owner, [&](RE::BSGeometry* geometry, RE::FormID id)
            { return collect(geometry, id, false, staticDetail); },
            ExteriorDetailVisibility(staticDetail, recoverAnimatedRoot, tree));
    }
    SetCaptureStage(result, profiling::CaptureStage::Roots);
    // Add terrain and other unreferenced scene geometry without duplicating it.
    co_await VisitGeometryIncrementally(RE::NiPointer<RE::NiAVObject>{tes.objRoot}, 0, collectDetail,
                                        GeometryVisibility::RespectCulling);
    co_await VisitGeometryIncrementally(RE::NiPointer<RE::NiAVObject>{tes.lodLandRoot}, 0, collectDetail,
                                        GeometryVisibility::RespectCulling);
    SetCaptureStage(result, profiling::CaptureStage::Shells);
    co_await DiscoverShells(*fresh, references, settings, retirement, &textures);
    SetCaptureStage(result, profiling::CaptureStage::AnimationCleanup);
    co_await motion.ReleaseInputs();
    DeferredContainer<std::unordered_set<RE::FormID>> discoveredShells(&retirement);
    for (const auto& shell : fresh->shells)
    {
        co_await IncrementalTask::Pause{};
        discoveredShells.Get().insert(shell.owner);
    }
    for (auto& draw : fresh->geometry)
    {
        co_await IncrementalTask::Pause{};
        // A window mesh alone does not represent the building's silhouette.
        if (!draw.windowCandidate && !draw.skinGroup && !draw.alphaBlend && IsStationaryFacadeSurface(draw) &&
            (structureRefs.contains(draw.owner) || discoveredShells.Get().contains(draw.owner)))
        {
            draw.structure = true;
            structureRefs.insert(draw.owner);
        }
    }
    const auto footprint = [&](const Draw& draw)
    {
        const float radius = SafeFloat(draw.radius, 0, 0, 1e6f);
        return radius * radius / std::max(1.f, Distance2(draw.center, fresh->origin));
    };
    SetCaptureStage(result, profiling::CaptureStage::Sorting);
    co_await SortIncrementally(fresh->geometry,
                               [&](const Draw& a, const Draw& buffer)
                               {
                                   if (!a.distant && !buffer.distant)
                                   {
                                       if (a.windowCandidate != buffer.windowCandidate)
                                       {
                                           return a.windowCandidate;
                                       }
                                       if (a.landscape != buffer.landscape)
                                       {
                                           return a.landscape;
                                       }
                                       if (a.structure != buffer.structure)
                                       {
                                           return a.structure;
                                       }
                                       if (a.structure)
                                       {
                                           return footprint(a) > footprint(buffer);
                                       }
                                   }
                                   return CaptureBefore(a.distant, Distance2(a.center, fresh->origin),
                                                        buffer.distant,
                                                        Distance2(buffer.center, fresh->origin));
                               });

    fresh->candidateDraws = fresh->geometry.size();
    fresh->structureReferences = structureRefs.size();
    profiling::Observe(profiling::Phase::CaptureCounts, fresh->candidateDraws, fresh->structureReferences);
    // Keep known structure owners even when their meshes could not be captured.
    fresh->missingStructures.reserve(structureRefs.size());
    for (auto owner : structureRefs)
    {
        co_await IncrementalTask::Pause{};
        fresh->missingStructures.push_back({owner});
    }
    if (settings.diagnostics)
    {
        co_await SortIncrementally(fresh->missingStructures,
                                   [](const auto& a, const auto& b) { return a.owner < b.owner; });
    }
    SetCaptureStage(result, profiling::CaptureStage::Budget);
    co_await RetainWithinBudgetIncrementally(*fresh, settings, &retirement,
                                            RE::BSGraphics::Renderer::GetSingleton());
    if (!settings.diagnostics)
    {
        fresh->missingStructures.clear();
    }
    SetCaptureStage(result, profiling::CaptureStage::ReferenceCleanup);
    // Release retained engine references between steps rather than in one destructor burst.
    while (!references.empty())
    {
        co_await IncrementalTask::Pause{};
        references.pop_back();
    }
    while (!detailRefs.empty())
    {
        co_await IncrementalTask::Pause{};
        detailRefs.pop_back();
    }
    while (!seen.empty())
    {
        co_await IncrementalTask::Pause{};
        seen.erase(seen.begin());
    }
    SetCaptureStage(result, profiling::CaptureStage::Complete);
    result.snapshot = std::move(fresh);
    co_return;
}
// Summarize the retained resources that expose an actual diffuse texture.
void LogTextureDiagnostics(const Snapshot& snapshot)
{
    std::unordered_set<ID3D11ShaderResourceView*> textures;
    unsigned undersizedViews = 0, restrictedViews = 0, normalMaps = 0;
    for (const auto& draw : snapshot.geometry)
    {
        normalMaps += draw.normal ? 1 : 0;
        if (!draw.diffuse || !textures.insert(draw.diffuse.Get()).second)
        {
            continue;
        }
        ComPtr<ID3D11Resource> resource;
        draw.diffuse->GetResource(&resource);
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(resource.As(&texture)))
        {
            continue;
        }
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        draw.diffuse->GetDesc(&srv);
        const auto mip = std::min(srv.Texture2D.MostDetailedMip, 31u);
        undersizedViews += std::max(1u, desc.Width >> mip) < 512 || std::max(1u, desc.Height >> mip) < 512;
        restrictedViews += mip > 0 || srv.Texture2D.MipLevels < desc.MipLevels;
    }
    spdlog::info("Exterior texture diagnostics: {} unique diffuse views, {} below 512px at exposed mip, {} "
                 "restricted mip views, {} draws with normal maps; original game resources retained",
                 textures.size(), undersizedViews, restrictedViews, normalMaps);
}
} // namespace ws
