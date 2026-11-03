#include "SceneDiscovery.h"
#include "SceneTraversal.h"
#include "GeometryCapture.h"
#include "WindowPolicy.h"

namespace ws
{
std::optional<Door> DoorLink(RE::TESObjectREFR* exterior)
{
    if (!exterior || !exterior->GetBaseObject() || !exterior->GetBaseObject()->Is(RE::FormType::Door))
    {
        return {};
    }
    auto* teleport = exterior->extraList.GetByType<RE::ExtraTeleport>();
    if (!teleport || !teleport->teleportData)
    {
        return {};
    }
    auto interior = teleport->teleportData->linkedDoor.get();
    auto* interiorCell = interior ? interior->GetParentCell() : nullptr;
    if (interior && !interiorCell)
    {
        interiorCell = interior->GetSaveParentCell();
    }
    if (!interiorCell || !interiorCell->IsInteriorCell())
    {
        return {};
    }
    auto* world = exterior->GetWorldspace();
    if (!world)
    {
        return {};
    }
    Door draw;
    draw.exterior = exterior->GetFormID();
    draw.interior = interior->GetFormID();
    draw.cell = interiorCell->GetFormID();
    draw.worldspace = world->GetFormID();
    draw.outside = ToVector(exterior->GetPosition());
    draw.inside = ToVector(interior->GetPosition());
    draw.outsideYaw = exterior->GetAngleZ();
    draw.insideYaw = interior->GetAngleZ();
    return draw;
}

void DiscoverShells(Snapshot& snapshot, RE::PlayerCharacter& player, RE::TES& tes, const Config& settings)
{
    // Find the building shell at each entrance. A shell has glass and a large bound touching the doorway.
    tes.ForEachReferenceInRange(
        &player, settings.doorRadius + 4096,
        [&](RE::TESObjectREFR* ref)
        {
            auto* root = ref->Get3D();
            auto* base = ref->GetBaseObject();
            if (!root || !base || !base->Is(RE::FormType::Static) || root->worldBound.radius < 250)
            {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            const auto model = ModelName(base);
            bool glass = false;
            VisitGeometry(
                root, ref->GetFormID(),
                [&](RE::BSGeometry* geometry, RE::FormID)
                {
                    const auto selected = SelectWindow(settings.apertures, TextureName(geometry), model,
                                                       geometry->name.empty() ? "" : geometry->name.c_str(),
                                                       settings.include, settings.exclude);
                    if (selected.candidate)
                    {
                        glass = true;
                        // Preserve the actual exterior openings even when their
                        // side of the facade was camera/occlusion culled. These
                        // draws pass through the ordinary retention budget.
                        auto* data = geometry->GetGeometryRuntimeData().rendererData;
                        const auto world = ToMatrix(geometry->world);
                        const auto found =
                            std::find_if(snapshot.geometry.begin(), snapshot.geometry.end(),
                                         [&](const Draw& draw)
                                         {
                                             return data && draw.owner == ref->GetFormID() &&
                                                    draw.vertices.Get() ==
                                                        reinterpret_cast<ID3D11Buffer*>(data->vertexBuffer) &&
                                                    draw.indices.Get() ==
                                                        reinterpret_cast<ID3D11Buffer*>(data->indexBuffer) &&
                                                    std::memcmp(&draw.world, &world, sizeof(Mat4)) == 0;
                                         });
                        if (found != snapshot.geometry.end())
                        {
                            found->windowCandidate = true;
                            found->model = model;
                        }
                        else if (snapshot.geometry.size() < settings.maxDraws * 4)
                        {
                            if (auto draw = CaptureGeometry(geometry, ref->GetFormID()))
                            {
                                draw->windowCandidate = true;
                                draw->model = model;
                                snapshot.geometry.push_back(std::move(*draw));
                            }
                        }
                    }
                },
                GeometryVisibility::IncludeCulled); // Shell identity must not depend on outdoor
                                                    // camera/occlusion culling.
            if (glass)
            {
                const auto& bounds = base->boundData;
                RE::NiTransform placement{};
                const bool hasRotation = ref->GetRotationMatrix(&placement.rotate) != nullptr;
                placement.translate = ref->GetPosition();
                placement.scale = ref->GetScale();
                const auto& low = bounds.boundMin;
                const auto& high = bounds.boundMax;
                snapshot.shells.push_back(
                    {ref->GetFormID(), ToVector(root->worldBound.center), root->worldBound.radius,
                     hasRotation
                         ? MakeHostVolume(ToMatrix(placement), {float(low.x), float(low.y), float(low.z)},
                                          {float(high.x), float(high.y), float(high.z)})
                         : HostVolume{}});
            }
            return RE::BSContainer::ForEachResult::kContinue;
        });
    for (auto& door : snapshot.doors)
    {
        door.host = FindHost(std::span<const Snapshot::Shell>(snapshot.shells), door.outside);
    }
}

std::optional<Door> RecoverEntrance(const Snapshot& snapshot, RE::TESObjectCELL& cell,
                                    RE::PlayerCharacter& player, const Config& settings)
{
    std::optional<Door> recovered;
    float best = 1e30f;
    cell.ForEachReference(
        [&](RE::TESObjectREFR* ref)
        {
            auto* base = ref->GetBaseObject();
            if (!base || !base->Is(RE::FormType::Door))
            {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            auto* extra = ref->extraList.GetByType<RE::ExtraTeleport>();
            if (!extra || !extra->teleportData)
            {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            auto outside = extra->teleportData->linkedDoor.get();
            auto* world = outside ? outside->GetWorldspace() : nullptr;
            if (!world || world->GetFormID() != snapshot.worldspace ||
                Distance2(ToVector(outside->GetPosition()), snapshot.origin) >
                    settings.doorRadius * settings.doorRadius)
            {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            const auto distance = Distance2(ToVector(ref->GetPosition()), ToVector(player.GetPosition()));
            if (distance >= best)
            {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            best = distance;
            Door draw;
            draw.exterior = outside->GetFormID();
            draw.interior = ref->GetFormID();
            draw.cell = cell.GetFormID();
            draw.worldspace = world->GetFormID();
            draw.outside = ToVector(outside->GetPosition());
            draw.inside = ToVector(ref->GetPosition());
            draw.outsideYaw = outside->GetAngleZ();
            draw.insideYaw = ref->GetAngleZ();
            draw.host = FindHost(std::span<const Snapshot::Shell>(snapshot.shells), draw.outside);
            recovered = draw;
            return RE::BSContainer::ForEachResult::kContinue;
        });
    return recovered;
}

PaneDiscovery DiscoverPanes(RE::TESObjectCELL& cell, RE::PlayerCharacter& player, const Config& settings,
                            bool changed)
{
    PaneDiscovery result;
    auto& panes = result.panes;
    auto& windowTextures = result.windowTextures;
    auto& unsupported = result.unsupported;
    auto& unprofiled = result.unprofiled;
    cell.ForEachReference(
        [&](RE::TESObjectREFR* ref)
        {
            auto* base = ref->GetBaseObject();
            if (!base || !(base->Is(RE::FormType::Static) || base->Is(RE::FormType::MovableStatic)))
            {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            const auto model = ModelName(base);
            VisitGeometry(
                ref->Get3D(), ref->GetFormID(),
                [&](RE::BSGeometry* geometry, RE::FormID owner)
                {
                    if (panes.size() >= settings.maxPanes ||
                        Distance2(ToVector(geometry->worldBound.center), ToVector(player.GetPosition())) >
                            settings.paneRange * settings.paneRange)
                    {
                        return;
                    }
                    const auto name = TextureName(geometry);
                    const auto selected = SelectWindow(settings.apertures, name, model,
                                                       geometry->name.empty() ? "" : geometry->name.c_str(),
                                                       settings.include, settings.exclude);
                    if (selected.candidate)
                    {
                        ++windowTextures;
                        if (auto draw = CaptureGeometry(geometry, owner))
                        {
                            draw->model = model;
                            draw->aperture = selected.aperture;
                            draw->autoAperture = UseTextureAperture(settings.apertures, draw->aperture,
                                                                    settings.autoApertures);
                            if (!draw->hasUV || (!draw->autoAperture && !settings.legacyTextureMask &&
                                                 draw->aperture == UINT_MAX))
                            {
                                ++unprofiled;
                                if (changed || settings.diagnostics)
                                {
                                    spdlog::info("Window retained: no verified aperture for model={}, "
                                                 "shape={}, texture={}",
                                                 draw->model, draw->shape, name);
                                }
                                return;
                            }
                            if (changed && settings.diagnostics)
                            {
                                ComPtr<ID3D11Resource> resource;
                                draw->diffuse->GetResource(&resource);
                                ComPtr<ID3D11Texture2D> texture;
                                resource.As(&texture);
                                D3D11_TEXTURE2D_DESC tex{};
                                if (texture)
                                {
                                    texture->GetDesc(&tex);
                                }
                                D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
                                draw->diffuse->GetDesc(&srv);
                                spdlog::info(
                                    "Pane {:08X}: model={}, shape={}, texture={}, {}x{}, mips={}, SRV "
                                    "mip={}, profile={}, UV offset={}, scale=({},{}), offset=({},{})",
                                    owner, draw->model, draw->shape, name, tex.Width, tex.Height,
                                    tex.MipLevels, srv.Texture2D.MostDetailedMip, draw->aperture,
                                    draw->uvOffset, draw->uvTransform.x, draw->uvTransform.y,
                                    draw->uvTransform.z, draw->uvTransform.w);
                            }
                            panes.push_back(std::move(*draw));
                        }
                        else
                        {
                            ++unsupported;
                        }
                    }
                },
                GeometryVisibility::IncludeCulled); // Camera/occlusion culling is transient; test pane
                                                    // visibility at render time.
            return RE::BSContainer::ForEachResult::kContinue;
        });
    return result;
}
} // namespace ws
