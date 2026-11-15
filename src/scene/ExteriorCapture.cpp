// Capture the exterior scene and retain the geometry used to resolve window facades.
#include "scene/ExteriorCapture.h"
#include "scene/CaptureBudget.h"
#include "environment/EnvironmentSampling.h"
#include "scene/SceneDiscovery.h"
#include "scene/SceneTraversal.h"
#include "geometry/GeometryPolicy.h"
#include "geometry/MotionCapture.h"

namespace ws
{
// Capture one exterior visit's loaded world geometry and matching doorway data.
ExteriorCapture CaptureExteriorSnapshot(RE::PlayerCharacter& player, RE::TES& tes, const Config& settings,
                                        WeatherTransition& transition)
{
    ExteriorCapture result;
    auto* world = player.GetWorldspace();
    if (!world)
    {
        return result;
    }
    auto fresh = std::make_shared<Snapshot>();
    fresh->worldspace = world->GetFormID();
    fresh->origin = ToVector(player.GetPosition());
    fresh->captureRadius = settings.captureRadius;
    fresh->animationTime = AnimationTime();
    if (auto* calendar = RE::Calendar::GetSingleton())
    {
        fresh->hour = calendar->GetHour();
    }
    fresh->environment = SampleEnvironment(nullptr, fresh->hour, &transition);
    tes.ForEachReferenceInRange(&player, settings.doorRadius,
                                [&](RE::TESObjectREFR* ref)
                                {
                                    if (auto door = DoorLink(ref))
                                    {
                                        fresh->doors.push_back(*door);
                                    }
                                    return RE::BSContainer::ForEachResult::kContinue;
                                });
    std::unordered_set<RE::BSGeometry*> seen;
    std::unordered_set<RE::FormID> structureRefs;
    MotionCapture motion;
    unsigned skinGroup = 0;
    auto& selection = result.selection;
    auto collect = [&](RE::BSGeometry* geometry, RE::FormID owner, bool distant, bool structure,
                       bool staticDetail = false, const RE::TESWaterForm* waterType = nullptr)
    {
        if (fresh->geometry.size() >= settings.maxDraws * 4 || seen.contains(geometry))
        {
            return;
        }
        const float range = settings.captureRadius + geometry->worldBound.radius;
        if (!distant && Distance2(ToVector(geometry->worldBound.center), fresh->origin) > range * range)
        {
            return;
        }
        seen.insert(geometry);
        if (geometry->GetGeometryRuntimeData().skinInstance)
        {
            auto parts = CaptureSkinnedGeometry(*geometry, owner, motion, &selection);
            if (parts.size() <= settings.maxDraws * 4 - fresh->geometry.size())
            {
                ++skinGroup;
                for (auto& part : parts)
                {
                    part.distant |= distant;
                    part.skinGroup = skinGroup;
                    fresh->geometry.push_back(std::move(part));
                }
            }
        }
        else if (auto draw = CaptureGeometry(geometry, owner, GeometryUse::Exterior, &selection, &motion, waterType))
        {
            draw->distant |= distant;
            const bool stationarySurface = !draw->water && !draw->motion && draw->billboards.empty();
            draw->structure = structure && stationarySurface && !draw->distant && !draw->alphaBlend && !draw->decal &&
                              !draw->objectLODProxy && draw->effect.x == 0 && draw->radius >= 48;
            draw->facadeDetail = staticDetail && stationarySurface && !draw->distant && !draw->decal &&
                                 !draw->objectLODProxy && draw->effect.x == 0;
            fresh->geometry.push_back(std::move(*draw));
        }
    };
    // Loaded landscape LOD forms the mountain skyline. Collect it before local
    // clutter can exhaust either the candidate limit or the retention budget.
    const auto collectLOD = [&](RE::BSGeometry* geometry, RE::FormID owner)
    { collect(geometry, owner, true, false); };
    VisitGeometry(tes.lodLandRoot, 0, collectLOD);
    const auto collectWater = [&](RE::BSGeometry* geometry, RE::FormID owner, bool distant,
                                  const RE::TESWaterForm* type)
    {
        auto* property = geometry->GetGeometryRuntimeData().shaderProperty.get();
        if (property && property->GetMaterialType() == RE::BSShaderMaterial::Type::kWater)
        {
            collect(geometry, owner, distant, false, false, type);
        }
    };
    // Copy loaded water surfaces even when the exterior camera does not face them.
    if (auto* water = RE::TESWaterSystem::GetSingleton())
    {
        const RE::BSSpinLockGuard guard(water->lock);
        if (water->worldSpace == world)
        {
            for (const auto& object : water->waterObjects)
            {
                if (object && object->shape)
                {
                    collectWater(object->shape.get(), 0, false, object->waterType);
                }
            }
            VisitGeometry(water->waterRoot.get(), 0,
                          [&](RE::BSGeometry* geometry, RE::FormID owner)
                          { collectWater(geometry, owner, false, nullptr); }, GeometryVisibility::IncludeCulled);
        }
    }
    VisitGeometry(tes.objLODWaterRoot, 0,
                  [&](RE::BSGeometry* geometry, RE::FormID owner)
                  { collectWater(geometry, owner, true, world->lodWater); },
                  GeometryVisibility::IncludeStructureBounds);
    VisitGeometry(tes.objLODWaterRoot, 0, collectLOD);
    // Visit known references first. Root-only walks can retain static geometry
    // without a reference owner, making the host-shell exclusion ineffective.
    struct ExteriorDetail
    {
        RE::NiPointer<RE::NiAVObject> root;
        RE::FormID owner;
        bool staticDetail;
    };
    std::vector<ExteriorDetail> detailRefs;
    tes.ForEachReferenceInRange(&player, settings.captureRadius,
                                [&](RE::TESObjectREFR* ref)
                                {
                                    auto* root = ref->Get3D();
                                    auto* base = ref->GetBaseObject();
                                    if (!root || !base || IsEditorMarker(base) || ref->IsDisabled() || ref->IsDeleted())
                                    {
                                        return RE::BSContainer::ForEachResult::kContinue;
                                    }
                                    const auto owner = ref->GetFormID();
                                    const auto radius = root->worldBound.radius;
                                    if (radius >= 256 && base->Is(RE::FormType::Static, RE::FormType::MovableStatic) &&
                                        IsExteriorStructure(ModelName(base), radius))
                                    {
                                        if (structureRefs.insert(owner).second)
                                        {
                                            VisitGeometry(root, owner,
                                                          [&](RE::BSGeometry* geometry, RE::FormID id)
                                                          { collect(geometry, id, false, true); },
                                                          GeometryVisibility::IncludeStructureBounds);
                                        }
                                    }
                                    else
                                    {
                                        const bool staticDetail = base->Is(RE::FormType::Static,
                                                                           RE::FormType::MovableStatic);
                                        detailRefs.push_back({RE::NiPointer<RE::NiAVObject>{root}, owner,
                                                              staticDetail});
                                    }
                                    return RE::BSContainer::ForEachResult::kContinue;
                                });
    const auto collectDetail = [&](RE::BSGeometry* geometry, RE::FormID owner)
    { collect(geometry, owner, false, false); };
    for (const auto& [root, owner, staticDetail] : detailRefs)
    {
        const bool recoverAnimatedRoot = staticDetail && root->GetAppCulled() && root->HasAnimation();
        VisitGeometry(root.get(), owner, [&](RE::BSGeometry* geometry, RE::FormID id)
                      { collect(geometry, id, false, false, staticDetail); },
                      ExteriorDetailVisibility(staticDetail, recoverAnimatedRoot));
    }
    // Add terrain and other unreferenced scene geometry without duplicating it.
    VisitGeometry(tes.objRoot, 0, collectDetail);
    VisitGeometry(tes.lodLandRoot, 0, collectDetail);
    DiscoverShells(*fresh, player, tes, settings);
    for (auto& draw : fresh->geometry)
    {
        // A window mesh alone does not represent the building's silhouette.
        draw.structure &= !draw.windowCandidate;
    }
    const auto footprint = [&](const Draw& draw)
    {
        const float radius = SafeFloat(draw.radius, 0, 0, 1e6f);
        return radius * radius / std::max(1.f, Distance2(draw.center, fresh->origin));
    };
    std::sort(fresh->geometry.begin(), fresh->geometry.end(),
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
                  return CaptureBefore(a.distant, Distance2(a.center, fresh->origin), buffer.distant,
                                       Distance2(buffer.center, fresh->origin));
              });

    fresh->candidateDraws = fresh->geometry.size();
    fresh->structureReferences = structureRefs.size();
    if (settings.diagnostics)
    {
        fresh->missingStructures.reserve(structureRefs.size());
        for (auto owner : structureRefs)
        {
            fresh->missingStructures.push_back({owner});
        }
        std::sort(fresh->missingStructures.begin(), fresh->missingStructures.end(),
                  [](const auto& a, const auto& b) { return a.owner < b.owner; });
    }
    RetainWithinBudget(*fresh, settings);
    result.snapshot = std::move(fresh);
    return result;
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
