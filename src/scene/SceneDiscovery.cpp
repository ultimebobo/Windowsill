// Discover loaded entrances, exterior shells, and interior panes for the captured scene.
#include "scene/SceneDiscovery.h"
#include "scene/CaptureBudget.h"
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
    const auto* material = GeometryLightingMaterial(geometry);
    return material ? material->diffuseTexture.get() : nullptr;
}

// Keep the same verified aperture selection for rendering and geometry analysis.
IncrementalTask ApplyWindowSelection(Draw& draw, const WindowSelection& selection, const Config& settings)
{
    draw.windowCandidate = selection.candidate;
    draw.aperture = selection.aperture;
    draw.autoAperture = UseTextureAperture(settings.apertures, draw.aperture, settings.autoApertures);
    if (draw.autoAperture && draw.hasUV)
    {
        co_await ResolveApertureMaps(draw);
    }
}

using RetainedGeometryIndex = std::unordered_multimap<ID3D11Buffer*, std::size_t>;

// Retain verified glazing even if the outdoor camera culled its part of the building.
IncrementalTask DiscoverExteriorGlazing(RE::NiPointer<RE::NiAVObject> root, RE::FormID owner,
                                        RE::FormID glazingHost, const std::string& model, bool& glass,
                                        Snapshot& snapshot, RetainedGeometryIndex& geometryByBuffer,
                                        const Config& settings, RetainedTextureCache* textures)
{
    co_await VisitGeometryIncrementally(
        std::move(root), owner,
        [&](RE::BSGeometry* geometry, RE::FormID) -> IncrementalTask
        {
            RE::NiPointer<RE::NiSourceTexture> diffuse{WindowDiffuse(geometry)};
            const auto property = geometry->GetGeometryRuntimeData().shaderProperty;
            const auto textureName = TextureName(geometry);
            std::optional<TextureDigest> digest;
            co_await IdentifyDiffuseTexture(digest, diffuse, settings.apertures);
            if (diffuse.get() != WindowDiffuse(geometry) || textureName != TextureName(geometry) ||
                property != geometry->GetGeometryRuntimeData().shaderProperty)
            {
                co_return;
            }
            const auto shape = geometry->name.empty() ? std::string{} : Lowercase(geometry->name.c_str());
            const auto selected = SelectWindow(settings.apertures, textureName, digest, model, shape,
                                               settings.include, settings.exclude);
            if (!selected.candidate)
            {
                co_return;
            }
            glass = true;
            auto* data = geometry->GetGeometryRuntimeData().rendererData;
            auto* view = diffuse && diffuse->rendererTexture
                             ? reinterpret_cast<ID3D11ShaderResourceView*>(diffuse->rendererTexture->resourceView)
                             : nullptr;
            const auto world = ToMatrix(geometry->world);
            if (data)
            {
                const auto [begin, end] =
                    geometryByBuffer.equal_range(reinterpret_cast<ID3D11Buffer*>(data->vertexBuffer));
                for (auto item = begin; item != end; ++item)
                {
                    auto& candidate = snapshot.geometry[item->second];
                    if (candidate.owner == owner && candidate.shape == shape &&
                        candidate.indices.Get() == reinterpret_cast<ID3D11Buffer*>(data->indexBuffer) &&
                        std::memcmp(&candidate.world, &world, sizeof(Mat4)) == 0 &&
                        SameTexture2DView(candidate.diffuse.Get(), view))
                    {
                        co_await ApplyWindowSelection(candidate, selected, settings);
                        candidate.model = model;
                        candidate.glazingHost = glazingHost;
                        co_return;
                    }
                }
            }
            if (snapshot.geometry.size() < CaptureCandidateLimit(settings))
            {
                if (auto draw = CaptureGeometry(geometry, owner, GeometryUse::Exterior, nullptr, nullptr,
                                                nullptr, nullptr, textures))
                {
                    co_await ApplyWindowSelection(*draw, selected, settings);
                    draw->model = model;
                    draw->glazingHost = glazingHost;
                    geometryByBuffer.emplace(draw->vertices.Get(), snapshot.geometry.size());
                    snapshot.geometry.push_back(std::move(*draw));
                }
            }
        },
        GeometryVisibility::IncludeCulled);
}
} // namespace

// Read both threshold transforms for a door leading into an interior cell.
static std::optional<Door> InteriorDestination(RE::TESObjectREFR* exterior)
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
    Door draw;
    draw.exterior = exterior->GetFormID();
    draw.interior = interior->GetFormID();
    draw.cell = interiorCell->GetFormID();
    draw.outside = ToVector(exterior->GetPosition());
    draw.inside = ToVector(interior->GetPosition());
    draw.outsideYaw = exterior->GetAngleZ();
    draw.insideYaw = interior->GetAngleZ();
    return draw;
}

// Require a worldspace when collecting entrances from the outdoor capture.
std::optional<Door> DoorLink(RE::TESObjectREFR* exterior)
{
    auto door = InteriorDestination(exterior);
    auto* world = door ? exterior->GetWorldspace() : nullptr;
    if (!world)
    {
        return {};
    }
    door->worldspace = world->GetFormID();
    return door;
}

// Identify exterior building shells and collect their window geometry.
IncrementalTask DiscoverShells(Snapshot& snapshot,
                               const std::vector<RE::NiPointer<RE::TESObjectREFR>>& references,
                               const Config& settings, DeferredReleaseQueue& retirement,
                               RetainedTextureCache* textures)
{
    // Prefer shells with glass. Keep bounded architecture as a fallback for
    // buildings whose exterior has no recognized window material at all.
    std::vector<Snapshot::Shell> fallbackShells;
    std::vector<RE::TESObjectREFR*> attachments;
    DeferredContainer<RetainedGeometryIndex> retainedIndex(&retirement);
    auto& geometryByBuffer = retainedIndex.Get();
    geometryByBuffer.reserve(snapshot.geometry.size());
    for (std::size_t index = 0; index < snapshot.geometry.size(); ++index)
    {
        co_await IncrementalTask::Pause{};
        geometryByBuffer.emplace(snapshot.geometry[index].vertices.Get(), index);
    }
    for (const auto& reference : references)
    {
        co_await IncrementalTask::Pause{};
        auto* ref = reference.get();
        const float radius = settings.doorRadius + 4096;
        if (Distance2(ToVector(ref->GetPosition()), snapshot.origin) > radius * radius)
        {
            continue;
        }
        if (auto door = DoorLink(ref))
        {
            snapshot.buildingEntrances.push_back(*door);
        }
        RE::NiPointer<RE::NiAVObject> root{ref->Get3D()};
        auto* base = ref->GetBaseObject();
        if (!root || !base || !base->Is(RE::FormType::Static) || IsEditorMarker(base))
        {
            continue;
        }
        if (root->worldBound.radius < 250)
        {
            attachments.push_back(ref);
            continue;
        }
        const auto model = ModelName(base);
        bool glass = false;
        co_await DiscoverExteriorGlazing(root, ref->GetFormID(), 0, model, glass, snapshot, geometryByBuffer,
                                         settings, textures);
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
                hasRotation ? MakeHostVolume(ToMatrix(placement), {float(low.x), float(low.y), float(low.z)},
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
    }
    for (auto& door : snapshot.doors)
    {
        co_await IncrementalTask::Pause{};
        door.host = FindHost(std::span<const Snapshot::Shell>(snapshot.shells), door.outside);
    }
    for (auto& door : snapshot.doors)
    {
        co_await IncrementalTask::Pause{};
        if (!door.host)
        {
            co_await IncrementalTask::Pause{};
            door.host = FindHost(std::span<const Snapshot::Shell>(fallbackShells), door.outside);
        }
    }
    for (auto& door : snapshot.buildingEntrances)
    {
        co_await IncrementalTask::Pause{};
        door.host = FindHost(std::span<const Snapshot::Shell>(snapshot.shells), door.outside);
        co_await IncrementalTask::Pause{};
        if (!door.host)
        {
            co_await IncrementalTask::Pause{};
            door.host = FindHost(std::span<const Snapshot::Shell>(fallbackShells), door.outside);
        }
    }
    // Retain only selected fallback shells, for frame bounds and recovered doors.
    for (const auto& shell : fallbackShells)
    {
        co_await IncrementalTask::Pause{};
        if (std::any_of(snapshot.doors.begin(), snapshot.doors.end(),
                        [&](const auto& door) { return door.host == shell.owner; }))
        {
            snapshot.shells.push_back(shell);
        }
    }
    // A window can be a separate static mounted inside the bounds of a much larger shell.
    for (auto* ref : attachments)
    {
        co_await IncrementalTask::Pause{};
        RE::NiPointer<RE::NiAVObject> root{ref->Get3D()};
        auto* base = ref->GetBaseObject();
        if (!root || !base)
        {
            continue;
        }
        const auto host = FindHost(std::span<const Snapshot::Shell>(snapshot.shells),
                                   ToVector(root->worldBound.center));
        if (host)
        {
            const auto model = ModelName(base);
            bool glass = false;
            co_await DiscoverExteriorGlazing(std::move(root), ref->GetFormID(), host, model, glass, snapshot,
                                             geometryByBuffer, settings, textures);
        }
    }
}

// Find the nearest interior door that links back to the captured exterior.
std::optional<Door> RecoverEntrance(const Snapshot& snapshot, RE::TESObjectCELL& cell,
                                    RE::PlayerCharacter& player, const Config& settings)
{
    std::optional<Door> recovered;
    float best = 1e30f;
    const auto references = CollectSceneReferences([&](auto visit) { cell.ForEachReference(visit); });
    for (const auto& reference : references)
    {
        auto* ref = reference.get();
        auto* base = ref->GetBaseObject();
        if (!base || !base->Is(RE::FormType::Door))
        {
            continue;
        }
        auto* extra = ref->extraList.GetByType<RE::ExtraTeleport>();
        if (!extra || !extra->teleportData)
        {
            continue;
        }
        auto outside = extra->teleportData->linkedDoor.get();
        auto* world = outside ? outside->GetWorldspace() : nullptr;
        if (!world || world->GetFormID() != snapshot.worldspace ||
            Distance2(ToVector(outside->GetPosition()), snapshot.origin) >
                settings.doorRadius * settings.doorRadius)
        {
            continue;
        }
        const auto distance = Distance2(ToVector(ref->GetPosition()), ToVector(player.GetPosition()));
        if (distance >= best)
        {
            continue;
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
    }
    return recovered;
}

// Capture all eligible panes in the cell so placement sees the full layout.
IncrementalTask DiscoverPanes(PaneDiscovery& result, RE::TESObjectCELL& cell, const Config& settings,
                              bool changed, PaneCaptureCache& cache, DeferredReleaseQueue& retirement,
                              RetainedTextureCache* textures)
{
    cache.BeginScan();
    auto& panes = result.panes;
    auto& windowTextures = result.windowTextures;
    auto& unsupported = result.unsupported;
    auto& unprofiled = result.unprofiled;
    DeferredContainer<std::vector<RE::NiPointer<RE::TESObjectREFR>>> retainedReferences(&retirement);
    auto& references = retainedReferences.Get();
    references = CollectSceneReferences([&](auto visit) { cell.ForEachReference(visit); });
    for (const auto& reference : references)
    {
        co_await IncrementalTask::Pause{};
        auto* ref = reference.get();
        auto* base = ref->GetBaseObject();
        if (base && base->Is(RE::FormType::Door))
        {
            if (auto door = InteriorDestination(ref); door && door->cell != cell.GetFormID())
            {
                result.crossings.push_back(*door);
            }
            continue;
        }
        if (!base || !base->Is(RE::FormType::Static, RE::FormType::MovableStatic) || IsEditorMarker(base))
        {
            continue;
        }
        const auto model = ModelName(base);
        co_await VisitGeometryIncrementally(
            RE::NiPointer<RE::NiAVObject>{ref->Get3D()}, ref->GetFormID(),
            [&](RE::BSGeometry* geometry, RE::FormID owner) -> IncrementalTask
            {
                if (const auto* retained = cache.Find(geometry, owner, model))
                {
                    ++windowTextures;
                    panes.push_back(*retained);
                    co_return;
                }
                const auto name = TextureName(geometry);
                RE::NiPointer<RE::NiSourceTexture> diffuse{WindowDiffuse(geometry)};
                const auto property = geometry->GetGeometryRuntimeData().shaderProperty;
                std::optional<TextureDigest> digest;
                co_await IdentifyDiffuseTexture(digest, diffuse, settings.apertures);
                if (diffuse.get() != WindowDiffuse(geometry) || name != TextureName(geometry) ||
                    property != geometry->GetGeometryRuntimeData().shaderProperty)
                {
                    co_return;
                }
                const auto selected = SelectWindow(settings.apertures, name, digest, model,
                                                   geometry->name.empty() ? "" : geometry->name.c_str(),
                                                   settings.include, settings.exclude);
                if (selected.candidate)
                {
                    ++windowTextures;
                    if (auto draw = CaptureGeometry(geometry, owner, GeometryUse::InteriorGlass, nullptr,
                                                    nullptr, nullptr, nullptr, textures))
                    {
                        draw->model = model;
                        const auto inputs = ReadPaneCaptureInputs(geometry, owner, model);
                        co_await ApplyWindowSelection(*draw, selected, settings);
                        // Sibling DDS reads can span frames. Never cache an old draw under new live inputs.
                        if (inputs.fingerprint != ReadPaneCaptureInputs(geometry, owner, model).fingerprint)
                        {
                            co_return;
                        }
                        const bool glassOnly = draw->aperture < settings.apertures.size() &&
                                               settings.apertures[draw->aperture].glassOnly;
                        if ((!draw->hasUV && !draw->autoAperture && !glassOnly) ||
                            (!draw->autoAperture && !settings.legacyTextureMask &&
                             draw->aperture == UINT_MAX))
                        {
                            ++unprofiled;
                            if (changed || settings.diagnostics)
                            {
                                spdlog::info("Window retained: no verified aperture for model={}, "
                                             "shape={}, texture={}",
                                             draw->model, draw->shape, name);
                            }
                            co_return;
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
                            spdlog::info("Pane {:08X}: model={}, shape={}, texture={}, {}x{}, mips={}, SRV "
                                         "mip={}, profile={}, UV offset={}, scale=({},{}), offset=({},{})",
                                         owner, draw->model, draw->shape, name, tex.Width, tex.Height,
                                         tex.MipLevels, srv.Texture2D.MostDetailedMip, draw->aperture,
                                         draw->uvOffset, draw->uvTransform.x, draw->uvTransform.y,
                                         draw->uvTransform.z, draw->uvTransform.w);
                        }
                        cache.Store(geometry, *draw);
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
    }
    co_await cache.EndScan();
    while (!references.empty())
    {
        co_await IncrementalTask::Pause{};
        references.pop_back();
    }
}
} // namespace ws
