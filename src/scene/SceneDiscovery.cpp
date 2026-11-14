// Discover loaded entrances, exterior shells, and interior panes for the captured scene.
#include "scene/SceneDiscovery.h"
#include "scene/SceneTraversal.h"
#include "scene/TextureIdentity.h"
#include "geometry/GeometryCapture.h"
#include "rendering/RetainedTexture.h"
#include "windows/WindowPolicy.h"

namespace ws
{
namespace
{
// Use the material's active diffuse texture when verifying authored coverage.
RE::NiSourceTexture* WindowDiffuse(RE::BSGeometry* geometry)
{
    const auto* property = geometry->lightingShaderProp_cast();
    return property && property->material
               ? static_cast<const RE::BSLightingShaderMaterialBase*>(property->material)->diffuseTexture.get()
               : nullptr;
}

// Keep the same verified aperture selection for rendering and geometry analysis.
void ApplyWindowSelection(Draw& draw, const WindowSelection& selection, const Config& settings)
{
    draw.windowCandidate = selection.candidate;
    draw.aperture = selection.aperture;
    draw.autoAperture = UseTextureAperture(settings.apertures, draw.aperture, settings.autoApertures);
    if (draw.autoAperture && draw.hasUV)
    {
        draw.apertureEnvironmentMask = ResolveApertureEnvironmentMask(draw.diffuse.Get(), draw.texture);
        draw.apertureGlow = ResolveApertureGlow(draw.diffuse.Get(), draw.texture);
        draw.apertureMaterialMask = ResolveApertureMaterialMask(draw.diffuse.Get(), draw.texture);
    }
}
} // namespace

// Read the interior destination and transforms of an exterior load door.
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

// Identify exterior building shells and collect their window geometry.
void DiscoverShells(Snapshot& snapshot, RE::PlayerCharacter& player, RE::TES& tes, const Config& settings)
{
    // Prefer shells with glass. Keep bounded architecture as a fallback for
    // buildings whose exterior has no recognized window material at all.
    std::vector<Snapshot::Shell> fallbackShells;
    tes.ForEachReferenceInRange(
        &player, settings.doorRadius + 4096,
        [&](RE::TESObjectREFR* ref)
        {
            if (auto door = DoorLink(ref))
            {
                snapshot.buildingEntrances.push_back(*door);
            }
            auto* root = ref->Get3D();
            auto* base = ref->GetBaseObject();
            if (!root || !base || !base->Is(RE::FormType::Static) || IsEditorMarker(base) ||
                root->worldBound.radius < 250)
            {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            const auto model = ModelName(base);
            bool glass = false;
            VisitGeometry(
                root, ref->GetFormID(),
                [&](RE::BSGeometry* geometry, RE::FormID)
                {
                    const auto* diffuse = WindowDiffuse(geometry);
                    const auto digest = IdentifyDiffuseTexture(diffuse, settings.apertures);
                    const auto shape = geometry->name.empty() ? std::string{} : Lowercase(geometry->name.c_str());
                    const auto selected = SelectWindow(settings.apertures, TextureName(geometry), digest,
                                                       model, shape, settings.include, settings.exclude);
                    if (selected.candidate)
                    {
                        glass = true;
                        // Preserve the actual exterior openings even when their
                        // side of the facade was camera/occlusion culled. These
                        // draws pass through the ordinary retention budget.
                        auto* data = geometry->GetGeometryRuntimeData().rendererData;
                        auto* view = diffuse && diffuse->rendererTexture
                                         ? reinterpret_cast<ID3D11ShaderResourceView*>(
                                               diffuse->rendererTexture->resourceView)
                                         : nullptr;
                        const auto world = ToMatrix(geometry->world);
                        const auto found =
                            std::find_if(snapshot.geometry.begin(), snapshot.geometry.end(),
                                         [&](const Draw& draw)
                                         {
                                             return data && draw.owner == ref->GetFormID() && draw.shape == shape &&
                                                    draw.vertices.Get() ==
                                                        reinterpret_cast<ID3D11Buffer*>(data->vertexBuffer) &&
                                                    draw.indices.Get() ==
                                                        reinterpret_cast<ID3D11Buffer*>(data->indexBuffer) &&
                                                    std::memcmp(&draw.world, &world, sizeof(Mat4)) == 0 &&
                                                    SameTexture2DView(draw.diffuse.Get(), view);
                                         });
                        if (found != snapshot.geometry.end())
                        {
                            ApplyWindowSelection(*found, selected, settings);
                            found->model = model;
                        }
                        else if (snapshot.geometry.size() < settings.maxDraws * 4)
                        {
                            if (auto draw = CaptureGeometry(geometry, ref->GetFormID(), GeometryUse::Exterior))
                            {
                                ApplyWindowSelection(*draw, selected, settings);
                                draw->model = model;
                                snapshot.geometry.push_back(std::move(*draw));
                            }
                        }
                    }
                },
                GeometryVisibility::IncludeCulled); // Shell identity must not depend on outdoor
                                                    // camera/occlusion culling.
            if (glass || model.starts_with("architecture/") || model.starts_with("meshes/architecture/"))
            {
                const auto& bounds = base->boundData;
                RE::NiTransform placement{};
                const bool hasRotation = ref->GetRotationMatrix(&placement.rotate) != nullptr;
                placement.translate = ref->GetPosition();
                placement.scale = ref->GetScale();
                const auto& low = bounds.boundMin;
                const auto& high = bounds.boundMax;
                Snapshot::Shell shell{
                    ref->GetFormID(), ToVector(root->worldBound.center), root->worldBound.radius,
                    hasRotation
                        ? MakeHostVolume(ToMatrix(placement), {float(low.x), float(low.y), float(low.z)},
                                         {float(high.x), float(high.y), float(high.z)})
                        : HostVolume{}};
                if (glass)
                {
                    snapshot.shells.push_back(shell);
                }
                else if (shell.volume.valid)
                {
                    fallbackShells.push_back(shell);
                }
            }
            return RE::BSContainer::ForEachResult::kContinue;
        });
    for (auto& door : snapshot.doors)
    {
        door.host = FindHost(std::span<const Snapshot::Shell>(snapshot.shells), door.outside);
    }
    for (auto& door : snapshot.doors)
    {
        if (!door.host)
        {
            door.host = FindHost(std::span<const Snapshot::Shell>(fallbackShells), door.outside);
        }
    }
    for (auto& door : snapshot.buildingEntrances)
    {
        door.host = FindHost(std::span<const Snapshot::Shell>(snapshot.shells), door.outside);
        if (!door.host)
        {
            door.host = FindHost(std::span<const Snapshot::Shell>(fallbackShells), door.outside);
        }
    }
    // Retain only selected fallback shells, for frame bounds and recovered doors.
    for (const auto& shell : fallbackShells)
    {
        if (std::any_of(snapshot.doors.begin(), snapshot.doors.end(),
                        [&](const auto& door) { return door.host == shell.owner; }))
        {
            snapshot.shells.push_back(shell);
        }
    }
}

// Find the nearest interior door that links back to the captured exterior.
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

// Capture all eligible panes in the cell so placement sees the full layout.
PaneDiscovery DiscoverPanes(RE::TESObjectCELL& cell, const Config& settings, bool changed)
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
            if (!base || !base->Is(RE::FormType::Static, RE::FormType::MovableStatic) || IsEditorMarker(base))
            {
                return RE::BSContainer::ForEachResult::kContinue;
            }
            const auto model = ModelName(base);
            VisitGeometry(
                ref->Get3D(), ref->GetFormID(),
                [&](RE::BSGeometry* geometry, RE::FormID owner)
                {
                    const auto name = TextureName(geometry);
                    const auto digest = IdentifyDiffuseTexture(WindowDiffuse(geometry), settings.apertures);
                    const auto selected = SelectWindow(settings.apertures, name, digest, model,
                                                       geometry->name.empty() ? "" : geometry->name.c_str(),
                                                       settings.include, settings.exclude);
                    if (selected.candidate)
                    {
                        ++windowTextures;
                        if (auto draw = CaptureGeometry(geometry, owner, GeometryUse::InteriorGlass))
                        {
                            draw->model = model;
                            ApplyWindowSelection(*draw, selected, settings);
                            const bool glassOnly = draw->aperture < settings.apertures.size() &&
                                                   settings.apertures[draw->aperture].glassOnly;
                            if ((!draw->hasUV && !draw->autoAperture && !glassOnly) ||
                                (!draw->autoAperture && !settings.legacyTextureMask && draw->aperture == UINT_MAX))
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
