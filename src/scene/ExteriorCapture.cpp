#include "scene/ExteriorCapture.h"
#include "scene/CaptureBudget.h"
#include "environment/EnvironmentSampling.h"
#include "scene/SceneDiscovery.h"
#include "scene/SceneTraversal.h"
#include "geometry/GeometryPolicy.h"

namespace ws
{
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
    auto& selection = result.selection;
    bool distant = false;
    auto collect = [&](RE::BSGeometry* geometry, RE::FormID owner)
    {
        if (fresh->geometry.size() >= settings.maxDraws * 4 || seen.contains(geometry))
        {
            return;
        }
        const auto distance = std::sqrt(Distance2(ToVector(geometry->worldBound.center), fresh->origin));
        if (!distant && distance > settings.captureRadius + geometry->worldBound.radius)
        {
            return;
        }
        seen.insert(geometry);
        if (auto draw = CaptureGeometry(geometry, owner, &selection))
        {
            draw->distant |= distant;
            fresh->geometry.push_back(std::move(*draw));
        }
    };
    // Loaded landscape LOD forms the mountain skyline. Collect it before local
    // clutter can exhaust either the candidate limit or the retention budget.
    distant = true;
    VisitGeometry(tes.lodLandRoot, 0, collect);
    VisitGeometry(tes.objLODWaterRoot, 0, collect);
    distant = false;
    // Visit known references first. Root-only walks can retain static geometry
    // without a reference owner, making the host-shell exclusion ineffective.
    tes.ForEachReferenceInRange(&player, settings.captureRadius,
                                [&](RE::TESObjectREFR* ref)
                                {
                                    VisitGeometry(ref->Get3D(), ref->GetFormID(), collect);
                                    return RE::BSContainer::ForEachResult::kContinue;
                                });
    // Add terrain and other unreferenced scene geometry without duplicating it.
    VisitGeometry(tes.objRoot, 0, collect);
    VisitGeometry(tes.lodLandRoot, 0, collect);
    DiscoverShells(*fresh, player, tes, settings);
    std::sort(fresh->geometry.begin(), fresh->geometry.end(),
              [&](const Draw& a, const Draw& buffer)
              {
                  if (!a.distant && !buffer.distant && a.windowCandidate != buffer.windowCandidate)
                  {
                      return a.windowCandidate;
                  }
                  return CaptureBefore(a.distant, Distance2(a.center, fresh->origin), buffer.distant,
                                       Distance2(buffer.center, fresh->origin));
              });

    result.candidates = fresh->geometry.size();
    RetainWithinBudget(*fresh, settings);
    result.snapshot = std::move(fresh);
    return result;
}
void LogTextureDiagnostics(const Snapshot& snapshot)
{
    std::unordered_set<ID3D11ShaderResourceView*> textures;
    unsigned undersizedViews = 0, restrictedViews = 0, normalMaps = 0;
    for (const auto& draw : snapshot.geometry)
    {
        normalMaps += draw.normal ? 1 : 0;
        if (!textures.insert(draw.diffuse.Get()).second)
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
