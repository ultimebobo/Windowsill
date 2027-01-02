// Exercise retained materials, exterior window rendering, and asynchronous window mapping.
#include "TestSupport.h"
#include "geometry/GeometryPolicy.h"
#include "geometry/PaneCaptureCache.h"
#include "core/AsyncFileWriter.h"
#include "core/LatestTaskWorker.h"
#include "core/ProcessLifetime.h"
#include "scene/CaptureBudget.h"
#include "rendering/DrawBindings.h"
#include "rendering/ShadowPass.h"
#include "windows/WindowMapping.h"
#include "rendering/RetainedTexture.h"
#include <DirectXPackedVector.h>
#include <iostream>
#include <stdexcept>
#include "../tools/SceneryReplayRenderer.h"

// Replay terrain capture and rendering in its dedicated WARP fixture.
void CheckLandscapeRendering(ws::RenderDevice& gpu, const ws::Config& settings);
// Check terrain LOD depth after applying the captured outdoor loaded-region displacement.
void CheckTerrainLODOcclusion(ws::RenderDevice& gpu, const ws::Config& settings);
// Keep the top of authored terrain visible through Skyrim's right-handed camera projection.
void CheckTerrainFrontFaces(ws::RenderDevice& gpu, const ws::Config& settings);
// Verify the input identities emitted by the automatic scenery diagnostic batches.
void CheckSceneryDiagnostics(ws::RenderDevice& gpu);
// Verify bounded GPU input archives and shared-resource deduplication.
void CheckSceneryReplay(ws::RenderDevice& gpu);
// Verify selection of the visible window and the independent repeating terrain detail sampler.
void CheckSceneryReplayWindow(ws::RenderDevice& gpu);
// Verify detail repetition through the production terrain shader.
void CheckTerrainNoiseWrapping(ws::RenderDevice& gpu, const ws::Config& settings);
// Verify captured snow coverage, independent texture mapping, and portal invariance.
void CheckProjectedSurfaceRendering(ws::RenderDevice& gpu, const ws::Config& settings);

namespace
{
using namespace ws;

using test::Require;
// Require successful D3D fixture setup.
void RequireD3D(HRESULT result)
{
    Require(SUCCEEDED(result), "D3D fixture setup failed");
}
// Create an initialized GPU buffer for component fixtures.
ComPtr<ID3D11Buffer> MakeBuffer(ID3D11Device& device, unsigned bytes, unsigned binding)
{
    D3D11_BUFFER_DESC descriptor{};
    descriptor.ByteWidth = bytes;
    descriptor.BindFlags = binding;
    ComPtr<ID3D11Buffer> buffer;
    RequireD3D(device.CreateBuffer(&descriptor, nullptr, &buffer));
    return buffer;
}
// Create a captured draw with independent GPU resources.
Draw MakeDraw(ID3D11Device& device)
{
    Draw draw;
    draw.vertices = MakeBuffer(device, 72, D3D11_BIND_VERTEX_BUFFER);
    draw.indices = MakeBuffer(device, 6, D3D11_BIND_INDEX_BUFFER);
    D3D11_TEXTURE2D_DESC descriptor{};
    descriptor.Width = descriptor.Height = 64;
    descriptor.MipLevels = descriptor.ArraySize = descriptor.SampleDesc.Count = 1;
    descriptor.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    descriptor.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<unsigned> pixels(64 * 64, 0xffb0b0b0);
    D3D11_SUBRESOURCE_DATA initial{pixels.data(), 64 * 4, 0};
    ComPtr<ID3D11Texture2D> texture;
    RequireD3D(device.CreateTexture2D(&descriptor, &initial, &texture));
    RequireD3D(device.CreateShaderResourceView(texture.Get(), nullptr, &draw.diffuse));
    draw.fullPrecision = draw.hasUV = draw.hasColor = draw.hasVertexNormal = true;
    draw.stride = 24;
    draw.uvOffset = 12;
    draw.colorOffset = 16;
    draw.normalOffset = 20;
    draw.descriptor = 1;
    draw.world = Mat4::Identity();
    draw.count = 3;
    draw.ranges = {{0, 3}};
    draw.radius = 1;
    return draw;
}
// Read the constants uploaded for the previous draw.
RenderParams ReadConstants(RenderDevice& gpu)
{
    D3D11_BUFFER_DESC descriptor{};
    gpu.constants->GetDesc(&descriptor);
    descriptor.Usage = D3D11_USAGE_STAGING;
    descriptor.BindFlags = 0;
    descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> staging;
    RequireD3D(gpu.device->CreateBuffer(&descriptor, nullptr, &staging));
    gpu.context->CopyResource(staging.Get(), gpu.constants.Get());
    D3D11_MAPPED_SUBRESOURCE mapped{};
    RequireD3D(gpu.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
    RenderParams result;
    std::memcpy(&result, mapped.pData, sizeof(result));
    gpu.context->Unmap(staging.Get(), 0);
    return result;
}
// Verify the retained geometry and texture memory budget.
void CheckRetention(ID3D11Device& device)
{
    Config settings;
    settings.maxDraws = 4;
    settings.maxRetainedMiB = 1;
    auto draw = MakeDraw(device);
    // Aliasing within a draw and sharing between draws must both charge once.
    draw.normal = draw.diffuse;
    EffectCurve curve;
    curve.samples = {0, 1, 2};
    draw.animation.push_back(curve);
    draw.billboards.push_back({Mat4::Identity()});
    Snapshot snapshot;
    for (unsigned owner = 1; owner <= 5; ++owner)
    {
        draw.owner = owner;
        draw.distant = owner <= 2;
        snapshot.geometry.push_back(draw);
    }
    RetainWithinBudget(snapshot, settings);
    Require(snapshot.geometry.size() == 4, "draw limit changed");
    const unsigned expectedOwners[]{1, 3, 4, 5};
    for (unsigned index = 0; index < 4; ++index)
    {
        Require(snapshot.geometry[index].owner == expectedOwners[index], "skyline displaced local detail");
    }
    const auto perDraw = sizeof(EffectCurve) + 3 * sizeof(float) + sizeof(BillboardStep);
    Require(snapshot.retainedBytes == 72 + 6 + 64 * 64 * 4 + 4 * perDraw,
            "shared GPU resources or animation storage charged incorrectly");

    Snapshot overflow;
    auto oversized = draw;
    oversized.distant = false;
    oversized.owner = 10;
    oversized.vertices = MakeBuffer(device, 2 * 1024 * 1024, D3D11_BIND_VERTEX_BUFFER);
    draw.owner = 11;
    draw.distant = false;
    overflow.geometry = {oversized, draw};
    RetainWithinBudget(overflow, settings);
    Require(overflow.geometry.size() == 1 && overflow.geometry.front().owner == 11,
            "an over-budget candidate prevented a smaller candidate from being retained");
    Require(overflow.retainedBytes == 72 + 6 + 64 * 64 * 4 + perDraw,
            "a rejected candidate consumed the resource budget");

    Snapshot spare;
    settings.maxDraws = 4;
    draw.animation.clear();
    draw.billboards.clear();
    draw.distant = true;
    spare.geometry = {draw, draw, draw};
    RetainWithinBudget(spare, settings);
    Require(spare.geometry.size() == 3, "spare capacity was not filled with remaining skyline");

    D3D11_TEXTURE2D_DESC normalDesc{};
    normalDesc.Width = normalDesc.Height = 512;
    normalDesc.MipLevels = normalDesc.ArraySize = normalDesc.SampleDesc.Count = 1;
    normalDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    normalDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> normal;
    RequireD3D(device.CreateTexture2D(&normalDesc, nullptr, &normal));
    RequireD3D(device.CreateShaderResourceView(normal.Get(), nullptr, draw.normal.ReleaseAndGetAddressOf()));
    draw.distant = false;
    RetainedTextureCache normalCache;
    draw.normalLease = normalCache.Acquire(draw.normal.Get());
    std::weak_ptr<const RetainedTexture> omittedNormal = draw.normalLease;
    Snapshot crowded;
    crowded.geometry = {draw, MakeDraw(device)};
    draw.normalLease.reset();
    RetainWithinBudget(crowded, settings);
    Require(crowded.geometry.size() == 2 && crowded.omittedNormalMaps == 1 &&
                !crowded.geometry.front().normal && crowded.geometry.front().diffuse,
            "normal-map memory displaced diffuse scenery");

    Require(omittedNormal.expired() && !crowded.geometry.front().normalLease,
            "the omitted normal map remained pinned through its canonical view lease");

    // Two views of one oversized normal must share a single independent authored mip chain.
    auto mapped = draw;
    normalDesc.MipLevels = 10;
    ComPtr<ID3D11Texture2D> mipTexture;
    RequireD3D(device.CreateTexture2D(&normalDesc, nullptr, &mipTexture));
    RequireD3D(device.CreateShaderResourceView(mipTexture.Get(), nullptr,
                                               mapped.normal.ReleaseAndGetAddressOf()));
    mapped.normalLease = normalCache.Acquire(mapped.normal.Get());
    auto duplicate = mapped;
    RequireD3D(device.CreateShaderResourceView(mipTexture.Get(), nullptr,
                                               duplicate.normal.ReleaseAndGetAddressOf()));
    Snapshot compact;
    compact.geometry = {mapped, duplicate};
    RetainWithinBudget(compact, settings);
    Require(compact.geometry.size() == 2 && !compact.omittedNormalMaps && compact.geometry[0].normal &&
                compact.geometry[0].normal != mapped.normal && !compact.geometry[0].normalLease &&
                compact.geometry[0].normal == compact.geometry[1].normal,
            "oversized normal views lost their shared mip fallback or pinned the original");
    D3D11_SHADER_RESOURCE_VIEW_DESC mipView{};
    compact.geometry[0].normal->GetDesc(&mipView);
    constexpr unsigned normalBytes = (128 * 128 * 4 - 1) / 3 * 4;
    Require(mipView.Texture2D.MipLevels == 8 && mipView.Texture2D.MostDetailedMip == 0 &&
                compact.retainedBytes == 72 + 6 + 64 * 64 * 4 + normalBytes,
            "compact normal mip range or shared resource charge changed");

    // A simplified wall can keep a small normal chain before optional scenery fills the budget.
    auto facade = mapped;
    facade.structure = true;
    facade.owner = 1;
    facade.diffuse = draw.normal;
    auto largeProp = MakeDraw(device);
    largeProp.vertices = MakeBuffer(device, 1006 * 1024, D3D11_BIND_VERTEX_BUFFER);
    Snapshot neighborhood;
    neighborhood.geometry = {facade, largeProp};
    RetainWithinBudget(neighborhood, settings);
    Require(neighborhood.geometry.size() == 1 && neighborhood.geometry.front().structure &&
                neighborhood.geometry.front().diffuse != facade.diffuse &&
                neighborhood.geometry.front().normal && neighborhood.geometry.front().normal != facade.normal &&
                !neighborhood.omittedNormalMaps && neighborhood.retainedBytes <= 1024 * 1024,
            "optional scenery displaced the simplified facade's bounded normal allocation");
    neighborhood.geometry.front().normal->GetDesc(&mipView);
    Require(mipView.Texture2D.MipLevels == 6, "facade normal exceeded its share of the scenery budget");

    draw.windowCandidate = true;
    Snapshot glass;
    glass.geometry = {draw};
    RetainWithinBudget(glass, settings);
    Require(glass.geometry.empty(), "exterior glass was captured without its required aperture inputs");
    settings.maxRetainedMiB = 2;
    Snapshot roomy;
    roomy.geometry = {draw};
    RetainWithinBudget(roomy, settings);
    Require(roomy.geometry.size() == 1 && roomy.geometry.front().normal,
            "normal evidence was lost even when it fit the budget");

    settings.maxRetainedMiB = 1;
    settings.maxDraws = 8;
    auto nearby = MakeDraw(device);
    nearby.owner = 20;
    nearby.structure = true;
    nearby.vertices = MakeBuffer(device, 400 * 1024, D3D11_BIND_VERTEX_BUFFER);
    auto extraNearby = nearby;
    extraNearby.vertices = MakeBuffer(device, 400 * 1024, D3D11_BIND_VERTEX_BUFFER);
    auto landmark = MakeDraw(device);
    landmark.owner = 21;
    landmark.structure = true;
    landmark.vertices = MakeBuffer(device, 400 * 1024, D3D11_BIND_VERTEX_BUFFER);
    auto terrain = MakeDraw(device);
    terrain.landscape = true;
    terrain.vertices = MakeBuffer(device, 128 * 1024, D3D11_BIND_VERTEX_BUFFER);
    auto clutter = MakeDraw(device);
    clutter.vertices = MakeBuffer(device, 128 * 1024, D3D11_BIND_VERTEX_BUFFER);
    Snapshot city;
    city.geometry = {clutter, terrain, nearby, extraNearby, landmark};
    RetainWithinBudget(city, settings);
    Require(city.geometry.size() == 3 && city.geometry[0].landscape && city.geometry[1].owner == 21 &&
                city.geometry[2].owner == clutter.owner && city.supportedStructures == 2 &&
                city.retainedStructures == 1,
            "the capture kept part of an unaffordable building or lost the complete landmark");

    Snapshot animated;
    auto skinPart = MakeDraw(device);
    skinPart.skinGroup = 1;
    auto otherPart = skinPart;
    otherPart.vertices = MakeBuffer(device, 2 * 1024 * 1024, D3D11_BIND_VERTEX_BUFFER);
    auto ordinary = skinPart;
    ordinary.skinGroup = 0;
    animated.geometry = {skinPart, ordinary, otherPart};
    RetainWithinBudget(animated, settings);
    Require(animated.geometry.size() == 1 && !animated.geometry.front().skinGroup &&
                animated.retainedBytes == 72 + 6 + 64 * 64 * 4,
            "a rejected skin group retained one partition or consumed the budget for a shared resource");

    Snapshot completeSkin;
    auto track = std::make_shared<TransformTrack>();
    track->samples = {{{0, 0, 0}}, {{1, 0, 0}}};
    auto motion = std::make_shared<ObjectMotion>();
    motion->nodes = {{Mat4::Identity(), track}};
    skinPart.motion = motion;
    completeSkin.geometry = {skinPart, skinPart};
    RetainWithinBudget(completeSkin, settings);
    Require(completeSkin.geometry.size() == 2 &&
                completeSkin.retainedBytes ==
                    72 + 6 + 64 * 64 * 4 + 2 * (sizeof(ObjectMotion) + sizeof(MotionNode)) +
                        sizeof(TransformTrack) + track->samples.capacity() * sizeof(TransformSample),
            "a retained skin group failed to share its sampled animation track");
}
// Keep nearby building surfaces when layered terrain competes for the exterior budget.
void CheckTerrainAndStructureRetention(ID3D11Device& device)
{
    auto skyline = MakeDraw(device);
    skyline.distant = true;
    skyline.landscape = true;
    auto window = MakeDraw(device);
    window.windowCandidate = true;
    std::vector<Draw> candidates{skyline, window};

    D3D11_TEXTURE2D_DESC layerDescription{};
    layerDescription.Width = layerDescription.Height = 256;
    layerDescription.MipLevels = layerDescription.ArraySize = layerDescription.SampleDesc.Count = 1;
    layerDescription.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    layerDescription.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    for (unsigned tile = 0; tile < 4; ++tile)
    {
        auto terrain = MakeDraw(device);
        terrain.landscape = true;
        auto layers = std::make_shared<LandscapeSurface>();
        layers->diffuse[0] = terrain.diffuse;
        ComPtr<ID3D11Texture2D> texture;
        RequireD3D(device.CreateTexture2D(&layerDescription, nullptr, &texture));
        RequireD3D(device.CreateShaderResourceView(texture.Get(), nullptr, &layers->normal[0]));
        terrain.landscapeLayers = std::move(layers);
        candidates.push_back(std::move(terrain));
    }
    for (const RE::FormID owner : {1u, 2u})
    {
        auto wall = MakeDraw(device);
        wall.structure = true;
        wall.owner = owner;
        wall.vertices = MakeBuffer(device, 192 * 1024, D3D11_BIND_VERTEX_BUFFER);
        candidates.push_back(std::move(wall));
    }

    // Exercise the same selection with the resource limit and the draw limit independently.
    for (const auto& [maxDraws, maxMiB] : {std::pair{12u, 1u}, std::pair{5u, 4u}})
    {
        Config settings;
        settings.maxDraws = maxDraws;
        settings.maxRetainedMiB = maxMiB;
        Snapshot snapshot;
        snapshot.geometry = candidates;
        RetainWithinBudget(snapshot, settings);
        Require(snapshot.supportedStructures == 2 && snapshot.retainedStructures == 2,
                "layered terrain left windows and skyline visible but starved both buildings");
        const auto count = [&](auto predicate) { return std::ranges::count_if(snapshot.geometry, predicate); };
        Require(count([](const Draw& draw) { return draw.distant; }) == 1 &&
                    count([](const Draw& draw) { return draw.windowCandidate; }) == 1 &&
                    count([](const Draw& draw) { return draw.landscapeLayers != nullptr; }) >= 1,
                "building coverage displaced the skyline, window, or all layered terrain");
        Require(snapshot.geometry.size() <= maxDraws && snapshot.retainedBytes <= maxMiB * 1024 * 1024,
                "scenery coverage exceeded the capture budget");
    }
}

// Keep attached geometry only with its complete shell, even when individual surfaces could fit.
void CheckAttachedFacadeRetention(ID3D11Device& device)
{
    auto wall = MakeDraw(device);
    wall.structure = true;
    wall.owner = 10;
    auto roof = wall;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = 1024;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> texture;
    RequireD3D(device.CreateTexture2D(&desc, nullptr, &texture));
    RequireD3D(device.CreateShaderResourceView(texture.Get(), nullptr, roof.diffuse.ReleaseAndGetAddressOf()));

    auto missingWall = MakeDraw(device);
    missingWall.structure = true;
    missingWall.owner = 20;
    auto missingRoof = missingWall;
    missingRoof.vertices = MakeBuffer(device, 2 * 1024 * 1024, D3D11_BIND_VERTEX_BUFFER);
    auto window = MakeDraw(device);
    window.windowCandidate = true;
    window.owner = wall.owner;
    window.normal = window.diffuse;
    auto mountedWindow = window;
    mountedWindow.owner = 11;
    mountedWindow.glazingHost = wall.owner;
    auto companionTrim = MakeDraw(device);
    companionTrim.owner = mountedWindow.owner;
    auto missingWindow = window;
    missingWindow.owner = missingWall.owner;
    auto missingMountedWindow = mountedWindow;
    missingMountedWindow.owner = 21;
    missingMountedWindow.glazingHost = missingWall.owner;
    auto missingTrim = companionTrim;
    missingTrim.owner = missingMountedWindow.owner;
    auto missingDoor = MakeDraw(device);
    missingDoor.owner = 22;
    auto uncapturedWindow = window;
    uncapturedWindow.owner = 30;
    auto uncapturedMount = mountedWindow;
    uncapturedMount.owner = 31;
    uncapturedMount.glazingHost = uncapturedWindow.owner;
    auto standaloneWindow = window;
    standaloneWindow.owner = 40;
    auto terrain = MakeDraw(device);
    terrain.landscape = true;

    Snapshot candidates;
    candidates.missingStructures = {{wall.owner}, {missingWall.owner}, {uncapturedWindow.owner}};
    candidates.buildingEntrances.push_back({.exterior = missingDoor.owner, .host = missingWall.owner});
    candidates.geometry = {missingWindow, missingMountedWindow, missingTrim, missingDoor, uncapturedWindow,
                           uncapturedMount, window, mountedWindow, standaloneWindow, terrain, companionTrim,
                           missingWall, wall, missingRoof, roof};
    Config settings;
    settings.maxRetainedMiB = 1;
    auto compact = candidates;
    RetainWithinBudget(compact, settings);
    Require(compact.geometry.size() == 7 && compact.retainedStructures == 1 && compact.supportedStructures == 2,
            "the capture kept an incomplete facade or lost the complete lower-detail one");
    Require(std::ranges::count_if(compact.geometry, [&](const Draw& draw)
            { return draw.owner == wall.owner && draw.structure && draw.diffuse != roof.diffuse; }) == 2 &&
                std::ranges::count_if(compact.geometry, [&](const Draw& draw)
                { return draw.owner == mountedWindow.owner; }) == 2,
            "the reduced shell lost its roof or the separate window lost its trim");
    Require(std::ranges::count_if(compact.geometry, [&](const Draw& draw)
            { return draw.windowCandidate && draw.diffuse == window.diffuse && draw.normal == window.normal; }) == 3 &&
                std::ranges::any_of(compact.geometry, [](const Draw& draw) { return draw.landscape; }),
            "the complete facade, its aperture inputs, or unrelated scenery was lost");
    const auto expectedBytes = 4 * (72 + 6 + 64 * 64 * 4) + 4;
    Require(compact.retainedBytes == expectedBytes && compact.missingStructures.size() == 2 &&
                compact.missingStructures[0].owner == missingWall.owner && compact.missingStructures[0].hadCandidate &&
                compact.missingStructures[1].owner == uncapturedWindow.owner && !compact.missingStructures[1].hadCandidate,
            "an incomplete facade consumed the resource budget or was reported as retained");

    settings.maxRetainedMiB = 8;
    auto roomy = candidates;
    RetainWithinBudget(roomy, settings);
    Require(roomy.geometry.size() == 13 && roomy.retainedStructures == 2 &&
                std::ranges::any_of(roomy.geometry, [&](const Draw& draw) { return draw.diffuse == roof.diffuse; }),
            "an affordable complete facade or its full-detail material did not survive capture");

    settings.maxDraws = 2;
    RetainWithinBudget(candidates, settings);
    Require(candidates.geometry.size() == 2 && candidates.retainedStructures == 0 &&
                std::ranges::all_of(candidates.geometry, [&](const Draw& draw)
                { return draw.landscape || draw.owner == standaloneWindow.owner; }),
            "the draw limit left a partial shell or unsupported attached detail in the scene");
}

// Keep distant object blocks intact under both the byte and draw limits.
void CheckDistantObjectBlockRetention(ID3D11Device& device)
{
    auto upper = MakeDraw(device);
    upper.distant = upper.objectLODProxy = true;
    upper.objectLODGroup = 1;
    auto base = upper;
    base.vertices = MakeBuffer(device, 2 * 1024 * 1024, D3D11_BIND_VERTEX_BUFFER);
    auto separate = upper;
    separate.objectLODGroup = 2;
    auto ground = MakeDraw(device);
    ground.distant = ground.landscape = true;
    Snapshot candidates;
    candidates.geometry = {upper, base, separate, ground};

    Config settings;
    settings.maxRetainedMiB = 1;
    auto compact = candidates;
    RetainWithinBudget(compact, settings);
    Require(compact.geometry.size() == 2 && compact.geometry.front().landscape &&
                compact.geometry.back().objectLODGroup == separate.objectLODGroup &&
                compact.retainedBytes == 2 * (72 + 6 + 64 * 64 * 4),
            "the budget retained a floating LOD fragment or charged the rejected block");

    settings.maxRetainedMiB = 4;
    auto roomy = candidates;
    RetainWithinBudget(roomy, settings);
    Require(roomy.geometry.size() == candidates.geometry.size(), "an affordable complete object LOD block was lost");
    settings.maxDraws = 1;
    RetainWithinBudget(candidates, settings);
    Require(candidates.geometry.size() == 1 && candidates.geometry.front().objectLODGroup == separate.objectLODGroup,
            "the draw limit split a distant object block");
}

// Never expose a bare distant card when a packed atlas or its camera-facing transform is unavailable.
void CheckDistantSurfaceRetention(ID3D11Device& device)
{
    Config settings;
    settings.maxRetainedMiB = 1;
    auto panel = MakeDraw(device);
    panel.distant = panel.objectLODProxy = true;
    panel.objectLODGroup = 1;
    auto independent = MakeDraw(device);
    independent.distant = true;
    for (const unsigned levels : {1u, 11u})
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = 1024;
        desc.MipLevels = levels;
        desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> texture;
        RequireD3D(device.CreateTexture2D(&desc, nullptr, &texture));
        auto atlas = panel;
        RequireD3D(device.CreateShaderResourceView(texture.Get(), nullptr, atlas.diffuse.ReleaseAndGetAddressOf()));
        Snapshot tight;
        tight.geometry = {panel, atlas, independent};
        auto roomy = tight;
        RetainWithinBudget(tight, settings);
        Require(tight.geometry.size() == 1 && tight.geometry.front().vertices == independent.vertices &&
                    tight.retainedBytes == 72 + 6 + 64 * 64 * 4,
                "distant block retained a flat substitute, blurred atlas or orphaned panel");
        auto generous = settings;
        generous.maxRetainedMiB = 8;
        RetainWithinBudget(roomy, generous);
        Require(roomy.geometry.size() == 3 && std::ranges::contains(roomy.geometry, atlas.diffuse, &Draw::diffuse),
                "an affordable atlas was lost or replaced during the skyline reservation");
    }

    using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
    auto missingUV = panel;
    missingUV.hasUV = false;
    auto cloud = independent;
    cloud.shaderFlags = static_cast<std::uint64_t>(Flag::kCloudLOD);
    auto fixedCard = independent;
    fixedCard.shaderFlags = static_cast<std::uint64_t>(Flag::kBillboard);
    auto facing = fixedCard;
    facing.billboards.push_back({Mat4::Identity(), 1});
    auto animated = fixedCard;
    auto motion = std::make_shared<ObjectMotion>();
    motion->nodes.push_back({Mat4::Identity(), {}, ~0u, 3});
    animated.motion = motion;
    Snapshot mixed;
    mixed.geometry = {panel, missingUV, cloud, fixedCard, facing, animated};
    RetainWithinBudget(mixed, settings);
    Require(mixed.geometry.size() == 2 && !mixed.geometry.front().billboards.empty() &&
                mixed.geometry.back().motion == motion,
            "distant selection exposed an unsupported sheet or dropped a working billboard");
}

// Check the production budgeting coroutine yields before processing a large candidate set.
void CheckIncrementalRetention(ID3D11Device& device)
{
    Config settings;
    settings.maxDraws = 12;
    settings.maxRetainedMiB = 1;
    Snapshot completed, incremental;
    auto draw = MakeDraw(device);
    Config dense;
    dense.maxDraws = 12000;
    completed.geometry.reserve(CaptureCandidateLimit(dense));
    for (unsigned index = 0; index < 256; ++index)
    {
        draw.owner = index + 1;
        draw.distant = index < 32;
        draw.structure = index >= 32 && index < 64;
        draw.windowCandidate = index >= 64 && index < 80;
        completed.geometry.push_back(draw);
    }
    incremental.geometry = completed.geometry;
    RetainWithinBudget(completed, settings);
    Require(completed.geometry.capacity() <= settings.maxDraws,
            "the published snapshot retained the entire candidate allocation");
    DeferredReleaseQueue retirement;
    auto task = RetainWithinBudgetIncrementally(incremental, settings, &retirement);
    unsigned slices = 0;
    while (task)
    {
        task.RunSlice([] { return std::chrono::steady_clock::time_point{}; }, std::chrono::seconds(1), 7);
        ++slices;
        Require(slices < 2000, "incremental retention never completed");
    }
    Require(slices > 10 && completed.retainedBytes == incremental.retainedBytes &&
                completed.geometry.size() == incremental.geometry.size(),
            "retention ignored update slices or changed resource accounting");
    for (std::size_t index = 0; index < completed.geometry.size(); ++index)
    {
        Require(completed.geometry[index].owner == incremental.geometry[index].owner,
                "incremental retention changed scenery priority");
    }
    // Cancellation must leave every live candidate owned by the partial snapshot.
    Snapshot interrupted;
    interrupted.geometry = incremental.geometry;
    auto cancelled = RetainWithinBudgetIncrementally(interrupted, settings, &retirement);
    for (unsigned step = 0; step < 20; ++step)
    {
        cancelled.Resume();
    }
    cancelled = {};
    for (const auto& candidate : interrupted.geometry)
    {
        Require(candidate.vertices && candidate.diffuse, "cancelled retention stranded a captured resource");
    }
    Require(!retirement.Empty(), "retention destroyed its accounting collections inline");
    while (retirement.ReleaseOne())
    {
    }
    Require(interrupted.geometry.size() == incremental.geometry.size() &&
                interrupted.geometry.front().diffuse == incremental.geometry.front().diffuse,
            "accounting retirement mutated the captured geometry");
}
// Exercise actual pane-cache reuse, invalidation, scan eviction, and retained source-view lifetime.
void CheckPaneCaptureReuse(ID3D11Device& device)
{
    auto draw = MakeDraw(device);
    draw.owner = 17;
    draw.model = "architecture/example/interior.nif";
    std::string observed = "geometry,transform,material,texture-view";
    PaneCaptureCache cache(
        [&](RE::BSGeometry*, RE::FormID owner, const std::string& model)
        {
            Require(owner == draw.owner && model == draw.model,
                    "pane input adapter lost its capture identity");
            PaneCaptureInputs input;
            input.fingerprint = observed;
            input.sourceViews.push_back(draw.diffuse);
            return input;
        });
    cache.BeginScan();
    cache.Store(nullptr, draw);
    for (unsigned scan = 0; scan < 4; ++scan)
    {
        cache.BeginScan();
        const auto* reused = cache.Find(nullptr, draw.owner, draw.model);
        Require(reused && reused->diffuse == draw.diffuse && reused->vertices == draw.vertices,
                "unchanged discovery recreated a pane's retained resources");
        auto prune = cache.EndScan();
        while (prune.Resume())
        {
        }
    }
    for (const auto* changed : {"new geometry", "new transform", "new material", "streamed texture view"})
    {
        observed = changed;
        Require(cache.Find(nullptr, draw.owner, draw.model) == nullptr,
                "changed capture inputs reused a stale pane");
        cache.Store(nullptr, draw);
        Require(cache.Find(nullptr, draw.owner, draw.model) != nullptr,
                "replacement pane capture was not reusable");
    }
    cache.BeginScan();
    auto prune = cache.EndScan();
    while (prune.Resume())
    {
    }
    Require(!cache.Find(nullptr, draw.owner, draw.model), "removed pane retained an obsolete capture");
    cache.Store(nullptr, draw);
    cache.Clear();
    Require(!cache.Find(nullptr, draw.owner, draw.model),
            "settings invalidation retained an old pane capture");
}
// Clear the production pane cache and partial output without releasing a whole cancelled scan inline.
void CheckCancelledPaneRetirement(ID3D11Device& device)
{
    DeferredReleaseQueue retirement;
    PaneCaptureCache cache(
        [](RE::BSGeometry*, RE::FormID, const std::string&)
        {
            PaneCaptureInputs inputs;
            inputs.fingerprint = "stable pane input";
            return inputs;
        },
        &retirement);
    std::vector<Draw> partialPanes;
    std::vector<std::weak_ptr<const RetainedTexture>> leases;
    std::array<unsigned, 256> identities{};
    for (auto& identity : identities)
    {
        auto draw = MakeDraw(device);
        auto lease = std::make_shared<const RetainedTexture>(RetainedTexture{draw.diffuse});
        leases.push_back(lease);
        draw.textureLeases.push_back(std::move(lease));
        cache.Store(reinterpret_cast<RE::BSGeometry*>(&identity), draw);
        partialPanes.push_back(std::move(draw));
    }
    // Cancel any suspended cache scan before invalidating its input collection.
    auto scan = cache.EndScan();
    Require(scan.Resume(), "pane-cache scan did not suspend");
    scan = {};
    retirement.Retire(partialPanes);
    cache.Clear();
    Require(partialPanes.empty() &&
                cache.Find(reinterpret_cast<RE::BSGeometry*>(&identities.front()), 0, "") == nullptr,
            "cancelled pane inputs remained available to the next scene");
    Require(std::none_of(leases.begin(), leases.end(), [](const auto& lease) { return lease.expired(); }),
            "pane cancellation synchronously destroyed cached GPU leases");
    unsigned updates = 0;
    const auto now = [] { return std::chrono::steady_clock::time_point{}; };
    while (!retirement.Empty())
    {
        const auto before = std::count_if(leases.begin(), leases.end(),
                                          [](const auto& lease) { return lease.expired(); });
        retirement.ReleaseUntil(now, now() + std::chrono::seconds(1), 7);
        const auto after = std::count_if(leases.begin(), leases.end(),
                                         [](const auto& lease) { return lease.expired(); });
        Require(after - before <= 7, "one pane-retirement step released several cache entries");
        Require(++updates < 512, "cancelled pane resources failed to drain");
    }
    Require(updates > 1 &&
                std::all_of(leases.begin(), leases.end(), [](const auto& lease) { return lease.expired(); }),
            "pane cache retirement leaked GPU leases or ignored its slice limit");
}
// Advance real material preparation across simulated frames until the requested pane is ready.
void WaitForAperture(RenderDevice& gpu, DrawBindings& bindings, const std::vector<Draw>& panes,
                     const Draw& expected)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do
    {
        bindings.PrepareApertures(panes);
        gpu.context->Flush();
        std::this_thread::yield();
    } while (!bindings.FindAutomaticAperture(expected) && std::chrono::steady_clock::now() < deadline);
    Require(bindings.FindAutomaticAperture(expected).has_value(), "aperture preparation did not finish");
}

// Verify ordinary and aperture draws with the retained GPU inputs.
void CheckBindings(RenderDevice& gpu, const Config& settings)
{
    DrawBindings bindings(gpu, settings);
    auto draw = MakeDraw(*gpu.device.Get());
    draw.uvTransform = {2, 3, 4, 5};
    EffectCurve opacity;
    opacity.variable = 5;
    opacity.cycle = 2;
    opacity.end = 1;
    opacity.samples = {0, 1};
    draw.animation = {opacity};
    RenderParams params{};
    params.view = Mat4::Identity();
    params.view.m[0][3] = 12;
    auto model = Mat4::Identity();
    model.m[1][3] = 37;
    Require(bindings.PrepareDraw(draw, model, params, 0.25), "material binding failed");
    const auto uploaded = ReadConstants(gpu);
    Require(uploaded.model.m[1][3] == 37 && uploaded.view.m[0][3] == 12,
            "draw preparation lost the model or frame camera");
    Require(uploaded.surface.z == 0.25f && uploaded.uvTransform.w == 5,
            "animation time or authored UVs were lost at the component boundary");
    Require(uploaded.viewport.w == 1 && uploaded.quality.y == 1, "vertex attribute flags were not uploaded");
    draw.animation.front().phase = -.25f;
    Require(bindings.PrepareDraw(draw, model, params, .5) && ReadConstants(gpu).surface.z == .25f,
            "a later capture slice advanced effect animation from the snapshot start");
    draw.animation.front().phase = 0;
    draw.sourceBlend = 15;
    Require(!bindings.BlendSurface(draw), "unsupported source blend must be rejected");
    draw.sourceBlend = 6;
    Require(bindings.BlendSurface(draw), "authored alpha blending was rejected");

    auto second = MakeDraw(*gpu.device.Get());
    draw.autoAperture = second.autoAperture = true;
    Require(!bindings.PrepareDraw(draw, model, params, 0, DrawCoverage::Aperture),
            "pending mask replaced the original window");
    bindings.PrepareApertures({draw, second});
    Require(!bindings.FindAutomaticAperture(draw),
            "first aperture submission waited for a GPU readback in the same frame");
    WaitForAperture(gpu, bindings, {draw, second}, draw);
    Require(bindings.PrepareDraw(draw, model, params, 0, DrawCoverage::Aperture),
            "first generated mask was not available");
    ComPtr<ID3D11ShaderResourceView> firstMaterial;
    gpu.context->PSGetShaderResources(19, 1, &firstMaterial);
    Require(firstMaterial != nullptr, "The draw path did not bind a cached glass classification");
    auto sharedFirst = draw;
    sharedFirst.diffuse = RetainTextureView(draw.diffuse.Get());
    Require(bindings.PrepareDraw(sharedFirst, model, params, 0, DrawCoverage::Aperture),
            "a second shape using the same texture needed a separate aperture generation");
    ComPtr<ID3D11ShaderResourceView> sharedMaterial;
    gpu.context->PSGetShaderResources(19, 1, &sharedMaterial);
    Require(sharedMaterial == firstMaterial, "Aliased diffuse views did not reuse the glass classification");
    Require(!bindings.PrepareDraw(second, model, params, 0, DrawCoverage::Aperture),
            "more than one mask was generated per frame");
    WaitForAperture(gpu, bindings, {draw, second}, second);
    Require(bindings.PrepareDraw(second, model, params, 0, DrawCoverage::Aperture),
            "the next material never completed");
    // A changed pane can retain a fresh SRV during a fallback discovery scan.
    // Shared pixels must keep their masks through all of those view changes.
    for (unsigned scan = 0; scan < 3; ++scan)
    {
        draw.diffuse = RetainTextureView(draw.diffuse.Get());
        second.diffuse = RetainTextureView(second.diffuse.Get());
        auto shared = second;
        shared.diffuse = RetainTextureView(second.diffuse.Get());
        bindings.PrepareApertures({draw, second, shared});
        Require(bindings.PrepareDraw(draw, model, params, 0, DrawCoverage::Aperture) &&
                    bindings.PrepareDraw(second, model, params, 0, DrawCoverage::Aperture) &&
                    bindings.PrepareDraw(shared, model, params, 0, DrawCoverage::Aperture),
                "rediscovery or a shared texture view discarded an existing aperture mask");
    }
    bindings.PrepareApertures({second});
    Require(!bindings.PrepareDraw(draw, model, params, 0, DrawCoverage::Aperture),
            "unused mask retained its resources");
    auto withGlow = second;
    withGlow.apertureGlow = MakeDraw(*gpu.device.Get()).diffuse;
    Require(!bindings.FindAutomaticAperture(withGlow), "different glow inputs reused the cached mask");
    WaitForAperture(gpu, bindings, {second, withGlow}, withGlow);
    Require(bindings.FindAutomaticAperture(withGlow).value_or(nullptr),
            "the draw path did not prepare a mask for the changed glow input");
    auto sameGlow = withGlow;
    sameGlow.apertureGlow = RetainTextureView(withGlow.apertureGlow.Get());
    Require(bindings.FindAutomaticAperture(sameGlow) == bindings.FindAutomaticAperture(withGlow),
            "the same glow texture through a different view lost its cached mask");
    auto withMaterialMask = second;
    withMaterialMask.apertureMaterialMask = MakeDraw(*gpu.device.Get()).diffuse;
    Require(!bindings.FindAutomaticAperture(withMaterialMask),
            "different material evidence reused the cached mask");
    WaitForAperture(gpu, bindings, {second, withMaterialMask}, withMaterialMask);
    Require(bindings.FindAutomaticAperture(withMaterialMask).value_or(nullptr),
            "the draw path did not prepare a mask for changed material evidence");
    auto estimated = second;
    estimated.autoAperture = false;
    Require(bindings.PrepareDraw(estimated, model, params, 0, DrawCoverage::Aperture),
            "Estimated coverage could not use the loaded material");
    ComPtr<ID3D11ShaderResourceView> estimatedMaterial;
    gpu.context->PSGetShaderResources(19, 1, &estimatedMaterial);
    Require(estimatedMaterial != nullptr,
            "Geometry fallback lost the source material's glass classification");
    bindings.ClearApertures();
    Require(!bindings.PrepareDraw(second, model, params, 0, DrawCoverage::Aperture),
            "inactive scene did not clear texture masks");
    // Manual and estimated openings also receive classification without automatic aperture generation.
    second.autoAperture = false;
    bindings.PrepareApertures({second});
    Require(bindings.PrepareDraw(second, model, params, 0, DrawCoverage::Aperture),
            "Profile-only glass could not be prepared");
    ComPtr<ID3D11ShaderResourceView> manualMaterial;
    gpu.context->PSGetShaderResources(19, 1, &manualMaterial);
    Require(manualMaterial != nullptr, "Glass classification depended on automatic aperture generation");
    bindings.ClearApertures();
    Require(bindings.PrepareDraw(second, model, params, 0, DrawCoverage::Aperture),
            "An estimated opening lost its geometry");
    ComPtr<ID3D11ShaderResourceView> clearedMaterial;
    gpu.context->PSGetShaderResources(19, 1, &clearedMaterial);
    Require(!clearedMaterial, "An old stained-glass classification leaked into an unclassified draw");
}

// Read one exterior color pixel after running the retained draw pipeline on WARP.
Float4 ReadExteriorColor(RenderDevice& gpu, unsigned x, unsigned y)
{
    D3D11_TEXTURE2D_DESC desc{};
    gpu.sceneTexture->GetDesc(&desc);
    desc.Width = desc.Height = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    RequireD3D(gpu.device->CreateTexture2D(&desc, nullptr, &staging));
    const D3D11_BOX pixel{x, y, 0, x + 1, y + 1, 1};
    gpu.context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, gpu.sceneTexture.Get(), 0, &pixel);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    RequireD3D(gpu.context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
    std::array<std::uint16_t, 4> color{};
    std::memcpy(color.data(), mapped.pData, sizeof(color));
    gpu.context->Unmap(staging.Get(), 0);
    return {DirectX::PackedVector::XMConvertHalfToFloat(color[0]),
            DirectX::PackedVector::XMConvertHalfToFloat(color[1]),
            DirectX::PackedVector::XMConvertHalfToFloat(color[2]),
            DirectX::PackedVector::XMConvertHalfToFloat(color[3])};
}

// Set up a restricted sRGB view whose sharp and coarse BC1 mips have distinct colors.
ComPtr<ID3D11Texture2D> MakeBuildingMipTexture(ID3D11Device& device)
{
    constexpr unsigned size = 2048;
    constexpr unsigned levels = 12;
    std::array<std::vector<std::uint64_t>, levels> blocks;
    std::array<D3D11_SUBRESOURCE_DATA, levels> mips{};
    for (unsigned level = 0; level < levels; ++level)
    {
        const unsigned blocksPerRow = ((size >> level) + 3) / 4;
        const std::uint64_t color = level < 4 ? 0xf800 : 0x07e0;
        blocks[level].assign(blocksPerRow * blocksPerRow, color);
        mips[level] = {blocks[level].data(), blocksPerRow * 8, 0};
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = size;
    desc.MipLevels = levels;
    desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_BC1_TYPELESS;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> texture;
    RequireD3D(device.CreateTexture2D(&desc, mips.data(), &texture));
    return texture;
}

// Exercise sight-line priorities through production retention, including a rotated mounted opening.
void CheckWindowMaterialPriority(ID3D11Device& device)
{
    Config settings;
    settings.maxRetainedMiB = 1;
    settings.maxDraws = 12;
    Mat4 world = Mat4::Identity();
    world.m[0][0] = world.m[1][1] = 0;
    world.m[0][1] = -1;
    world.m[1][0] = 1;
    world.m[0][3] = 800;
    world.m[1][3] = -300;
    Snapshot source;
    source.origin = Transform(world, {0, 100, 0});
    source.doors = {{1, 2, 3, 4, 20, {}}, {5, 6, 7, 4, 10, source.origin}};
    source.shells = {{10, Transform(world, {}), 200,
                      MakeHostVolume(world, {-100, -100, -100}, {100, 100, 100}, 0)}};
    auto shell = MakeDraw(device);
    shell.structure = true;
    shell.owner = 10;
    shell.center = Transform(world, {});
    auto window = MakeDraw(device);
    window.windowCandidate = true;
    window.owner = 11;
    window.glazingHost = shell.owner;
    window.center = Transform(world, {0, 100, 0});
    auto rear = MakeDraw(device);
    rear.center = Transform(world, {0, -300, 0});
    auto side = MakeDraw(device);
    side.center = Transform(world, {350, 120, 0});
    auto front = MakeDraw(device);
    front.center = Transform(world, {0, 300, 0});
    for (auto* surface : {&rear, &side, &front})
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = desc.Height = 384;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> texture;
        RequireD3D(device.CreateTexture2D(&desc, nullptr, &texture));
        RequireD3D(device.CreateShaderResourceView(texture.Get(), nullptr, &surface->normal));
    }
    source.geometry = {window, shell, rear, side, front};
    // A close multi-part structure must survive even when the outdoor camera favored another wall.
    auto limited = settings;
    limited.maxDraws = 4;
    auto canopy = front;
    canopy.owner = 30;
    canopy.structure = true;
    canopy.radius = 90;
    auto post = canopy;
    post.center = Transform(world, {0, 700, 0});
    post.radius = 12;
    auto backgroundWall = rear;
    backgroundWall.owner = 40;
    backgroundWall.structure = true;
    auto tight = source;
    tight.geometry = {window, backgroundWall, shell, post, canopy};
    RetainWithinBudget(tight, limited);
    Require(tight.geometry.size() == 4 &&
                std::ranges::count(tight.geometry, canopy.owner, &Draw::owner) == 2 &&
                std::ranges::contains(tight.geometry, window.owner, &Draw::owner) &&
                std::ranges::contains(tight.geometry, shell.owner, &Draw::owner),
            "background scenery displaced a structure at the glass or its supporting window");

    // Smaller stationary pieces can be captured as details instead of building groups.
    canopy.structure = false;
    canopy.facadeDetail = true;
    canopy.center = Transform(world, {0, 500, 0});
    limited.maxDraws = 3;
    tight = source;
    tight.geometry = {window, shell, backgroundWall, canopy};
    RetainWithinBudget(tight, limited);
    Require(tight.geometry.size() == 3 && std::ranges::contains(tight.geometry, canopy.owner, &Draw::owner),
            "a stationary foreground detail lost its slot to the background");

    // A side corner, furniture and foliage should beat a farther wall, clutter and skyline.
    auto corner = post;
    corner.owner = 51;
    corner.center = Transform(world, {-590, 150, 0});
    auto chair = MakeDraw(device);
    chair.owner = 52;
    chair.center = Transform(world, {10, 300, -70});
    auto plant = MakeDraw(device);
    plant.owner = 53;
    plant.alphaBlend = true;
    plant.center = Transform(world, {20, 200, -50});
    auto farProp = chair;
    farProp.owner = 54;
    farProp.center = Transform(world, {0, 980, 0});
    auto skyline = farProp;
    skyline.distant = true;
    backgroundWall.center = Transform(world, {0, 900, 0});
    tight = source;
    tight.geometry = {skyline, window, shell, backgroundWall, corner, farProp, chair, plant};
    limited.maxDraws = 5;
    RetainWithinBudget(tight, limited);
    Require(tight.geometry.size() == 5 && tight.geometry[2].owner == corner.owner &&
                tight.geometry[3].owner == chair.owner && tight.geometry[4].owner == plant.owner,
            "distant scenery displaced nearby objects or changed their submission order");

    // Byte pressure must favor the nearest object even when both fit the foreground range.
    tight = source;
    chair.vertices = MakeBuffer(device, 600 * 1024, D3D11_BIND_VERTEX_BUFFER);
    plant.vertices = MakeBuffer(device, 600 * 1024, D3D11_BIND_VERTEX_BUFFER);
    tight.geometry = {window, shell, chair, plant};
    RetainWithinBudget(tight, limited);
    Require(tight.geometry.size() == 3 && tight.geometry.back().owner == plant.owner &&
                tight.retainedBytes <= 1024 * 1024,
            "an earlier, farther prop consumed the memory needed for nearby foliage");

    auto direct = source;
    RetainWithinBudget(direct, settings);
    Require(direct.geometry.size() == 5 && direct.geometry[2].vertices == rear.vertices &&
                direct.geometry[3].vertices == side.vertices && direct.geometry[4].normal == front.normal &&
                direct.omittedNormalMaps == 2 && direct.retainedBytes <= 1024 * 1024,
            "direct window view lost material priority or changed caster geometry");
    auto oblique = source;
    oblique.geometry.pop_back();
    RetainWithinBudget(oblique, settings);
    Require(oblique.geometry.size() == 4 && oblique.geometry.back().normal == side.normal,
            "oblique view did not outrank a surface behind the window");
    auto opposite = source;
    window.center = Transform(world, {0, -100, 0});
    opposite.geometry.push_back(window);
    RetainWithinBudget(opposite, settings);
    Require(opposite.geometry.size() == 6 && opposite.geometry[3].normal == rear.normal,
            "a second opening on the opposite wall did not receive equal priority");
    auto uncertain = source;
    uncertain.doors.clear();
    RetainWithinBudget(uncertain, settings);
    Require(uncertain.geometry.size() == 5 && uncertain.geometry[2].normal == rear.normal,
            "missing entrance evidence changed capture order");

    // Both walls need the same oversized texture. Only the directly visible one needs a sharper copy.
    const auto bricks = MakeBuildingMipTexture(device);
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_BC1_UNORM_SRGB;
    view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    view.Texture2D = {0, 12};
    RequireD3D(device.CreateShaderResourceView(bricks.Get(), &view, front.diffuse.ReleaseAndGetAddressOf()));
    // The full foliage texture fits alone. Its authored mips leave room for the chair as well.
    limited.maxRetainedMiB = 3;
    plant.diffuse = front.diffuse;
    plant.vertices = front.vertices;
    tight = source;
    tight.geometry = {window, shell, chair, plant};
    RetainWithinBudget(tight, limited);
    Require(tight.geometry.size() == 4 && tight.geometry.back().alphaBlend &&
                tight.geometry.back().diffuse && tight.geometry.back().diffuse != plant.diffuse &&
                tight.retainedBytes <= 3 * 1024 * 1024,
            "a full foliage texture displaced nearby geometry or lost its alpha material");

    rear.diffuse = front.diffuse;
    rear.structure = front.structure = true;
    rear.owner = 30;
    front.owner = 40;
    rear.normal.Reset();
    front.normal.Reset();
    source.geometry = {source.geometry.front(), shell, rear, front, front};
    auto crowded = source;
    RetainWithinBudget(source, settings);
    const auto backWall = std::ranges::find(source.geometry, rear.owner, &Draw::owner);
    const auto frontWall = std::ranges::find(source.geometry, front.owner, &Draw::owner);
    Require(source.geometry.size() == 5 && backWall != source.geometry.end() && frontWall != source.geometry.end() &&
                backWall->diffuse != frontWall->diffuse && source.retainedBytes <= 1024 * 1024 &&
                std::ranges::count_if(source.geometry, [&](const Draw& draw)
                { return draw.diffuse == frontWall->diffuse; }) == 2,
            "direct walls did not share an affordable upgrade independently of the rear wall");
    frontWall->diffuse->GetDesc(&view);
    Require(view.Texture2D.MipLevels == 10, "direct wall did not retain authored 512-pixel detail");
    backWall->diffuse->GetDesc(&view);
    Require(view.Texture2D.MipLevels == 8, "rear wall lost its 128-pixel fallback");

    // Exceed the entire budget with the source allocation, then fill most remaining bytes.
    settings.maxRetainedMiB = 8;
    D3D11_TEXTURE2D_DESC largeDesc{};
    largeDesc.Width = largeDesc.Height = 4096;
    largeDesc.MipLevels = 13;
    largeDesc.ArraySize = largeDesc.SampleDesc.Count = 1;
    largeDesc.Format = DXGI_FORMAT_BC1_UNORM_SRGB;
    largeDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> largeTexture;
    ComPtr<ID3D11ShaderResourceView> largeView;
    RequireD3D(device.CreateTexture2D(&largeDesc, nullptr, &largeTexture));
    RequireD3D(device.CreateShaderResourceView(largeTexture.Get(), nullptr, &largeView));
    for (auto& draw : crowded.geometry)
    {
        if (draw.owner == front.owner || draw.owner == rear.owner)
        {
            draw.diffuse = largeView;
        }
    }
    auto prop = MakeDraw(device);
    // Keep this optional load outside the immediate window surroundings.
    prop.center = Transform(world, {0, 2500, 0});
    prop.vertices = MakeBuffer(device, 8 * 1024 * 1024 - 112 * 1024, D3D11_BIND_VERTEX_BUFFER);
    crowded.geometry.push_back(prop);
    RetainWithinBudget(crowded, settings);
    const auto visible = std::ranges::find(crowded.geometry, front.owner, &Draw::owner);
    Require(crowded.geometry.size() == 6 && visible != crowded.geometry.end() &&
                crowded.retainedBytes <= 8 * 1024 * 1024,
            "early material upgrades exceeded their share or displaced affordable scenery");
    visible->diffuse->GetDesc(&view);
    Require(view.Texture2D.MipLevels == 9, "optional scenery consumed the direct-view material allowance");

    // A broad host mesh and an independently owned balcony can both sit behind the glazing plane.
    settings.maxRetainedMiB = 36;
    largeDesc.Width = largeDesc.Height = 8192;
    largeDesc.MipLevels = 14;
    RequireD3D(device.CreateTexture2D(&largeDesc, nullptr, largeTexture.ReleaseAndGetAddressOf()));
    RequireD3D(device.CreateShaderResourceView(largeTexture.Get(), nullptr, shell.diffuse.ReleaseAndGetAddressOf()));
    shell.normal = largeView;
    shell.center = Transform(world, {0, -80, 0});
    auto balcony = shell;
    balcony.owner = 50;
    balcony.center = Transform(world, {95, 90, 0});
    rear.diffuse = shell.diffuse;
    Snapshot close;
    close.origin = source.origin;
    close.doors = source.doors;
    close.shells = source.shells;
    window.center = close.origin;
    close.geometry = {window, rear, balcony, shell};
    RetainWithinBudget(close, settings);
    const auto host = std::ranges::find(close.geometry, shell.owner, &Draw::owner);
    const auto rail = std::ranges::find(close.geometry, balcony.owner, &Draw::owner);
    const auto background = std::ranges::find(close.geometry, rear.owner, &Draw::owner);
    Require(close.geometry.size() == 4 && host != close.geometry.end() && rail != close.geometry.end() &&
                background != close.geometry.end() && close.retainedBytes <= 36 * 1024 * 1024 &&
                host->diffuse == rail->diffuse && host->diffuse != background->diffuse &&
                host->normal && host->normal == rail->normal,
            "nearby structures lost shared detail or exceeded the capture budget");
    host->diffuse->GetDesc(&view);
    Require(view.Texture2D.MipLevels == 12, "nearby masonry lost its 2048-pixel authored diffuse chain");
    host->normal->GetDesc(&view);
    Require(view.Texture2D.MipLevels == 11, "nearby masonry lost its 1024-pixel authored normal chain");

    // An elevated roof can be a separate structure or a small detail with an alpha cutout.
    // A distant wall must not take its material allowance even if it is captured first.
    for (const bool structure : {false, true})
    {
        Snapshot terrace;
        terrace.origin = source.origin;
        terrace.doors = source.doors;
        terrace.shells = source.shells;
        auto roof = balcony;
        roof.structure = structure;
        roof.facadeDetail = !structure;
        roof.surface.x = .5f;
        roof.center = Transform(world, {0, 340, 220});
        roof.radius = 110;
        auto distantWall = backgroundWall;
        distantWall.center = Transform(world, {0, 3000, 0});
        distantWall.vertices = MakeBuffer(device, 35 * 1024 * 1024, D3D11_BIND_VERTEX_BUFFER);
        terrace.geometry = {window, source.geometry[1], distantWall, roof};
        RetainWithinBudget(terrace, settings);
        const auto retainedRoof = std::ranges::find(terrace.geometry, roof.owner, &Draw::owner);
        Require(retainedRoof != terrace.geometry.end() && retainedRoof->diffuse && retainedRoof->normal &&
                    retainedRoof->surface.x == roof.surface.x && terrace.retainedBytes <= 36 * 1024 * 1024,
                "foreground roof lost its material, cutout or budget limit");
        retainedRoof->diffuse->GetDesc(&view);
        Require(view.Texture2D.MipLevels == 12, "distant geometry displaced the roof's 2048-pixel texture");
        retainedRoof->normal->GetDesc(&view);
        Require(view.Texture2D.MipLevels == 11, "foreground roof lost its 1024-pixel normal map");
    }
}

// Render budgeted terrain, windows, and simplified building surfaces with the exterior shader.
void CheckLowDetailBuildings(RenderDevice& gpu, const Config& settings)
{
    gpu.context->ClearState();
    Require(gpu.Resize(64, 64, 1), "building render targets were unavailable");
    const float vertices[][3]{{-.25f, -.8f, .5f}, {-.25f, .8f, .5f}, {.25f, .8f, .5f}, {.25f, -.8f, .5f}};
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    auto quad = MakeDraw(*gpu.device.Get());
    quad.vertices = MakeBuffer(*gpu.device.Get(), sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
    quad.indices = MakeBuffer(*gpu.device.Get(), sizeof(indices), D3D11_BIND_INDEX_BUFFER);
    gpu.context->UpdateSubresource(quad.vertices.Get(), 0, nullptr, vertices, 0, 0);
    gpu.context->UpdateSubresource(quad.indices.Get(), 0, nullptr, indices, 0, 0);
    quad.hasColor = quad.hasUV = quad.hasVertexNormal = false;
    quad.stride = sizeof(vertices[0]);
    quad.count = 6;
    quad.ranges = {{0, 6}};

    auto window = quad;
    window.windowCandidate = true;
    window.normal = window.diffuse;
    window.world.m[0][3] = -.75f;
    auto terrain = quad;
    terrain.landscape = true;
    terrain.world.m[0][3] = -.25f;

    auto wall = quad;
    wall.structure = true;
    wall.owner = 1;
    wall.diffuseSRGB = true;
    wall.world.m[0][3] = .25f;
    wall.surface.x = .5f;
    const auto bricks = MakeBuildingMipTexture(*gpu.device.Get());
    D3D11_SHADER_RESOURCE_VIEW_DESC brickView{};
    brickView.Format = DXGI_FORMAT_BC1_UNORM_SRGB;
    brickView.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    brickView.Texture2D = {1, 7};
    RequireD3D(gpu.device->CreateShaderResourceView(bricks.Get(), &brickView, wall.diffuse.ReleaseAndGetAddressOf()));
    RetainedTextureCache textureCache;
    wall.textureLeases.push_back(textureCache.Acquire(wall.diffuse.Get()));
    wall.normal = quad.diffuse;
    wall.normalLease = textureCache.Acquire(wall.normal.Get());
    auto upperWall = wall;
    upperWall.world.m[1][1] = .5f;
    upperWall.world.m[1][3] = .4f;
    wall.world.m[1][1] = .5f;
    wall.world.m[1][3] = -.4f;
    RequireD3D(gpu.device->CreateShaderResourceView(bricks.Get(), &brickView,
                                                   upperWall.diffuse.ReleaseAndGetAddressOf()));

    auto roof = quad;
    roof.structure = true;
    roof.owner = 2;
    roof.world.m[0][3] = .75f;
    D3D11_TEXTURE2D_DESC roofDesc{};
    roofDesc.Width = 512;
    roofDesc.Height = 384;
    roofDesc.MipLevels = roofDesc.ArraySize = roofDesc.SampleDesc.Count = 1;
    roofDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    roofDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> roofTexture;
    RequireD3D(gpu.device->CreateTexture2D(&roofDesc, nullptr, &roofTexture));
    RequireD3D(gpu.device->CreateShaderResourceView(roofTexture.Get(), nullptr,
                                                   roof.diffuse.ReleaseAndGetAddressOf()));
    auto cutout = roof;
    cutout.owner = 3;
    cutout.surface.x = .5f;
    cutout.vertices = MakeBuffer(*gpu.device.Get(), 512 * 1024, D3D11_BIND_VERTEX_BUFFER);

    auto budget = settings;
    budget.maxRetainedMiB = 1;
    Snapshot snapshot;
    snapshot.geometry = {window, terrain, wall, roof, upperWall, cutout};
    snapshot.missingStructures = {{1}, {2}, {3}};
    auto fullDetail = snapshot;
    RetainWithinBudget(snapshot, budget);
    Require(snapshot.geometry.size() == 5 && snapshot.retainedStructures == 2 &&
                snapshot.missingStructures.size() == 1 && snapshot.missingStructures.front().owner == 3,
            "the low budget dropped building geometry or filled a cutout without alpha data");
    const auto& lower = snapshot.geometry[2];
    const auto& upper = snapshot.geometry[3];
    const auto& solid = snapshot.geometry[4];
    Require(snapshot.geometry[0].diffuse == window.diffuse && snapshot.geometry[0].normal == window.normal &&
                snapshot.geometry[1].diffuse == terrain.diffuse,
            "building simplification altered the terrain or window material");
    Require(lower.vertices == wall.vertices && lower.indices == wall.indices && lower.surface.x == wall.surface.x &&
                lower.normal == window.normal && lower.normalLease && lower.textureLeases.empty() && lower.diffuseSRGB &&
                lower.diffuse == upper.diffuse && lower.diffuse != wall.diffuse && solid.diffuse != roof.diffuse,
            "simplified structures changed the geometry, pinned source textures, or failed to share coarse mips");
    D3D11_SHADER_RESOURCE_VIEW_DESC reducedView{};
    lower.diffuse->GetDesc(&reducedView);
    Require(reducedView.Format == brickView.Format && reducedView.Texture2D.MipLevels == 4 &&
                reducedView.Texture2D.MostDetailedMip == 0,
            "the reduced view failed to preserve the exposed authored mip range and format");
    constexpr unsigned coarseBytes = (32 * 32 + 16 * 16 + 8 * 8 + 4 * 4) * 8;
    Require(snapshot.retainedBytes == sizeof(vertices) + sizeof(indices) + 64 * 64 * 4 + coarseBytes + 4,
            "the budget charged the original textures or counted a shared replacement twice");

    budget.maxRetainedMiB = 8;
    RetainWithinBudget(fullDetail, budget);
    Require(fullDetail.retainedStructures == 3 &&
                std::ranges::any_of(fullDetail.geometry, [&](const Draw& draw)
                { return draw.owner == wall.owner && draw.diffuse == wall.diffuse && draw.normal == wall.normal; }) &&
                std::ranges::any_of(fullDetail.geometry, [&](const Draw& draw)
                { return draw.owner == roof.owner && draw.diffuse == roof.diffuse; }),
            "a roomy budget simplified materials that fit at full detail");

    DrawBindings bindings(gpu, settings);
    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    gpu.context->RSSetViewports(1, &viewport);
    gpu.context->RSSetState(gpu.raster.Get());
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    auto* constants = gpu.constants.Get();
    gpu.context->VSSetConstantBuffers(0, 1, &constants);
    gpu.context->PSSetConstantBuffers(0, 1, &constants);
    auto* target = gpu.sceneRTV.Get();
    const float clear[4]{};
    gpu.context->ClearRenderTargetView(target, clear);
    gpu.context->OMSetRenderTargets(1, &target, nullptr);
    gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
    gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
    RenderParams params;
    params.view = Mat4::Identity();
    params.ambient = {1, 1, 1, 0};
    params.exteriorDepth = {.5f, 1, 1, 0};
    for (const auto& draw : snapshot.geometry)
    {
        Require(bindings.PrepareDraw(draw, draw.world, params, 0), "budgeted exterior material failed to bind");
        bindings.DrawRanges(draw);
    }
    gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
    for (unsigned y : {20u, 44u})
    {
        const auto bricksPixel = ReadExteriorColor(gpu, 40, y);
        Require(bricksPixel.y > .8f && bricksPixel.x < .05f && bricksPixel.w == 1,
                "the authored coarse mips did not render both wall surfaces");
    }
    const auto roofPixel = ReadExteriorColor(gpu, 56, 32);
    Require(roofPixel.x > .2f && roofPixel.x == roofPixel.y && roofPixel.y == roofPixel.z && roofPixel.w == 1 &&
                ReadExteriorColor(gpu, 8, 32).w == 1 && ReadExteriorColor(gpu, 24, 32).w == 1,
            "the scene lost its opaque building, window, or terrain after budgeting");
    gpu.context->ClearState();
}

// Exercise shoreline shading, ripple animation, and later geometry occlusion.
void CheckWaterRendering(RenderDevice& gpu, const Config& settings)
{
    gpu.context->ClearState();
    Require(gpu.Resize(64, 64, 1), "water targets were unavailable");
    DrawBindings bindings(gpu, settings);
    struct Vertex
    {
        float x, y, z;
        std::uint16_t u, v;
    };
    const Vertex vertices[]{
        {-1, -1, .5f, 0, 0x3c00}, {-1, 1, .5f, 0, 0}, {1, 1, .5f, 0x3c00, 0}, {1, -1, .5f, 0x3c00, 0x3c00}};
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    auto draw = MakeDraw(*gpu.device.Get());
    draw.vertices = MakeBuffer(*gpu.device.Get(), sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
    draw.indices = MakeBuffer(*gpu.device.Get(), sizeof(indices), D3D11_BIND_INDEX_BUFFER);
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, vertices, 0, 0);
    gpu.context->UpdateSubresource(draw.indices.Get(), 0, nullptr, indices, 0, 0);
    draw.descriptor = 2;
    draw.stride = sizeof(Vertex);
    draw.hasColor = draw.hasVertexNormal = false;
    draw.ranges = {{0, 6}};
    auto waterDraw = draw;
    waterDraw.diffuse.Reset();
    auto water = std::make_shared<WaterSurface>();
    water->material.deep = {.1f, .2f, .7f, 1};
    water->material.shallow = {.8f, .25f, .1f, 192};
    water->material.reflection = {1, 1, 1, 1};
    water->material.lighting = {.1f, 3, 1, 0};
    water->material.layers[0] = {1, 1, .5f, 0};
    water->material.useVertexUV = true;
    waterDraw.water = water;

    const std::uint32_t pixels[]{0xff808040, 0xff8080d0};
    D3D11_TEXTURE2D_DESC normalDesc{};
    normalDesc.Width = 2;
    normalDesc.Height = normalDesc.MipLevels = normalDesc.ArraySize = normalDesc.SampleDesc.Count = 1;
    normalDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    normalDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initial{pixels, sizeof(pixels), 0};
    ComPtr<ID3D11Texture2D> normal;
    RequireD3D(gpu.device->CreateTexture2D(&normalDesc, &initial, &normal));
    RequireD3D(gpu.device->CreateShaderResourceView(normal.Get(), nullptr, &water->normals[0]));
    // Share the same input settings used by the exterior pass. This projection places the sheet at
    // reversed depth 0.5 while allowing terrain depth to be specified independently.
    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    const D3D11_RECT scissor{0, 0, 64, 64};
    gpu.context->RSSetViewports(1, &viewport);
    gpu.context->RSSetScissorRects(1, &scissor);
    gpu.context->RSSetState(gpu.windowRaster.Get());
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    auto* constants = gpu.constants.Get();
    gpu.context->VSSetConstantBuffers(0, 1, &constants);
    gpu.context->PSSetConstantBuffers(0, 1, &constants);
    gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, ~0u);
    RenderParams params;
    params.view.m[3][3] = 512;
    const auto model = Mat4::Identity();
    params.view.m[0][0] = params.view.m[1][1] = 512;
    params.camera = {0, 0, 2, 0};
    params.viewport = {1.f / 64, 1.f / 64, 0, 1};
    params.exteriorDepth = {256, 1, 1, 0};
    params.quality.z = 1;
    params.ambient = {1, 1, 1, 0};
    params.upper = params.skyMiddle = params.lower = {.15f, .5f, .8f, 0};
    params.sunlight = {.6f, .6f, .6f, 0};
    params.lightDirection = {-.75f, 0, .65f, 0};

    // Run the same reversed-depth configuration, shader and bindings as the window renderer.
    auto render = [&](float landDepth, double time)
    {
        const float clear[4]{};
        gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
        gpu.context->ClearRenderTargetView(gpu.sceneRTV.Get(), clear);
        gpu.context->ClearDepthStencilView(gpu.depthDSV.Get(), D3D11_CLEAR_DEPTH, landDepth, 0);
        auto* color = gpu.sceneRTV.Get();
        auto* depth = gpu.CopySceneryDepth();
        Require(depth != nullptr, "water depth copy was unavailable");
        gpu.context->PSSetShaderResources(6, 1, &depth);
        gpu.context->OMSetRenderTargets(1, &color, gpu.depthDSV.Get());
        gpu.context->OMSetDepthStencilState(gpu.exteriorDepthWrite.Get(), 0);
        gpu.context->PSSetShader(gpu.waterPS.Get(), nullptr, 0);
        Require(bindings.PrepareWater(waterDraw, model, params, time), "water binding failed");
        bindings.DrawRanges(waterDraw);
        ID3D11ShaderResourceView* empty = nullptr;
        gpu.context->PSSetShaderResources(6, 1, &empty);
        gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
        return ReadExteriorColor(gpu, 16, 32);
    };
    const auto deep = render(0, 0);
    waterDraw.captureDelay = 3;
    const auto delayedWater = render(0, 3);
    Require(delayedWater.x == deep.x && delayedWater.y == deep.y && delayedWater.z == deep.z,
            "water sampled in a later capture slice used the wrong ripple phase");
    waterDraw.captureDelay = 0;
    const auto shore = render(.495f, 0);
    const auto moving = render(0, 1);
    const auto blocked = render(.6f, 0);
    Require(deep.z > deep.x && shore.x > shore.z, "underwater terrain depth did not shade the shoreline");
    Require(std::abs(deep.x - moving.x) > .02f, "animated water normal did not change reflected sunlight");
    Require(blocked.w == 0, "water overwrote foreground terrain");
    water->material.shallow.w = 8;
    const auto shortDepthRange = render(.45f, 0);
    water->material.shallow.w = 2048;
    const auto longDepthRange = render(.45f, 0);
    Require(shortDepthRange.z > longDepthRange.z && shortDepthRange.x < longDepthRange.x,
            "Water ignored its authored shoreline depth range");
    water->material.shallow.w = 192;
    water->material.lighting.z = 0;
    const auto noSun = render(0, 0);
    Require(std::max(deep.x, moving.x) > noSun.x + .01f, "Water ignored its sun specular strength");
    water->material.lighting.z = 1;
    // Replay the capture fallback through the production bindings and shader at its reduced rate.
    const auto fallbackVelocity = WaterFallbackVelocity(0);
    water->material.layers[0].z = fallbackVelocity[0];
    water->material.layers[0].w = fallbackVelocity[1];
    const auto slowCurrent = render(0, 5);
    Require(std::max({std::abs(slowCurrent.x - deep.x), std::abs(slowCurrent.y - deep.y),
                      std::abs(slowCurrent.z - deep.z)}) > .001f,
            "Slower fallback water rendered completely still");
    water->material.layers[0].z = .08f;
    water->material.layers[0].w = -.06f;
    const auto originalCurrent = render(0, 1.25);
    Require(slowCurrent.x == originalCurrent.x && slowCurrent.y == originalCurrent.y &&
                slowCurrent.z == originalCurrent.z,
            "Fallback water no longer renders at one quarter of the original current speed");
    water->material.layers[0] = {1, 1, .5f, 0};
    render(0, 0);
    auto* target = gpu.sceneRTV.Get();
    gpu.context->OMSetRenderTargets(1, &target, gpu.depthDSV.Get());
    gpu.context->OMSetDepthStencilState(gpu.exteriorDepthRead.Get(), 0);
    gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
    params.view.m[3][3] = 640;
    Require(bindings.PrepareDraw(draw, model, params, 0), "draw behind water failed");
    bindings.DrawRanges(draw);
    gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
    const auto behindWater = ReadExteriorColor(gpu, 16, 32);
    Require(behindWater.x == deep.x && behindWater.z == deep.z, "water failed to write the nearest depth");

    params.view.m[3][3] = 512;
    water->normals[0].Reset();
    params.camera.w = 0;
    const auto still = render(0, 0);
    params.camera.w = 13;
    const auto later = render(0, 13);
    Require(still.x == later.x && still.y == later.y && still.z == later.z,
            "Missing water normals introduced synthetic waves or current");

    RequireD3D(gpu.device->CreateShaderResourceView(normal.Get(), nullptr, &water->normals[0]));
    // Check consecutive frames on a steep sheet with stretched mesh UVs and sharp sunlight.
    auto slopeVertices = std::to_array(vertices);
    slopeVertices[0].z = slopeVertices[1].z = -.5f;
    slopeVertices[2].z = slopeVertices[3].z = 1.5f;
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, slopeVertices.data(), 0, 0);
    water->material.layers[0] = {512, 2, .5f, 0};
    water->material.lighting.y = 1024;
    params.camera = {0, 0, 2, 0};
    const auto filtered = render(0, 0);
    for (unsigned frame = 1; frame <= 16; ++frame)
    {
        const auto sample = render(0, frame / 60.0);
        Require(std::isfinite(sample.x) && std::isfinite(sample.y) && std::isfinite(sample.z) &&
                    std::abs(sample.x - filtered.x) < .005f && std::abs(sample.y - filtered.y) < .005f &&
                    std::abs(sample.z - filtered.z) < .005f,
                "Unresolved sloping water normals flashed across consecutive frames");
    }

    // Mirrored and collapsed UVs must still yield finite lighting on sloping geometry.
    water->material.layers[0].x = 1;
    for (bool collapsed : {false, true})
    {
        for (auto& vertex : slopeVertices)
        {
            vertex.u = collapsed ? 0 : (vertex.x < 0 ? 0x3c00 : 0);
            vertex.v = collapsed ? 0 : vertex.v;
        }
        gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, slopeVertices.data(), 0, 0);
        const auto sample = render(0, .25);
        Require(sample.w == 1 && std::isfinite(sample.x) && std::isfinite(sample.y) &&
                    std::isfinite(sample.z),
                "Mirrored or collapsed water UVs produced invalid slope lighting");
    }
    gpu.context->ClearState();
}

// Replay detailed scenery, neighboring LOD, and sky in the production exterior depth target.
void CheckExteriorLODDepth(RenderDevice& gpu, const Config& settings)
{
    gpu.context->ClearState();
    Require(gpu.Resize(64, 64, 1), "LOD render targets were unavailable");
    DrawBindings bindings(gpu, settings);
    const float vertices[][3]{{-1, -1, 0}, {-1, 1, 0}, {1, 1, 0}, {1, -1, 0}};
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    auto quad = MakeDraw(*gpu.device.Get());
    quad.vertices = MakeBuffer(*gpu.device.Get(), sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
    quad.indices = MakeBuffer(*gpu.device.Get(), sizeof(indices), D3D11_BIND_INDEX_BUFFER);
    gpu.context->UpdateSubresource(quad.vertices.Get(), 0, nullptr, vertices, 0, 0);
    gpu.context->UpdateSubresource(quad.indices.Get(), 0, nullptr, indices, 0, 0);
    quad.hasColor = quad.hasUV = quad.hasVertexNormal = false;
    quad.stride = sizeof(vertices[0]);
    quad.ranges = {{0, 6}};

    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    const D3D11_RECT scissor{8, 8, 56, 56};
    gpu.context->RSSetViewports(1, &viewport);
    gpu.context->RSSetScissorRects(1, &scissor);
    gpu.context->RSSetState(gpu.windowRaster.Get());
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    auto* constants = gpu.constants.Get();
    gpu.context->VSSetConstantBuffers(0, 1, &constants);
    gpu.context->PSSetConstantBuffers(0, 1, &constants);
    gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, ~0u);
    RenderParams params;
    params.view.m[3][2] = 1;
    params.view.m[3][3] = 0;
    params.viewport = {1.f / 64, 1.f / 64, 0, 0};
    params.exteriorDepth = {15, 1, 1, 0};

    const auto render = [&](bool resolveLOD, float worldScale, float shift, float lodOffset,
                            float lodRight = 1.f)
    {
        auto* color = gpu.sceneRTV.Get();
        const float clear[4]{};
        gpu.context->ClearRenderTargetView(color, clear);
        gpu.context->ClearDepthStencilView(gpu.depthDSV.Get(), D3D11_CLEAR_DEPTH, 0, 0);
        gpu.context->OMSetRenderTargets(1, &color, gpu.depthDSV.Get());
        gpu.context->OMSetDepthStencilState(gpu.exteriorDepthWrite.Get(), 0);
        gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
        params.view.m[0][2] = shift;
        params.quality.z = 1 / worldScale;
        const float distance = 18000 * worldScale;
        auto model = Mat4::Identity();
        model.m[0][0] = distance / 2;
        model.m[0][3] = -distance / 2;
        model.m[1][1] = model.m[2][3] = distance;
        params.ambient = {1, 0, 0, 0};
        Require(bindings.PrepareDraw(quad, model, params, 0), "detailed surface binding failed");
        bindings.DrawRanges(quad);

        auto* detail = gpu.CopySceneryDepth();
        Require(detail != nullptr, "LOD reference depth was unavailable");
        gpu.context->OMSetRenderTargets(1, &color, gpu.depthDSV.Get());
        gpu.context->OMSetDepthStencilState(gpu.exteriorDepthWrite.Get(), 0);
        gpu.context->PSSetShader(resolveLOD ? gpu.lodScenePS.Get() : gpu.scenePS.Get(), nullptr, 0);
        gpu.context->PSSetShaderResources(6, 1, &detail);
        model.m[0][0] = distance * .5f * (lodRight + 1);
        model.m[0][3] = distance * .5f * (lodRight - 1);
        model.m[2][0] = 4 * worldScale;
        model.m[2][3] += lodOffset * worldScale;
        params.ambient = {0, 1, 0, 0};
        Require(bindings.PrepareDraw(quad, model, params, 0), "LOD surface binding failed");
        bindings.DrawRanges(quad);
        ID3D11ShaderResourceView* empty = nullptr;
        gpu.context->PSSetShaderResources(6, 1, &empty);
        params.upper = params.skyMiddle = params.lower = {0, 0, 1, 0};
        Require(bindings.Upload(params), "sky constants were unavailable");
        gpu.DrawExteriorSky();
        gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
    };
    render(false, 1, 0, 1);
    Require(ReadExteriorColor(gpu, 12, 32).y > .4f && ReadExteriorColor(gpu, 29, 32).x > .4f,
            "the old intersection between the detailed surface and LOD was not reproduced");
    for (const float scale : {.5f, 1.f, 2.f})
    {
        for (const float shift : {-.02f, 0.f, .02f})
        {
            render(true, scale, shift, 1);
            Require(ReadExteriorColor(gpu, 12, 32).x > .4f && ReadExteriorColor(gpu, 29, 32).x > .4f,
                    "overlapping LOD cut through the detailed surface");
            Require(ReadExteriorColor(gpu, 48, 32).y > .4f && ReadExteriorColor(gpu, 4, 32).w == 0,
                    "the LOD resolve left a gap in uncovered scenery or escaped the window scissor");
        }
        render(true, scale, 0, -20);
        Require(ReadExteriorColor(gpu, 12, 32).y > .4f, "genuinely nearer scenery failed the LOD depth test");
    }
    render(true, 1, 0, 1, .25f);
    Require(ReadExteriorColor(gpu, 12, 32).x > .4f && ReadExteriorColor(gpu, 36, 32).y > .4f &&
                ReadExteriorColor(gpu, 48, 32).z > .9f && ReadExteriorColor(gpu, 4, 32).w == 0,
            "sky missed a gap, overwrote solid scenery, or escaped the window scissor");
    gpu.context->ClearState();
}

// Render neighboring glass as scenery even when its aperture is absent from the room's cache.
void CheckExteriorWindowMaterials(RenderDevice& gpu, const Config& settings)
{
    gpu.context->ClearState();
    Require(gpu.Resize(64, 64, 1), "exterior window targets were unavailable");
    Config windowSettings = settings;
    ApertureProfile profile;
    profile.size = 16;
    const auto manualAperture = static_cast<unsigned>(windowSettings.apertures.size());
    windowSettings.apertures.push_back(profile);
    profile.glassOnly = true;
    const auto glassOnlyAperture = static_cast<unsigned>(windowSettings.apertures.size());
    windowSettings.apertures.push_back(profile);
    DrawBindings bindings(gpu, windowSettings);
    const float vertices[][3]{{-1, -1, .5f}, {-1, 1, .5f}, {1, 1, .5f}, {1, -1, .5f}};
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    auto window = MakeDraw(*gpu.device.Get());
    window.vertices = MakeBuffer(*gpu.device.Get(), sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
    window.indices = MakeBuffer(*gpu.device.Get(), sizeof(indices), D3D11_BIND_INDEX_BUFFER);
    gpu.context->UpdateSubresource(window.vertices.Get(), 0, nullptr, vertices, 0, 0);
    gpu.context->UpdateSubresource(window.indices.Get(), 0, nullptr, indices, 0, 0);
    window.hasColor = window.hasVertexNormal = false;
    window.stride = sizeof(vertices[0]);
    window.uvOffset = 0;
    window.ranges = {{0, 6}};
    window.windowCandidate = true;

    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    gpu.context->RSSetViewports(1, &viewport);
    gpu.context->RSSetState(gpu.raster.Get());
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    auto* constants = gpu.constants.Get();
    gpu.context->VSSetConstantBuffers(0, 1, &constants);
    gpu.context->PSSetConstantBuffers(0, 1, &constants);
    gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, ~0u);
    RenderParams params;
    params.view = Mat4::Identity();
    params.ambient = {1, 1, 1, 0};
    params.exteriorDepth = {.5f, 1, 1, 0};

    // Compare submitted pixels with ordinary scenery using the production bindings and scene shader.
    const auto render = [&]
    {
        auto* target = gpu.sceneRTV.Get();
        const float clear[4]{};
        gpu.context->ClearRenderTargetView(target, clear);
        gpu.context->OMSetRenderTargets(1, &target, nullptr);
        gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
        gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
        Require(bindings.PrepareDraw(window, window.world, params, 0),
                "an exterior window was dropped because its room aperture was unavailable");
        bindings.DrawRanges(window);
        gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
        return ReadExteriorColor(gpu, 32, 32);
    };
    const auto reference = render();
    Require(reference.w == 1 && reference.x > .1f, "the reference window did not cover the sky");
    struct ApertureCase
    {
        bool automatic;
        unsigned profile;
    };
    for (const auto& aperture : {ApertureCase{true, UINT_MAX}, ApertureCase{false, manualAperture},
                                 ApertureCase{false, glassOnlyAperture}})
    {
        window.autoAperture = aperture.automatic;
        window.aperture = aperture.profile;
        for (const bool cached : {false, true, false})
        {
            if (cached)
            {
                WaitForAperture(gpu, bindings, {window}, window);
                Require(bindings.PrepareDraw(window, window.world, params, 0, DrawCoverage::Aperture),
                        "the room aperture fixture did not bind its coverage resources");
            }
            else
            {
                bindings.ClearApertures();
            }
            const auto actual = render();
            Require(actual.x == reference.x && actual.y == reference.y && actual.z == reference.z &&
                        actual.w == reference.w,
                    "exterior glass appearance depended on the interior aperture cache");
            ComPtr<ID3D11ShaderResourceView> mask, category;
            gpu.context->PSGetShaderResources(3, 1, &mask);
            gpu.context->PSGetShaderResources(19, 1, &category);
            Require(!mask && !category && ReadConstants(gpu).material.z == 0,
                    "room aperture resources leaked into exterior window rendering");
        }
    }
    gpu.context->ClearState();
}

// Preserve wind-driven opaque texels and real cutouts while ordinary vertex opacity stays active.
void CheckWindOpacity(RenderDevice& gpu, const Config& settings)
{
    gpu.context->ClearState();
    Require(gpu.Resize(64, 64, 1), "alpha test render target was unavailable");
    DrawBindings bindings(gpu, settings);
    struct Vertex
    {
        float x, y, z;
        std::uint16_t u, v;
        std::uint32_t color;
    };
    constexpr std::uint32_t windColor = 0x20ffffff;
    const Vertex vertices[]{{-1, -1, .5f, 0, 0x3c00, windColor},
                            {-1, 1, .5f, 0, 0, windColor},
                            {1, 1, .5f, 0x3c00, 0, windColor},
                            {1, -1, .5f, 0x3c00, 0x3c00, windColor}};
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3};
    auto draw = MakeDraw(*gpu.device.Get());
    draw.vertices = MakeBuffer(*gpu.device.Get(), sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
    draw.indices = MakeBuffer(*gpu.device.Get(), sizeof(indices), D3D11_BIND_INDEX_BUFFER);
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, vertices, 0, 0);
    gpu.context->UpdateSubresource(draw.indices.Get(), 0, nullptr, indices, 0, 0);
    draw.stride = sizeof(Vertex);
    draw.hasVertexNormal = false;
    draw.ranges = {{0, 6}};
    draw.surface = {.5f, 4, 1, 0};
    std::vector<std::uint32_t> texels(64 * 64, 0xffffffff);
    for (unsigned row = 0; row < 64; ++row)
    {
        std::fill_n(texels.begin() + row * 64 + 32, 32, 0x00ffffff);
    }
    ComPtr<ID3D11Resource> surface;
    draw.diffuse->GetResource(&surface);
    gpu.context->UpdateSubresource(surface.Get(), 0, nullptr, texels.data(), 64 * sizeof(texels[0]), 0);

    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    gpu.context->RSSetViewports(1, &viewport);
    gpu.context->RSSetState(gpu.raster.Get());
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    auto* constants = gpu.constants.Get();
    gpu.context->VSSetConstantBuffers(0, 1, &constants);
    gpu.context->PSSetConstantBuffers(0, 1, &constants);
    gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
    gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
    RenderParams params;
    params.exteriorDepth.z = 1;
    params.ambient = {1, 1, 1, 0};
    const auto render = [&](bool lighting, bool wind, bool objectLOD)
    {
        const float clear[4]{};
        auto* color = gpu.sceneRTV.Get();
        gpu.context->ClearRenderTargetView(color, clear);
        gpu.context->OMSetRenderTargets(1, &color, nullptr);
        draw.detail.w = IgnoreVertexOpacity(lighting, wind, objectLOD) ? 1.f : 0.f;
        Require(bindings.PrepareDraw(draw, draw.world, params, 0), "cutout surface binding failed");
        bindings.DrawRanges(draw);
        gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
        return std::pair{ReadExteriorColor(gpu, 16, 32), ReadExteriorColor(gpu, 48, 32)};
    };
    Require(render(true, false, false).first.w == 0, "standard material lost per-vertex opacity");
    Require(render(false, false, true).first.w == 0, "effect material lost per-vertex opacity");
    for (bool wind : {true, false})
    {
        const auto [solid, hole] = render(true, wind, !wind);
        Require(solid.w > .99f && hole.w == 0,
                "wind or LOD vertex data clipped a solid texel or filled an authored cutout");
    }
    gpu.context->ClearState();
}

// Render opposing fabric layers and terrain faces through the production rasterizer and depth path.
void CheckThinSurfaceSidedness(RenderDevice& gpu, const Config& settings)
{
    gpu.context->ClearState();
    Require(gpu.Resize(64, 64, 1), "fabric render target was unavailable");
    DrawBindings bindings(gpu, settings);
    struct Vertex
    {
        float x, y, z;
        std::uint32_t color;
    };
    constexpr std::uint32_t frontColor = 0xff0000ff, backColor = 0xff00ff00;
    const Vertex vertices[]{{-1, -1, 0, frontColor},  {-1, 1, 0, frontColor},    {1, 1, 0, frontColor},
                            {1, -1, 0, frontColor},   {-1, -1, .01f, backColor}, {-1, 1, .01f, backColor},
                            {1, 1, -.01f, backColor}, {1, -1, -.01f, backColor}};
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6};
    auto draw = MakeDraw(*gpu.device.Get());
    draw.vertices = MakeBuffer(*gpu.device.Get(), sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
    draw.indices = MakeBuffer(*gpu.device.Get(), sizeof(indices), D3D11_BIND_INDEX_BUFFER);
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, vertices, 0, 0);
    gpu.context->UpdateSubresource(draw.indices.Get(), 0, nullptr, indices, 0, 0);
    draw.stride = sizeof(Vertex);
    draw.colorOffset = offsetof(Vertex, color);
    draw.hasUV = draw.hasVertexNormal = false;
    draw.ranges = {{0, 12}};

    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    const D3D11_RECT scissor{0, 0, 64, 64};
    gpu.context->RSSetViewports(1, &viewport);
    gpu.context->RSSetScissorRects(1, &scissor);
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    auto* constants = gpu.constants.Get();
    gpu.context->VSSetConstantBuffers(0, 1, &constants);
    gpu.context->PSSetConstantBuffers(0, 1, &constants);
    gpu.context->OMSetBlendState(gpu.opaque.Get(), nullptr, ~0u);
    gpu.context->OMSetDepthStencilState(gpu.exteriorDepthWrite.Get(), 0);
    gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);

    RenderParams params;
    params.exteriorDepth = {15, 1, 1, 0};
    params.ambient = {1, 1, 1, 0};
    params.view.m[1][1] = -256;
    params.view.m[3][3] = 256;
    // Preserve the native camera's right-handed basis while testing reversed-Z perspective.
    const auto render = [&](bool wind, bool cutout, bool twoSided, float cameraDirection, float shift,
                            bool landscape = false, bool distant = false)
    {
        const float clear[4]{};
        auto* color = gpu.sceneRTV.Get();
        gpu.context->ClearRenderTargetView(color, clear);
        gpu.context->ClearDepthStencilView(gpu.depthDSV.Get(), D3D11_CLEAR_DEPTH, 0, 0);
        gpu.context->OMSetRenderTargets(1, &color, gpu.depthDSV.Get());
        draw.surface.x = cutout ? .5f : -1.f;
        draw.surface.y = 6;
        draw.landscape = landscape;
        draw.distant = distant;
        draw.cullExteriorBackFaces =
            CullSceneryBackFaces(true, wind, draw.surface.x >= 0, twoSided, draw.landscape);
        gpu.context->RSSetState(gpu.SceneryRasterizer(draw));
        params.view.m[0][0] = 256 * cameraDirection;
        params.view.m[0][3] = shift;
        params.view.m[3][2] = cameraDirection;
        Require(bindings.PrepareDraw(draw, draw.world, params, 0), "fabric surface binding failed");
        bindings.DrawRanges(draw);
        gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
        return std::pair{ReadExteriorColor(gpu, 16, 32), ReadExteriorColor(gpu, 48, 32)};
    };
    const auto [oldLeft, oldRight] = render(false, false, false, 1, 0);
    Require(oldLeft.x > .4f && oldRight.y > .4f,
            "the opposite layer did not cut across the reference fabric");
    for (const bool wind : {true, false})
    {
        for (const float shift : {-16.f, 0.f, 16.f})
        {
            const auto [frontLeft, frontRight] = render(wind, !wind, false, 1, shift);
            const auto [backLeft, backRight] = render(wind, !wind, false, -1, shift);
            Require(frontLeft.x > .4f && frontRight.x > .4f && backLeft.y > .4f && backRight.y > .4f,
                    "a single-sided wind or static cutout material showed its opposing layer");
        }
        const auto [twoSidedLeft, twoSidedRight] = render(wind, !wind, true, 1, 0);
        Require(twoSidedLeft.x > .4f && twoSidedRight.y > .4f,
                "an authored two-sided wind or static cutout material was culled");
    }
    // The closer reverse-wound terrain layer reproduced the mountain's smooth enclosing sheet.
    // Both loaded landscape and terrain LOD must keep the authored face as the camera moves.
    for (const bool distant : {false, true})
    {
        for (const float shift : {-16.f, 0.f, 16.f})
        {
            const auto [frontLeft, frontRight] = render(false, false, false, 1, shift, true, distant);
            const auto [backLeft, backRight] = render(false, false, false, -1, shift, true, distant);
            Require(frontLeft.x > .4f && frontRight.x > .4f && backLeft.y > .4f && backRight.y > .4f,
                    "terrain back faces covered the authored mountain surface");
        }
        const auto [twoSidedLeft, twoSidedRight] = render(false, false, true, 1, 0, true, distant);
        Require(twoSidedLeft.x > .4f && twoSidedRight.y > .4f,
                "explicitly two-sided landscape lost its authored back face");
    }
    gpu.context->ClearState();
}

// Render a pose with the same palette upload and vertex shader used for skinned scenery.
void CheckSkinnedRendering(RenderDevice& gpu, const Config& settings)
{
    gpu.context->ClearState();
    Require(gpu.Resize(64, 64, 1), "skin render target was unavailable");
    DrawBindings bindings(gpu, settings);
    struct Vertex
    {
        float x, y, z;
        std::uint16_t weights[4];
        std::uint8_t indices[4];
    };
    const Vertex vertices[]{{-.8f, -.3f, .5f, {0x3c00}, {0}},
                            {-.8f, .3f, .5f, {0x3c00}, {0}},
                            {-.2f, 0, .5f, {0x3800, 0x3800}, {0, 1}}};
    const std::uint16_t indices[]{0, 1, 2};
    auto draw = MakeDraw(*gpu.device.Get());
    draw.vertices = MakeBuffer(*gpu.device.Get(), sizeof(vertices), D3D11_BIND_VERTEX_BUFFER);
    gpu.context->UpdateSubresource(draw.vertices.Get(), 0, nullptr, vertices, 0, 0);
    gpu.context->UpdateSubresource(draw.indices.Get(), 0, nullptr, indices, 0, 0);
    draw.descriptor = 3;
    draw.stride = sizeof(Vertex);
    draw.hasUV = draw.hasVertexNormal = draw.hasColor = false;
    draw.skinOffset = offsetof(Vertex, weights);

    auto wing = std::make_shared<TransformTrack>();
    wing->cycle = 2;
    wing->end = 1;
    wing->samples = {{{0, 0, 0}}, {{1.5f, 0, 0}}};
    ObjectMotion motion;
    motion.nodes = {{Mat4::Identity()}, {Mat4::Identity(), wing, 0}};
    motion.bones = {{Mat4::Identity(), 0, {-.8f, 0, .5f}, .3f}, {Mat4::Identity(), 1, {-.2f, 0, .5f}, .1f}};
    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    const D3D11_RECT scissor{0, 0, 64, 64};
    gpu.context->RSSetViewports(1, &viewport);
    gpu.context->RSSetScissorRects(1, &scissor);
    gpu.context->RSSetState(gpu.windowRaster.Get());
    gpu.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    auto* constants = gpu.constants.Get();
    gpu.context->VSSetConstantBuffers(0, 1, &constants);
    gpu.context->PSSetConstantBuffers(0, 1, &constants);
    gpu.context->OMSetDepthStencilState(gpu.depthOff.Get(), 0);
    gpu.context->PSSetShader(gpu.scenePS.Get(), nullptr, 0);
    RenderParams params;
    params.exteriorDepth.z = 1;
    params.ambient = {1, 1, 1, 0};
    params.viewport = {1.f / 64, 1.f / 64, 0, 0};
    params.camera = {0, 0, 2, 0};
    const auto render = [&](double elapsed)
    {
        std::array<Mat4, 2> transforms, palette;
        EvaluateMotion(motion, Mat4::Identity(), {}, elapsed, transforms);
        EvaluateSkin(motion, palette, transforms);
        const auto [center, radius] = SkinBounds(motion, transforms);
        const auto movedTip = Transform(palette[1], {-.2f, 0, .5f});
        Require(Distance2(center, movedTip) <= radius * radius, "animated wing escaped its culling bounds");
        auto* target = gpu.sceneRTV.Get();
        const float clear[4]{};
        gpu.context->ClearRenderTargetView(target, clear);
        gpu.context->OMSetRenderTargets(1, &target, nullptr);
        Require(bindings.PrepareDraw(draw, Mat4::Identity(), params, elapsed, DrawCoverage::Material, palette),
                "skin binding failed");
        bindings.DrawRanges(draw);
        gpu.context->OMSetRenderTargets(0, nullptr, nullptr);
        return ReadExteriorColor(gpu, 42, 32);
    };
    Require(render(0).w == 0 && render(1).w > .9f,
            "weighted bone playback did not move the wing into the window view");
    gpu.context->ClearState();
}
// Verify that isolated rendering restores the host context.
void CheckContextRestoration(RenderDevice& gpu, const Config& settings)
{
    RenderDevice compositor;
    Require(compositor.Initialize(gpu.device.Get(), settings, true), "deferred window context unavailable");
    Require(gpu.Resize(64, 48, 1), "could not allocate the test color target");
    auto* hostBuffer = gpu.constants.Get();
    gpu.immediate->OMSetBlendState(gpu.blend.Get(), nullptr, 0xffffffff);
    gpu.immediate->VSSetConstantBuffers(0, 1, &hostBuffer);
    gpu.immediate->VSSetShader(gpu.skinnedVS.Get(), nullptr, 0);

    DrawBindings bindings(compositor, settings);
    Require(bindings.Upload(RenderParams{}), "could not record a dynamic draw constant upload");
    auto* windowBuffer = compositor.constants.Get();
    compositor.context->VSSetConstantBuffers(0, 1, &windowBuffer);
    compositor.context->VSSetShader(compositor.vertex.Get(), nullptr, 0);
    compositor.context->OMSetBlendState(compositor.opaque.Get(), nullptr, 0xffffffff);
    const float color[]{.25f, .5f, 1, 1};
    compositor.context->ClearRenderTargetView(gpu.sceneRTV.Get(), color);
    Require(compositor.Submit(), "window commands were not submitted");

    ComPtr<ID3D11BlendState> restored;
    ComPtr<ID3D11VertexShader> shader;
    ComPtr<ID3D11Buffer> buffer;
    gpu.immediate->OMGetBlendState(&restored, nullptr, nullptr);
    gpu.immediate->VSGetShader(&shader, nullptr, nullptr);
    gpu.immediate->VSGetConstantBuffers(0, 1, &buffer);
    Require(restored == gpu.blend && shader == gpu.skinnedVS && buffer == gpu.constants,
            "executing window commands changed the host pipeline");
    const auto pixel = ReadExteriorColor(gpu, 24, 24);
    Require(pixel.z == 1 && pixel.x == .25f && pixel.y == .5f, "recorded rendering did not reach the GPU");
    gpu.context->ClearState();
}
// Check that GPU objects follow edits even when the game's color size stays the same.
void CheckLiveRenderResources(RenderDevice& gpu, const Config& settings)
{
    Require(gpu.Resize(64, 48, 1) && gpu.sceneWidth == 64 && gpu.sceneHeight == 48,
            "native sample mode did not use the color allocation size");
    Require(gpu.Resize(64, 48, 2) && gpu.sceneWidth == 128 && gpu.sceneHeight == 96,
            "sample mode edit did not resize the existing exterior targets");
    Require(gpu.Resize(64, 48, 1) && gpu.sceneWidth == 64 && gpu.sceneHeight == 48,
            "returning to native mode did not resize the targets again");

    const auto previousApertureSampler = gpu.apertureSamplers.front();
    Require(gpu.SetAnisotropy(4), "could not update material filtering");
    for (const auto& sampler : gpu.samplers)
    {
        D3D11_SAMPLER_DESC desc{};
        sampler->GetDesc(&desc);
        Require(desc.MaxAnisotropy == 4, "a material sampler did not receive the filtering change");
    }
    Require(previousApertureSampler == gpu.apertureSamplers.front(),
            "material filtering changed aperture sampling");
    Require(gpu.SetAnisotropy(settings.anisotropy), "could not restore material filtering");
}

// Exercise shadow scheduling across retained captures and live portal calibration.
void CheckShadows(RenderDevice& gpu, const Config& settings)
{
    ShadowPass shadows;
    Require(shadows.Initialize(gpu.device.Get()), "shadow resource initialization failed");
    DrawBindings bindings(gpu, settings);
    auto packet = std::make_shared<Frame>();
    packet->cell = 1;
    packet->exterior = std::make_shared<Snapshot>();
    RenderParams params{};
    params.view = Mat4::Identity();
    params.lightDirection = {0, 0, -1, 0};
    const D3D11_VIEWPORT viewport{0, 0, 64, 64, 0, 1};
    Require(shadows.Render(packet, gpu, bindings, params, viewport, 0), "shadow update failed");
    Require(params.shadow.x == 1 && params.shadowBlend == 1,
            "first completed generation was not published without interpolation");
    Require(params.view.m[0][0] == 1 && params.view.m[2][3] == 0,
            "shadow rendering changed the presentation camera");
    ComPtr<ID3D11ShaderResourceView> published;
    gpu.context->PSGetShaderResources(12, 1, &published);
    Require(published != nullptr, "completed shadow map was not exposed to the color pass");
    auto calibrated = std::make_shared<Frame>(*packet);
    calibrated->portal.m[0][3] = 500;
    calibrated->interiorScale = 2;
    const auto beforeCalibration = params.shadowView;
    Require(shadows.Render(calibrated, gpu, bindings, params, viewport, 0),
            "portal edit shadow update failed");
    Require(params.shadow.x == 1 && params.shadowBlend == 1 &&
                std::memcmp(&beforeCalibration, &params.shadowView, sizeof(Mat4)) != 0,
            "a live portal edit reused shadows from the old transform");
    packet->cell = 2;
    Require(shadows.Render(packet, gpu, bindings, params, viewport, 0), "scene switch failed");
    Require(params.shadow.x == 1 && params.shadowBlend == 1,
            "scene switch interpolated against another cell's shadows");
    gpu.context->ClearState();
}
// Create a positioned window mesh for mapping fixtures.
Draw MakeWindow(ID3D11Device& device, Vec3 center, unsigned owner, bool exterior = false)
{
    auto draw = MakeDraw(device);
    const Vec3 positions[]{{-50, 0, -100}, {50, 0, -100}, {50, 0, 100}, {-50, 0, 100}};
    const std::uint16_t indices[]{0, exterior ? 2u : 1u, exterior ? 1u : 2u,
                                  0, exterior ? 3u : 2u, exterior ? 2u : 3u};
    D3D11_BUFFER_DESC vd{};
    vd.ByteWidth = sizeof(positions);
    vd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data{positions, 0, 0};
    draw.vertices.Reset();
    RequireD3D(device.CreateBuffer(&vd, &data, &draw.vertices));
    vd.ByteWidth = sizeof(indices);
    vd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    data.pSysMem = indices;
    draw.indices.Reset();
    RequireD3D(device.CreateBuffer(&vd, &data, &draw.indices));
    draw.stride = sizeof(Vec3);
    draw.hasUV = draw.hasColor = draw.hasVertexNormal = false;
    draw.world.m[0][3] = center.x;
    draw.world.m[1][3] = center.y;
    draw.world.m[2][3] = center.z;
    draw.owner = owner;
    draw.center = center;
    draw.radius = 112;
    draw.ranges = {{0, 6}};
    draw.count = 6;
    draw.aperture = 0;
    draw.windowCandidate = true;
    return draw;
}

// Match the same window and reveal when their visual draws cannot fit the scenery budget.
void CheckBudgetIndependentWindowPlacement(RenderDevice& gpu)
{
    Config settings;
    settings.autoApertures = 0;
    ApertureProfile profile;
    profile.glassOnly = true;
    settings.apertures.push_back(profile);
    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings);
    Frame frame;
    frame.cell = 1;
    frame.host = 10;
    frame.panes = {MakeWindow(*gpu.device.Get(), {0, 0, 200}, 30)};

    auto window = MakeWindow(*gpu.device.Get(), {500, 100, 200}, frame.host, true);
    auto wall = MakeWindow(*gpu.device.Get(), {500, 60, 200}, frame.host, true);
    wall.windowCandidate = false;
    wall.structure = true;
    auto trim = MakeWindow(*gpu.device.Get(), {500, 124, 200}, 20, true);
    trim.windowCandidate = false;
    trim.facadeDetail = true;
    auto automatic = MakeWindow(*gpu.device.Get(), {1500, 100, 200}, 40, true);
    automatic.autoAperture = automatic.hasUV = true;
    automatic.normal = automatic.diffuse;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = desc.Height = 1024;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> texture;
    RequireD3D(gpu.device->CreateTexture2D(&desc, nullptr, &texture));
    RequireD3D(gpu.device->CreateShaderResourceView(texture.Get(), nullptr, window.diffuse.ReleaseAndGetAddressOf()));
    trim.diffuse = automatic.diffuse = window.diffuse;

    Snapshot candidates;
    candidates.shells = {{frame.host, window.center, 200}, {automatic.owner, automatic.center, 200}};
    candidates.doors.push_back({.host = frame.host});
    candidates.geometry = {window, automatic, wall, trim};
    // Use the production budget and asynchronous mapper for each copy of the same captured scene.
    const auto capture = [&](unsigned budgetMiB)
    {
        auto budget = settings;
        budget.maxRetainedMiB = budgetMiB;
        auto snapshot = std::make_shared<Snapshot>(candidates);
        RetainWithinBudget(*snapshot, budget);
        return snapshot;
    };
    // Advance the actual GPU readback until a complete room placement can be published.
    const auto readPlacement = [&](const std::shared_ptr<const Snapshot>& snapshot) -> MappedWindow
    {
        frame.exterior = snapshot;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline)
        {
            const auto& windows = mapping.Update(frame, gpu, bindings);
            if (!windows.empty())
            {
                Require(windows.size() == 1 && !windows.front().inferred,
                        "budgeted placement lost its measured window correspondence");
                return windows.front();
            }
            gpu.context->Flush();
            std::this_thread::yield();
        }
        throw std::runtime_error("budgeted placement never published a window");
    };

    const auto low = capture(1);
    Require(low->geometry.size() == 1 && low->geometry.front().structure &&
                low->PlacementGeometry().size() == 3 && low->incompletePlacementOwners.contains(automatic.owner),
            "placement did not retain the manual glazing and trim independently of their scenery materials");
    Require(low->retainedBytes == 3 * (4 * sizeof(Vec3) + 6 * sizeof(std::uint16_t)) + 64 * 64 * 4,
            "placement-only buffers were double-counted or unused scenery materials were charged");
    const auto high = capture(16);
    Require(high->geometry.size() == candidates.geometry.size() && high->PlacementGeometry().size() == 4 &&
                high->incompletePlacementOwners.empty() &&
                std::ranges::any_of(high->PlacementGeometry(), [&](const Draw& draw)
                { return draw.owner == automatic.owner && draw.diffuse == automatic.diffuse && draw.normal == automatic.normal; }),
            "available automatic placement inputs or full-detail scenery were dropped");

    const auto compact = readPlacement(low);
    const auto full = readPlacement(high);
    Require(std::memcmp(&compact.portal, &full.portal, sizeof(Mat4)) == 0 &&
                compact.exteriorClearance == full.exteriorClearance,
            "the scenery budget changed the window transform or the reveal clipping plane");
    frame.exterior = low;
    frame.host = automatic.owner;
    Require(mapping.Update(frame, gpu, bindings).empty(),
            "an incomplete captured facade published a guessed exterior view");
}

// Verify separate window trim moves the rendered portal without using a distant static as a facade.
void CheckAttachedFacadeReadback(RenderDevice& gpu)
{
    Config settings;
    settings.autoApertures = 0;
    ApertureProfile glass;
    glass.glassOnly = true;
    settings.apertures.push_back(glass);
    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings);
    Frame frame;
    frame.cell = 1;
    frame.host = 10;
    auto snapshot = std::make_shared<Snapshot>();
    frame.exterior = snapshot;
    auto& draws = snapshot->geometry;
    draws = {MakeWindow(*gpu.device.Get(), {500, 100, 200}, 10, true),
             MakeWindow(*gpu.device.Get(), {500, 124, 200}, 20, true),
             MakeWindow(*gpu.device.Get(), {500, 220, 200}, 21, true)};
    for (auto& detail : std::span(draws).subspan(1))
    {
        detail.windowCandidate = false;
        detail.facadeDetail = true;
    }
    frame.panes = {MakeWindow(*gpu.device.Get(), {0, 0, 200}, 30)};

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mapping.Update(frame, gpu, bindings).empty() && std::chrono::steady_clock::now() < deadline)
    {
        gpu.context->Flush();
        std::this_thread::yield();
    }
    const auto& windows = mapping.Update(frame, gpu, bindings);
    Require(windows.size() == 1 && !windows[0].inferred, "attached geometry stole the measured opening");
    const auto& window = windows.front();
    Require(Distance2(Transform(window.portal, {500, 124, 200}), frame.panes.front().center) < .01f,
            "the retained trim did not move the view to the front of the window");
    const auto clip = WindowExteriorClipPlane(window.portal, window.pane.center, window.roomNormal,
                                              window.exteriorClearance);
    const auto distance = [&](Vec3 exterior)
    {
        const auto point = Transform(window.portal, exterior);
        return WindowDot({clip[0], clip[1], clip[2]}, point) + clip[3];
    };
    Require(distance({500, 124, 200}) < 0 && distance({500, 220, 200}) > 0,
            "the cut must remove attached trim and let the scene beyond it render");
}

// Ensure view-only refreshes skip JSON serialization while changed placement inputs still update it.
void CheckMappingDiagnosticReuse(RenderDevice& gpu)
{
    Config settings;
    settings.autoApertures = 0;
    settings.mappingDiagnostics = true;
    const auto directory = std::filesystem::current_path() /
                           ("mapping-diagnostics-" +
                            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directory(directory);
    settings.mappingLogDirectory = directory;
    ApertureProfile profile;
    profile.texture = "textures/test/window.dds";
    profile.glassOnly = true;
    settings.apertures.push_back(profile);
    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings);
    Frame frame;
    frame.cell = 1;
    frame.host = 10;
    auto snapshot = std::make_shared<Snapshot>();
    frame.exterior = snapshot;
    snapshot->geometry = {MakeWindow(*gpu.device.Get(), {1000, 100, 200}, 10, true)};
    frame.panes = {MakeWindow(*gpu.device.Get(), {800, 120, 220}, 20)};
    for (auto* draw : {&frame.panes.front(), &snapshot->geometry.front()})
    {
        draw->texture = profile.texture;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mapping.Update(frame, gpu, bindings).empty() && std::chrono::steady_clock::now() < deadline)
    {
        gpu.context->Flush();
        std::this_thread::yield();
    }
    Require(mapping.DiagnosticSnapshotCount() == 1,
            "initial placement did not schedule exactly one diagnostic snapshot");
    const auto& initialWindows = mapping.Update(frame, gpu, bindings);
    Require(initialWindows.size() == 1, "the initial diagnostic did not accompany a mapped pane");
    const auto revealId = initialWindows.front().revealId;
    for (unsigned scan = 0; scan < 5; ++scan)
    {
        frame.panes.front().diffuse = RetainTextureView(frame.panes.front().diffuse.Get());
        const auto& refreshed = mapping.Update(frame, gpu, bindings);
        Require(refreshed.size() == 1 && refreshed.front().revealId == revealId,
                "pane resource refresh lost the completed mapping or restarted the reveal");
    }
    Require(mapping.DiagnosticSnapshotCount() == 1, "view-only rediscovery scheduled mapping JSON again");
    mapping.RequestDiagnostics();
    mapping.Update(frame, gpu, bindings);
    Require(mapping.DiagnosticSnapshotCount() == 2,
            "explicit diagnostic request did not refresh its snapshot");
    frame.portal.m[0][3] += 1;
    Require(mapping.Update(frame, gpu, bindings).empty(), "changed portal kept obsolete placement");
    const auto refreshDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mapping.Update(frame, gpu, bindings).empty() && std::chrono::steady_clock::now() < refreshDeadline)
    {
        std::this_thread::yield();
    }
    Require(mapping.DiagnosticSnapshotCount() == 3, "changed placement inputs kept obsolete diagnostics");
    const auto& remapped = mapping.Update(frame, gpu, bindings);
    Require(remapped.size() == 1 && remapped.front().revealId == revealId,
            "a portal-only update restarted the reveal for unchanged window geometry");
    const auto output = directory / "Windowsill-mapping-00000001.json";
    // Drain queued writes through the same worker before removing this fixture's files.
    auto drain = ProcessLifetime<AsyncFileWriter>().Submit(output, "fixture complete");
    Require(drain.wait_for(std::chrono::seconds(5)) == std::future_status::ready && drain.get(),
            "mapping diagnostic worker failed to drain");
    std::filesystem::remove(output);
    std::filesystem::remove(directory);
}
// Exercise asynchronous geometry readback and correspondence refresh.
void CheckWindowMapping(RenderDevice& gpu)
{
    Config settings;
    settings.autoApertures = 0;
    ApertureProfile glass;
    glass.texture = "textures/test/window.dds";
    glass.glassOnly = true;
    settings.apertures.push_back(glass);
    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings);
    Frame frame;
    frame.cell = 1;
    frame.host = 10;
    auto snapshot = std::make_shared<Snapshot>();
    frame.exterior = snapshot;
    snapshot->geometry = {MakeWindow(*gpu.device.Get(), {1000, 100, 200}, 10, true),
                          MakeWindow(*gpu.device.Get(), {700, 100, 200}, 99, true)};
    frame.panes = {MakeWindow(*gpu.device.Get(), {800, 120, 220}, 20),
                   MakeWindow(*gpu.device.Get(), {500, 120, 220}, 21),
                   MakeWindow(*gpu.device.Get(), {200, 120, 220}, 22),
                   MakeWindow(*gpu.device.Get(), {-100, 120, 220}, 23)};
    for (auto& draw : snapshot->geometry)
    {
        draw.texture = glass.texture;
    }
    for (auto& draw : frame.panes)
    {
        draw.texture = glass.texture;
    }
    Require(mapping.Update(frame, gpu, bindings).empty(), "pending readback replaced original glass");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mapping.Update(frame, gpu, bindings).empty() && std::chrono::steady_clock::now() < deadline)
    {
        gpu.context->Flush();
        std::this_thread::yield();
    }
    const auto& windows = mapping.Update(frame, gpu, bindings);
    Require(windows.size() == 4 && !windows[0].inferred,
            "the rendering limit reduced the set of placed windows");
    for (size_t i = 1; i < windows.size(); ++i)
    {
        Require(windows[i].inferred && std::memcmp(&windows[i].portal, &windows[0].portal, sizeof(Mat4)) == 0,
                "retained-buffer path did not inherit the nearby matched window's transform");
    }
    Require(Distance2(Transform(windows[0].portal, {1000, 100, 200}), {800, 120, 220}) < .01f,
            "readback mapped the window to a doorway or neighbor's facade");
    Require(std::abs(windows[0].exteriorClearance - 4.f) < .01f,
            "flat glazing lost the exterior view clearance");
    Require(windows[0].pane.ranges.size() == 1 && windows[0].pane.ranges[0].count == 6,
            "split window lost its original index ranges");
    const auto before = windows[0].portal;
    frame.panes = std::vector<Draw>(frame.panes);
    Require(mapping.Update(frame, gpu, bindings).size() == 4 &&
                std::memcmp(&mapping.Update(frame, gpu, bindings)[0].portal, &before, sizeof(before)) == 0,
            "game-thread frame replacement restarted matching or changed the correspondence");
    frame.hostVolume = MakeHostVolume(Mat4::Identity(), {-300, -500, 0}, {1300, 100, 700}, 0);
    frame.panes = {MakeWindow(*gpu.device.Get(), {800, 120, 220}, 20),
                   MakeWindow(*gpu.device.Get(), {100, 220, 420}, 21),
                   MakeWindow(*gpu.device.Get(), {-600, 320, 820}, 22),
                   MakeWindow(*gpu.device.Get(), {-1300, 420, 1200}, 23)};
    for (auto& draw : frame.panes)
    {
        draw.texture = glass.texture;
    }
    const auto awaitWindows = [&]
    {
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (mapping.Update(frame, gpu, bindings).empty() && std::chrono::steady_clock::now() < limit)
        {
            gpu.context->Flush();
            std::this_thread::yield();
        }
    };
    awaitWindows();
    const auto& fitted = mapping.Update(frame, gpu, bindings);
    Require(fitted.size() == 4, "retained-buffer facade fit dropped windows");
    float previous = INFINITY;
    for (size_t i = 0; i < fitted.size(); ++i)
    {
        Mat4 inverse{};
        Require(fitted[i].estimated == fitted[i].inferred && Inverse(fitted[i].portal, inverse),
                "genuine facade anchor was lost in retained-buffer mapping");
        const auto point = Transform(inverse, fitted[i].pane.center);
        Require(std::abs(point.y - 100) < .01f && point.x >= -250.01f && point.x <= 1250.01f &&
                    point.z >= 99.99f && point.z <= 600.01f && point.x < previous,
                "readback did not project and fit distinct views to the facade");
        previous = point.x;
    }
    frame.hostVolume = MakeHostVolume(Mat4::Identity(), {-300, -500, 0}, {1300, 100, 500}, 0);
    Require(mapping.Update(frame, gpu, bindings).empty(), "changed facade bounds kept old windows visible");
    awaitWindows();
    const auto& resized = mapping.Update(frame, gpu, bindings);
    Mat4 resizedInverse{};
    Require(resized.size() == 4 && Inverse(resized.back().portal, resizedInverse) &&
                std::abs(Transform(resizedInverse, resized.back().pane.center).z - 400) < .01f,
            "changed facade bounds reused stale placements");
    auto multipart = std::make_shared<Snapshot>(*snapshot);
    for (float x : {400.f, -200.f, -800.f})
    {
        auto draw = MakeWindow(*gpu.device.Get(), {x, 100, 200}, 11, true);
        draw.texture = glass.texture;
        multipart->geometry.push_back(std::move(draw));
    }
    frame.exterior = multipart;
    frame.hostOwners = {10, 11};
    for (auto& draw : frame.panes)
    {
        draw.world.m[0][0] = draw.world.m[1][1] = draw.world.m[2][2] = 2;
        draw.world.m[2][3] = draw.center.z = 220;
        draw.radius *= 2;
    }
    awaitWindows();
    const auto& corresponding = mapping.Update(frame, gpu, bindings);
    Require(corresponding.size() == 4, "multipart host lost scaled interior windows");
    for (size_t i = 0; i < corresponding.size(); ++i)
    {
        Mat4 inverse{};
        Require(!corresponding[i].inferred && !corresponding[i].estimated &&
                    Inverse(corresponding[i].portal, inverse),
                "connected main-hall windows were not available for correspondence");
        const auto point = Transform(inverse, corresponding[i].pane.center);
        Require(Distance2(point, {1000 - 600.f * i, 100, 200}) < .01f &&
                    std::abs(corresponding[i].portal.m[2][2] - 2) < .01f,
                "retained-buffer matching ignored exterior opening order or aperture scale");
    }
    frame.exterior = std::make_shared<Snapshot>();
    awaitWindows();
    const auto& shellViews = mapping.Update(frame, gpu, bindings);
    Require(shellViews.size() == 4 && std::all_of(shellViews.begin(), shellViews.end(), [](const auto& window)
                                                  { return window.inferred && window.estimated; }),
            "shell without captured exterior glass did not publish estimated pane renders");
    frame.cell = 2;
    frame.host = 99;
    Require(mapping.Update(frame, gpu, bindings).empty(), "cell transition retained another room's matching");
    mapping.Reset();
    gpu.context->ClearState();
}
// Verify that disconnected buildings map to their own facades.
void CheckIndependentBuildingReadback(RenderDevice& gpu)
{
    Config settings;
    settings.autoApertures = 0;
    ApertureProfile glass;
    glass.texture = "textures/test/window.dds";
    glass.glassOnly = true;
    settings.apertures.push_back(glass);
    auto snapshot = std::make_shared<Snapshot>();
    const auto box = [](Vec3 low, Vec3 high) { return MakeHostVolume(Mat4::Identity(), low, high, 0); };
    snapshot->shells = {{10, {0, 0, 400}, 1000, box({-500, -500, 0}, {500, 500, 900})},
                        {11, {0, 600, 400}, 1000, box({-500, 300, 0}, {500, 900, 900})},
                        {20, {0, 450, 50}, 1000, box({-500, -200, 0}, {500, 700, 900})}};
    // Resolve the ambiguous cellar door instead of supplying correct labels.
    // All three boxes contain it, and the neighbor has the nearest centre.
    const std::array<Vec3, 4> doorwayPositions{{{0, -490, 200}, {0, 450, 40}, {0, 690, 200}, {0, 680, 40}}};
    const std::array<unsigned, 4> doorwayCells{100, 100, 200, 200};
    std::vector<HostEntrance> evidence;
    for (size_t i = 0; i < doorwayPositions.size(); ++i)
    {
        evidence.push_back({FindHost(std::span<const Snapshot::Shell>(snapshot->shells), doorwayPositions[i]),
                            doorwayCells[i]});
    }
    Frame frame;
    frame.cell = 100;
    frame.host = 10;
    frame.exterior = snapshot;
    for (const auto i : ConnectedHostShells(std::span<const Snapshot::Shell>(snapshot->shells), frame.host,
                                            evidence, frame.cell))
    {
        frame.hostOwners.push_back(snapshot->shells[i].owner);
        frame.hostVolume = MergeHostVolume(frame.hostVolume, snapshot->shells[i].volume);
    }
    for (float x : {-300.f, 0.f, 300.f})
    {
        auto pane = MakeWindow(*gpu.device.Get(), {x, 120, 200}, 30);
        pane.texture = glass.texture;
        frame.panes.push_back(std::move(pane));
        // The independent house supplies tempting, much closer openings.
        auto neighbor = MakeWindow(*gpu.device.Get(), {x, 100, 200}, 20, true);
        neighbor.texture = glass.texture;
        snapshot->geometry.push_back(std::move(neighbor));
        auto courtyard = MakeWindow(*gpu.device.Get(), {x, 500, 200}, 11, true);
        courtyard.texture = glass.texture;
        snapshot->geometry.push_back(std::move(courtyard));
    }
    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mapping.Update(frame, gpu, bindings).empty() && std::chrono::steady_clock::now() < deadline)
    {
        gpu.context->Flush();
        std::this_thread::yield();
    }
    const auto& windows = mapping.Update(frame, gpu, bindings);
    Require(windows.size() == 3, "ownership filtering lost the actual courtyard windows");
    for (const auto& window : windows)
    {
        Mat4 inverse{};
        Require(!window.inferred && Inverse(window.portal, inverse), "courtyard counterpart was not paired");
        const auto target = Transform(inverse, window.pane.center);
        Require(std::abs(target.y - 500) < .01f && std::abs(target.x - window.pane.center.x) < .01f,
                "production readback selected an independently entered neighboring house");
    }
    mapping.Reset();
    gpu.context->ClearState();
}

// Verify placement around a recessed entrance.
void CheckRecessedEntranceReadback(RenderDevice& gpu)
{
    Config settings;
    settings.autoApertures = 0;
    ApertureProfile glass;
    glass.texture = "textures/test/window.dds";
    glass.glassOnly = true;
    settings.apertures.push_back(glass);
    auto snapshot = std::make_shared<Snapshot>();
    Frame frame;
    frame.cell = 100;
    frame.host = 10;
    frame.exteriorEntrance = Vec3{};
    frame.exterior = snapshot;
    const auto pane = [&](Vec3 center, bool exterior)
    {
        auto draw = MakeWindow(*gpu.device.Get(), center, exterior ? 10 : 30, exterior);
        draw.texture = glass.texture;
        draw.world.m[0][0] = draw.world.m[1][1] = 0;
        draw.world.m[1][0] = 1;
        draw.world.m[0][1] = -1;
        return draw;
    };
    for (float y : {-200.f, 0.f, 200.f})
    {
        frame.panes.push_back(pane({100, y, 200}, false));
        snapshot->geometry.push_back(pane({-900, y, 200}, true));
    }
    for (float y : {-400.f, 400.f})
    {
        snapshot->geometry.push_back(pane({-300, y, 200}, true));
    }
    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mapping.Update(frame, gpu, bindings).empty() && std::chrono::steady_clock::now() < deadline)
    {
        gpu.context->Flush();
        std::this_thread::yield();
    }
    const auto& windows = mapping.Update(frame, gpu, bindings);
    Require(windows.size() == 3, "courtyard back-wall readback lost a recessed entrance pane");
    size_t matched = 0;
    for (const auto& window : windows)
    {
        Mat4 inverse{};
        Require(Inverse(window.portal, inverse), "courtyard entrance readback produced a singular portal");
        Require(std::abs(Transform(inverse, window.pane.center).x + 300) < .01f,
                "production readback sent the entrance to the front facade across its courtyard");
        matched += !window.inferred;
    }
    Require(matched == 2, "courtyard back-wall readback lost its two real openings");
    mapping.Reset();
    gpu.context->ClearState();
}
// Verify circular facade inference and real glazing precedence.
void CheckFramedDrumReadback(RenderDevice& gpu)
{
    Config settings;
    settings.autoApertures = 0;
    ApertureProfile glass;
    glass.texture = "textures/test/window.dds";
    glass.glassOnly = true;
    settings.apertures.push_back(glass);
    auto opaque = glass;
    opaque.texture = "textures/test/window-frame.dds";
    opaque.glassOnly = false;
    opaque.polygons = {{{.6f, .6f}, {.9f, .6f}, {.9f, .9f}, {.6f, .9f}}};
    settings.apertures.push_back(opaque);
    struct Vertex
    {
        Vec3 position;
        std::uint16_t uv[2]{};
    };
    std::vector<Vertex> vertices;
    std::vector<std::uint16_t> indices;
    Frame frame;
    frame.cell = 1;
    frame.host = 10;
    frame.hostVolume = MakeHostVolume(Mat4::Identity(), {-800, -800, 0}, {800, 800, 1800}, 0);
    const Vec3 insideCenter{2000, 3000, 800}, outsideCenter{0, 0, 1000};
    for (unsigned i = 0; i < 24; ++i)
    {
        const float angle = i * 6.283185308f / 24;
        const Vec3 normal{std::cos(angle), std::sin(angle), 0}, right{-normal.y, normal.x, 0};
        const Vec3 center{500 * normal.x, 500 * normal.y, outsideCenter.z};
        const auto first = static_cast<std::uint16_t>(vertices.size());
        for (float size : {1.f, .84f})
        {
            for (const auto [x, z] : std::array<std::pair<float, float>, 4>{
                     {{-50.f, -100.f}, {50.f, -100.f}, {50.f, 100.f}, {-50.f, 100.f}}})
            {
                vertices.push_back({center + Vec3{right.x * x * size, right.y * x * size, z * size}, {}});
            }
        }
        for (unsigned edge = 0; edge < 4; ++edge)
        {
            const auto a = static_cast<std::uint16_t>(first + edge);
            const auto b = static_cast<std::uint16_t>(first + (edge + 1) % 4);
            indices.insert(indices.end(),
                           {a, b, static_cast<std::uint16_t>(b + 4), a, static_cast<std::uint16_t>(b + 4),
                            static_cast<std::uint16_t>(a + 4)});
        }
        auto pane =
            MakeWindow(*gpu.device.Get(), insideCenter + Vec3{1000 * normal.x, 1000 * normal.y, 0}, 20 + i);
        pane.texture = glass.texture;
        pane.world.m[0][0] = normal.y;
        pane.world.m[1][0] = -normal.x;
        pane.world.m[0][1] = normal.x;
        pane.world.m[1][1] = normal.y;
        frame.panes.push_back(std::move(pane));
    }
    auto draw = MakeDraw(*gpu.device.Get());
    D3D11_BUFFER_DESC descriptor{};
    descriptor.ByteWidth = static_cast<UINT>(vertices.size() * sizeof(Vertex));
    descriptor.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data{vertices.data(), 0, 0};
    draw.vertices.Reset();
    RequireD3D(gpu.device->CreateBuffer(&descriptor, &data, &draw.vertices));
    descriptor.ByteWidth = static_cast<UINT>(indices.size() * sizeof(std::uint16_t));
    descriptor.BindFlags = D3D11_BIND_INDEX_BUFFER;
    data.pSysMem = indices.data();
    draw.indices.Reset();
    RequireD3D(gpu.device->CreateBuffer(&descriptor, &data, &draw.indices));
    draw.world = Mat4::Identity();
    draw.owner = 10;
    draw.stride = sizeof(Vertex);
    draw.hasUV = true;
    draw.fullPrecision = true;
    draw.uvOffset = sizeof(Vec3);
    draw.uvTransform = {1, 1, 0, 0};
    draw.count = static_cast<unsigned>(indices.size());
    draw.ranges = {{0, draw.count}};
    draw.aperture = 1;
    draw.texture = opaque.texture;
    draw.windowCandidate = true;
    auto snapshot = std::make_shared<Snapshot>();
    snapshot->geometry.push_back(draw);
    frame.exterior = snapshot;
    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mapping.Update(frame, gpu, bindings).empty() && std::chrono::steady_clock::now() < deadline)
    {
        gpu.context->Flush();
        std::this_thread::yield();
    }
    const auto& windows = mapping.Update(frame, gpu, bindings);
    Require(windows.size() == 24, "opaque framed drum was lost during production buffer/mask readback");
    for (const auto& window : windows)
    {
        Mat4 inverse{};
        Require(window.estimated && window.inferred && Inverse(window.portal, inverse),
                "frame-only evidence was mislabeled as a glass correspondence");
        const auto target = Transform(inverse, window.pane.center);
        const auto expected = outsideCenter + Vec3{(window.pane.center.x - insideCenter.x) * .5f,
                                                   (window.pane.center.y - insideCenter.y) * .5f, 0};
        Require(Distance2(target, expected) < .1f,
                "readback sent a drum pane to a box face or another opening");
        const auto radial =
            WindowUnit(window.pane.center - Vec3{insideCenter.x, insideCenter.y, window.pane.center.z});
        Require(WindowDot(window.roomNormal, radial) < -.99f,
                "rotated drum window lost the outward view direction");
    }
    // Separate glass and frame shapes are common in combined building meshes.
    // Complete glass evidence must replace the structural estimates after the
    // final readback, even when the frame draw was analyzed first.
    for (unsigned i = 0; i < 24; ++i)
    {
        const float angle = i * 6.283185308f / 24;
        const Vec3 normal{std::cos(angle), std::sin(angle), 0};
        auto pane =
            MakeWindow(*gpu.device.Get(), outsideCenter + Vec3{500 * normal.x, 500 * normal.y, 0}, 10, true);
        pane.texture = glass.texture;
        pane.world.m[0][0] = normal.y;
        pane.world.m[1][0] = -normal.x;
        pane.world.m[0][1] = normal.x;
        pane.world.m[1][1] = normal.y;
        snapshot->geometry.push_back(std::move(pane));
    }
    const auto glassDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mapping.Update(frame, gpu, bindings).empty() && std::chrono::steady_clock::now() < glassDeadline)
    {
        gpu.context->Flush();
        std::this_thread::yield();
    }
    const auto& glazed = mapping.Update(frame, gpu, bindings);
    Require(glazed.size() == 24 && std::all_of(glazed.begin(), glazed.end(), [](const MappedWindow& window)
                                               { return !window.estimated && !window.inferred; }),
            "frame estimates overrode actual glass on a separate retained mesh");
    mapping.Reset();
    gpu.context->ClearState();
}

// Verify per-window transforms for exterior lighting.
void CheckWindowLighting()
{
    const auto door = ExteriorToInterior({500, 300, 20}, .2f, {50000, -70000, 2000}, 1.3f, 0, 1.5f);
    const WindowSurface outside{{50200, -69700, 2400}, {0, 1, 0}, 100, 200};
    const WindowSurface inside{{-200, 100, 400}, {1, 0, 0}, 100, 200};
    const auto window = WindowPortal(inside, outside, door, 1.5f);
    RenderParams params;
    Require(Inverse(door, params.skyBasis), "door portal inverse failed");
    params.hostVolume =
        MakeHostVolume(Mat4::Identity(), {49000, -71000, 1000}, {51000, -69000, 3000}, 0).worldToBox *
        params.skyBasis;
    params.shadowView = DirectionalShadowView(Transform(door, outside.center), {0, 0, 1, 0}, 3000, 4096);
    params.previousShadowView = params.shadowView;
    const auto light = TransformDirection(door, {.2f, .3f, .8f});
    params.sunDirection = params.lightDirection = {light.x, light.y, light.z, 0};
    const auto baseline = params;
    Require(AlignWindowParameters(params, door, window), "window lighting could not be remapped");
    const auto point = outside.center + Vec3{500, 100, 0};
    const auto mapped = Transform(window, point), original = Transform(door, point);
    Require(Distance2(Transform(params.shadowView, mapped), Transform(baseline.shadowView, original)) <
                    1e-5f &&
                Distance2(Transform(params.previousShadowView, mapped),
                          Transform(baseline.previousShadowView, original)) < 1e-5f,
            "independent windows shifted current or previous exterior shadows");
    Require(Distance2(Transform(params.hostVolume, mapped), Transform(baseline.hostVolume, original)) < 1e-5f,
            "host clipping remained in door coordinates");
    const auto direction = TransformDirection(window, {.2f, .3f, .8f});
    Require(Distance2(direction,
                      {params.lightDirection.x, params.lightDirection.y, params.lightDirection.z}) < 1e-5f,
            "sunlight remained in door coordinates");
    Require(Distance2(WindowUnit(TransformDirection(params.skyBasis, direction)),
                      WindowUnit({.2f, .3f, .8f})) < 1e-5f,
            "sky or directional ambient rotated away from its exterior axes");
    params = baseline;
    Require(AlignWindowParameters(params, door, WindowPortal(inside, outside, door, 3)) &&
                std::abs(params.quality.z - 1.f / 3) < 1e-6f,
            "oversized-window scale did not update exterior clipping and weather units");
}
// Verify that deferred aperture generation and readbacks reach the window placement pipeline.
void CheckAutomaticWindowMapping(ID3D11Device& device)
{
    Config settings;
    RenderDevice gpu;
    Require(gpu.Initialize(&device, settings, true), "deferred mapping context unavailable");
    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings);
    // Submit each frame's aperture work and staging copies before polling them again.
    const auto update = [&](const Frame& frame) -> const std::vector<MappedWindow>&
    {
        const auto& windows = mapping.Update(frame, gpu, bindings);
        Require(gpu.Submit(), "deferred mapping work was not submitted");
        gpu.immediate->Flush();
        return windows;
    };
    // Create a pane and, when requested, a perpendicular return using opaque atlas UVs.
    const auto make = [&](Vec3 center, unsigned owner, bool glass, bool hasReturn = false)
    {
        auto draw = MakeWindow(*gpu.device.Get(), center, owner, owner == 10);
        struct Vertex
        {
            Vec3 position;
            std::uint16_t uv[2];
        };
        const Vertex vertices[]{{{-50, 0, -100}, {0x3400, 0x3400}},
                                {{50, 0, -100}, {0x3a00, 0x3400}},
                                {{50, 0, 100}, {0x3a00, 0x3a00}},
                                {{-50, 0, 100}, {0x3400, 0x3a00}},
                                {{50, 0, -100}, {}},
                                {{50, 20, -100}, {}},
                                {{50, 20, 100}, {}},
                                {{50, 0, 100}, {}}};
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = sizeof(Vertex) * (hasReturn ? 8 : 4);
        desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        D3D11_SUBRESOURCE_DATA data{vertices, 0, 0};
        draw.vertices.Reset();
        RequireD3D(gpu.device->CreateBuffer(&desc, &data, &draw.vertices));
        if (hasReturn)
        {
            const std::uint16_t indices[]{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
            desc.ByteWidth = sizeof(indices);
            desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
            data.pSysMem = indices;
            draw.indices.Reset();
            RequireD3D(gpu.device->CreateBuffer(&desc, &data, &draw.indices));
            draw.count = static_cast<unsigned>(std::size(indices));
            draw.ranges = {{0, draw.count}};
        }
        draw.stride = sizeof(Vertex);
        draw.uvOffset = 12;
        draw.hasUV = true;
        draw.normal.Reset();
        draw.texture = "textures/test/window.dds";
        draw.aperture = UINT_MAX;
        draw.autoAperture = true;
        std::array<unsigned, 64 * 64> pixels{};
        if (glass)
        {
            for (unsigned y = 8; y < 56; ++y)
            {
                for (unsigned x = 8; x < 56; ++x)
                {
                    pixels[y * 64 + x] = 0xffb0b0b0;
                }
            }
        }
        ComPtr<ID3D11Resource> resource;
        draw.diffuse->GetResource(&resource);
        gpu.context->UpdateSubresource(resource.Get(), 0, nullptr, pixels.data(), 64 * 4, 0);
        return draw;
    };
    Frame frame;
    frame.cell = 3;
    frame.host = 10;
    auto snapshot = std::make_shared<Snapshot>();
    frame.exterior = snapshot;
    // The nearest material surface is opaque. A valid but slightly farther
    // window must win using the generated mask's asynchronous readback.
    snapshot->geometry = {make({1000, 100, 200}, 10, true), make({801, 120, 220}, 10, false)};
    frame.panes = {make({800, 120, 220}, 20, true, true)};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (update(frame).empty() && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::yield();
    }
    const auto& windows = update(frame);
    Require(windows.size() == 1 &&
                Distance2(Transform(windows[0].portal, {1000, 100, 200}), {800, 120, 220}) < .01f,
            "automatic aperture readback matched opaque trim, promoted a return, or failed to locate glass");
    auto& pane = frame.panes[0];
    ComPtr<ID3D11Resource> resource;
    pane.diffuse->GetResource(&resource);
    D3D11_SHADER_RESOURCE_VIEW_DESC descriptor{};
    pane.diffuse->GetDesc(&descriptor);
    ComPtr<ID3D11ShaderResourceView> replacement;
    RequireD3D(gpu.device->CreateShaderResourceView(resource.Get(), &descriptor, &replacement));
    pane.diffuse = replacement;
    const auto& refreshed = update(frame);
    Require(refreshed.size() == 1 && refreshed[0].pane.diffuse == replacement,
            "independent SRV refresh left the mapped pane bound to an expired aperture-cache key");
    pane = make({800, 120, 220}, 20, false);
    pane.diffuse = snapshot->geometry[1].diffuse;
    Require(update(frame).empty(),
            "Same-name replacement kept the previous texture's window mapping");
    const auto fallbackDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (update(frame).empty() && std::chrono::steady_clock::now() < fallbackDeadline)
    {
        std::this_thread::yield();
    }
    const auto& fallback = update(frame);
    Require(fallback.size() == 1 && !fallback[0].pane.autoAperture && fallback[0].apertureRight.w == 37.5f &&
                fallback[0].apertureCenter.w == 75.f,
            "window with an empty automatic mask did not receive an inset geometry aperture");

    auto wall = MakeWindow(*gpu.device.Get(), {100000, 100, 200}, 10, true);
    wall.windowCandidate = false;
    wall.structure = true;
    snapshot->geometry = {std::move(wall)};
    frame.portal.m[0][3] = -100;
    const auto wallDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (update(frame).empty() && std::chrono::steady_clock::now() < wallDeadline)
    {
        std::this_thread::yield();
    }
    const auto& unsupported = update(frame);
    Require(unsupported.size() == 1 && unsupported[0].estimated && unsupported[0].inferred &&
                Distance2(Transform(unsupported[0].portal, {900, 120, 220}), {800, 120, 220}) < .01f,
            "missing facade support discarded the entrance-based view");
    mapping.Reset();
    gpu.context->ClearState();
}
} // namespace
// Keep the only same-level match even when it follows 256 other surfaces in a combined mesh.
void CheckLargeWindowMapping(RenderDevice& gpu)
{
    Config settings;
    settings.autoApertures = 0;
    ApertureProfile glass;
    glass.texture = "textures/test/window.dds";
    glass.glassOnly = true;
    settings.apertures.push_back(glass);
    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings);

    constexpr unsigned openingCount = 257;
    const Vec3 destination{150.f * (openingCount - 1), 100, 200};
    const Vec3 source = destination + Vec3{0, 20, 0};
    std::vector<Vec3> vertices;
    std::vector<std::uint16_t> indices;
    for (unsigned i = 0; i < openingCount; ++i)
    {
        const Vec3 center = i == openingCount - 1 ? destination : Vec3{150.f * i, 100, 560};
        const auto first = static_cast<std::uint16_t>(vertices.size());
        for (const Vec3 corner : {Vec3{-50, 0, -100}, Vec3{50, 0, -100}, Vec3{50, 0, 100}, Vec3{-50, 0, 100}})
        {
            vertices.push_back(center + corner);
        }
        for (const unsigned corner : {0u, 2u, 1u, 0u, 3u, 2u})
        {
            indices.push_back(static_cast<std::uint16_t>(first + corner));
        }
    }
    auto facade = MakeWindow(*gpu.device.Get(), {}, 10, true);
    D3D11_BUFFER_DESC descriptor{};
    descriptor.ByteWidth = static_cast<UINT>(vertices.size() * sizeof(Vec3));
    descriptor.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA data{vertices.data(), 0, 0};
    RequireD3D(gpu.device->CreateBuffer(&descriptor, &data, facade.vertices.ReleaseAndGetAddressOf()));
    descriptor.ByteWidth = static_cast<UINT>(indices.size() * sizeof(std::uint16_t));
    descriptor.BindFlags = D3D11_BIND_INDEX_BUFFER;
    data.pSysMem = indices.data();
    RequireD3D(gpu.device->CreateBuffer(&descriptor, &data, facade.indices.ReleaseAndGetAddressOf()));
    facade.count = static_cast<unsigned>(indices.size());
    facade.ranges = {{0, facade.count}};
    facade.texture = glass.texture;

    auto snapshot = std::make_shared<Snapshot>();
    snapshot->geometry.push_back(std::move(facade));
    Frame frame;
    frame.exterior = snapshot;
    frame.cell = 1;
    frame.host = 10;
    frame.exteriorEntrance = Vec3{destination.x, destination.y, 0};
    frame.panes = {MakeWindow(*gpu.device.Get(), source, 20)};
    frame.panes.front().texture = glass.texture;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mapping.Update(frame, gpu, bindings).empty() && std::chrono::steady_clock::now() < deadline)
    {
        gpu.context->Flush();
        std::this_thread::yield();
    }
    const auto& windows = mapping.Update(frame, gpu, bindings);
    Require(windows.size() == 1 && !windows.front().inferred &&
                Distance2(Transform(windows.front().portal, destination), source) < .01f,
            "the last facade opening was discarded before it could be matched");
}

// Finish submitted GPU work between simulated world frames without relying on driver timing.
void CompleteMappingCopies(RenderDevice& gpu)
{
    D3D11_QUERY_DESC descriptor{D3D11_QUERY_EVENT, 0};
    ComPtr<ID3D11Query> complete;
    RequireD3D(gpu.device->CreateQuery(&descriptor, &complete));
    gpu.context->End(complete.Get());
    gpu.context->Flush();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (gpu.context->GetData(complete.Get(), nullptr, 0, 0) == S_FALSE)
    {
        Require(std::chrono::steady_clock::now() < deadline, "mapping copies did not complete");
        std::this_thread::yield();
    }
}

// Keep original glass while the solver is busy, then publish only the current room's windows.
void CheckNonBlockingPlacement(RenderDevice& gpu)
{
    LatestTaskWorker worker;
    std::promise<void> resumeWorker;
    std::promise<void> workerStarted;
    auto holdWorker = worker.Submit([&workerStarted, release = resumeWorker.get_future()]
                                  {
                                      workerStarted.set_value();
                                      release.wait();
                                  });
    workerStarted.get_future().get();
    Config settings;
    ApertureProfile glass;
    glass.glassOnly = true;
    settings.apertures.push_back(glass);
    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings, worker);

    Frame frame;
    frame.cell = 1;
    frame.host = 10;
    auto snapshot = std::make_shared<Snapshot>();
    frame.exterior = snapshot;
    snapshot->geometry = {MakeWindow(*gpu.device.Get(), {0, 100, 200}, 10, true)};
    frame.panes = {MakeWindow(*gpu.device.Get(), {0, 120, 200}, 20),
                   MakeWindow(*gpu.device.Get(), {200, 120, 200}, 21)};
    Require(mapping.Update(frame, gpu, bindings).empty(), "initial GPU readbacks revealed windows");
    CompleteMappingCopies(gpu);
    for (unsigned update = 0; update < 3; ++update)
    {
        Require(mapping.Update(frame, gpu, bindings).empty(), "pending placement replaced original glass");
    }

    ++frame.cell;
    frame.panes = {MakeWindow(*gpu.device.Get(), {0, 140, 200}, 30)};
    Require(mapping.Update(frame, gpu, bindings).empty(), "changing rooms exposed the previous panes");
    CompleteMappingCopies(gpu);
    Require(mapping.Update(frame, gpu, bindings).empty(), "replacement room waited for a busy solver");
    resumeWorker.set_value();
    holdWorker.get();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mapping.Update(frame, gpu, bindings).empty() && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::yield();
    }
    const auto& windows = mapping.Update(frame, gpu, bindings);
    Require(windows.size() == 1 && windows.front().pane.owner == 30 && !windows.front().inferred &&
                Distance2(Transform(windows.front().portal, {0, 100, 200}), frame.panes.front().center) < .01f,
            "background placement published stale or incorrectly aligned windows");
}

// Keep unchanged panes available while another pane in the same room is recaptured.
void CheckPaneRefreshContinuity(RenderDevice& gpu)
{
    LatestTaskWorker worker;
    Config settings;
    ApertureProfile glass;
    glass.glassOnly = true;
    settings.apertures.push_back(glass);
    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings, worker);

    Frame frame;
    frame.cell = 1;
    frame.host = 10;
    auto snapshot = std::make_shared<Snapshot>();
    frame.exterior = snapshot;
    snapshot->geometry = {MakeWindow(*gpu.device.Get(), {0, 100, 200}, 10, true)};
    frame.panes = {MakeWindow(*gpu.device.Get(), {0, 120, 200}, 20),
                   MakeWindow(*gpu.device.Get(), {200, 120, 200}, 21),
                   MakeWindow(*gpu.device.Get(), {400, 120, 200}, 22)};
    const auto awaitFullLayout = [&]
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (mapping.Update(frame, gpu, bindings).size() != frame.panes.size())
        {
            Require(std::chrono::steady_clock::now() < deadline, "pane layout did not finish");
            CompleteMappingCopies(gpu);
            std::this_thread::yield();
        }
    };
    awaitFullLayout();
    const Mat4 retainedPortal = mapping.Update(frame, gpu, bindings)[2].portal;

    std::ranges::reverse(frame.panes);
    auto& reordered = mapping.Update(frame, gpu, bindings);
    Require(reordered.size() == 3 && reordered[0].pane.owner == 20 && reordered[2].pane.owner == 22,
            "reordered pane discovery changed the published window layout");
    std::ranges::reverse(frame.panes);

    std::promise<void> resumeWorker;
    std::promise<void> workerStarted;
    auto holdWorker = worker.Submit([&workerStarted, release = resumeWorker.get_future()]
                                  {
                                      workerStarted.set_value();
                                      release.wait();
                                  });
    workerStarted.get_future().get();
    frame.panes[0] = MakeWindow(*gpu.device.Get(), {50, 120, 200}, 20);
    frame.panes.erase(frame.panes.begin() + 1);
    frame.panes.push_back(MakeWindow(*gpu.device.Get(), {600, 120, 200}, 23));
    for (unsigned update = 0; update < 4; ++update)
    {
        const auto& visible = mapping.Update(frame, gpu, bindings);
        Require(visible.size() == 1 && visible.front().pane.owner == 22,
                "recapturing one pane blanked an unchanged window or drew obsolete geometry");
        Require(std::memcmp(&visible.front().portal, &retainedPortal, sizeof(Mat4)) == 0,
                "an unchanged pane switched views before the new layout was complete");
        CompleteMappingCopies(gpu);
    }

    // Drop the last old pane while the first refresh still has a pending solver request.
    frame.panes.erase(frame.panes.begin() + 1);
    Require(mapping.Update(frame, gpu, bindings).empty(), "a second refresh retained a removed pane");
    resumeWorker.set_value();
    holdWorker.get();
    awaitFullLayout();
    const auto& updated = mapping.Update(frame, gpu, bindings);
    Require(updated[0].pane.owner == 20 && Distance2(updated[0].pane.center, {50, 120, 200}) < .01f &&
                updated[1].pane.owner == 23,
            "a stale layout replaced the current pane captures");
}

// Exercise separately mounted exterior glazing and the shared pass for two interior glass islands.
void CheckMountedWindowRenderDraw(RenderDevice& gpu)
{
    Config settings;
    ApertureProfile profile;
    profile.glassOnly = true;
    settings.apertures.push_back(profile);
    auto snapshot = std::make_shared<Snapshot>();
    auto mounted = MakeWindow(*gpu.device.Get(), {0, 100, 220}, 12, true);
    mounted.model = "mounted glazing";
    mounted.glazingHost = 10;
    auto neighbor = MakeWindow(*gpu.device.Get(), {0, 120, 220}, 13, true);
    neighbor.model = mounted.model;
    neighbor.glazingHost = 11;
    snapshot->geometry = {neighbor, mounted};

    Frame frame;
    frame.cell = 1;
    frame.host = 10;
    frame.exterior = snapshot;
    frame.exteriorEntrance = Vec3{0, 100, 160};
    auto interior = MakeWindow(*gpu.device.Get(), {0, 120, 220}, 20);
    interior.model = mounted.model;
    const Vec3 positions[]{{-42, 0, -100}, {-2, 0, -100}, {-2, 0, 100}, {-42, 0, 100},
                           {2, 0, -100},   {42, 0, -100}, {42, 0, 100}, {2, 0, 100}};
    const std::uint16_t indices[]{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    interior.vertices = MakeBuffer(*gpu.device.Get(), sizeof(positions), D3D11_BIND_VERTEX_BUFFER);
    interior.indices = MakeBuffer(*gpu.device.Get(), sizeof(indices), D3D11_BIND_INDEX_BUFFER);
    gpu.context->UpdateSubresource(interior.vertices.Get(), 0, nullptr, positions, 0, 0);
    gpu.context->UpdateSubresource(interior.indices.Get(), 0, nullptr, indices, 0, 0);
    interior.count = std::size(indices);
    interior.ranges = {{0, interior.count}};
    frame.panes.push_back(std::move(interior));

    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mapping.Update(frame, gpu, bindings).empty())
    {
        Require(std::chrono::steady_clock::now() < deadline, "mounted window mapping did not finish");
        CompleteMappingCopies(gpu);
        std::this_thread::yield();
    }
    const auto& windows = mapping.Update(frame, gpu, bindings);
    Require(windows.size() == 1 && !windows.front().inferred && windows.front().pane.ranges.size() == 2 &&
                std::abs(windows.front().renderSize.width - 84) < .01f,
            "the two glass islands lost their mounted match or required separate exterior passes");
    Mat4 inverse{};
    Require(Inverse(windows.front().portal, inverse) &&
                Distance2(Transform(inverse, windows.front().pane.center), mounted.center) < .01f,
            "the renderer used the neighboring building's mounted window");
    gpu.context->ClearState();
}

// Decorative lights share one scenery pass per opening without losing any glass triangles.
void CheckLeadedWindowRenderDraws(RenderDevice& gpu)
{
    Config settings;
    ApertureProfile profile;
    profile.glassOnly = true;
    settings.apertures.push_back(profile);
    Frame frame;
    frame.cell = 1;
    frame.exterior = std::make_shared<Snapshot>();
    auto pane = MakeWindow(*gpu.device.Get(), {0, 120, 200}, 20);
    std::vector<Vec3> positions;
    std::vector<std::uint16_t> indices;
    // Three staggered columns form a bay. A wider pier separates the next bay in the same mesh.
    for (unsigned bay = 0; bay < 3; ++bay)
    {
        for (const unsigned column : {2u, 0u, 1u})
        {
            for (const unsigned row : {1u, 2u, 0u})
            {
                constexpr float centers[]{0, 52, 101};
                constexpr float heights[]{44, 42, 37};
                constexpr float stagger[]{12, 0, 24};
                const float x = 28.f * column + (bay == 1 ? 92.f : 0.f);
                const float z = centers[row] + stagger[column] + (column == 2 ? 4.f * row : 0.f);
                const float halfHeight = heights[row] * .5f;
                const auto first = static_cast<std::uint16_t>(positions.size());
                for (auto point : {Vec3{x - 7, 0, z - halfHeight}, Vec3{x + 7, 0, z - halfHeight},
                                   Vec3{x + 7, 0, z + halfHeight}, Vec3{x - 7, 0, z + halfHeight}})
                {
                    // The last bay wraps around the corner of the same mesh.
                    positions.push_back(bay == 2 ? Vec3{-8, -point.x, point.z} : point);
                }
                for (const unsigned vertex : {0u, 1u, 2u, 0u, 2u, 3u})
                {
                    indices.push_back(static_cast<std::uint16_t>(first + vertex));
                }
            }
        }
    }
    pane.vertices = MakeBuffer(*gpu.device.Get(), unsigned(positions.size() * sizeof(Vec3)),
                               D3D11_BIND_VERTEX_BUFFER);
    pane.indices = MakeBuffer(*gpu.device.Get(), unsigned(indices.size() * sizeof(std::uint16_t)),
                              D3D11_BIND_INDEX_BUFFER);
    gpu.context->UpdateSubresource(pane.vertices.Get(), 0, nullptr, positions.data(), 0, 0);
    gpu.context->UpdateSubresource(pane.indices.Get(), 0, nullptr, indices.data(), 0, 0);
    pane.count = unsigned(indices.size());
    pane.ranges = {{0, pane.count}};
    frame.panes.push_back(std::move(pane));

    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (mapping.Update(frame, gpu, bindings).empty())
    {
        Require(std::chrono::steady_clock::now() < deadline, "leaded window mapping did not finish");
        CompleteMappingCopies(gpu);
        std::this_thread::yield();
    }
    const auto& windows = mapping.Update(frame, gpu, bindings);
    Require(windows.size() == 3, "twenty-seven lights should schedule three exterior views");
    for (unsigned bay = 0; bay < windows.size(); ++bay)
    {
        const auto& window = windows[bay];
        Require(std::abs(window.renderSize.width - 70.f) < .01f &&
                    std::abs(window.renderSize.height - 173.5f) < .01f,
                "the render bounds miss glass or span another opening");
        Require(window.pane.ranges.size() == 9, "an opening lost a glass light");
        for (unsigned light = 0; light < 9; ++light)
        {
            const auto range = window.pane.ranges[light];
            Require(range.first == 6 * (9 * bay + light) && range.count == 6,
                    "an opening dropped, duplicated or borrowed glass triangles");
        }
    }
    Require(WindowDot(windows[0].roomNormal, windows[1].roomNormal) > .999f &&
                std::abs(WindowDot(windows[0].roomNormal, windows[2].roomNormal)) < .001f,
            "separate window bays or the corner lost their facade orientation");
    gpu.context->ClearState();
}

// A room with many independent meshes must not wait one world frame for each mesh.
void CheckBatchedInteriorEntry(RenderDevice& gpu)
{
    Config settings;
    ApertureProfile glass;
    glass.glassOnly = true;
    settings.apertures.push_back(glass);
    DrawBindings bindings(gpu, settings);
    WindowMapping mapping(settings);
    auto snapshot = std::make_shared<Snapshot>();
    snapshot->geometry.push_back(MakeWindow(*gpu.device.Get(), {0, 100, 200}, 10, true));
    Frame frame;
    frame.cell = 1;
    frame.host = 10;
    frame.exterior = snapshot;
    frame.panes.push_back(MakeWindow(*gpu.device.Get(), {0, 120, 200}, 20));
    Require(mapping.Update(frame, gpu, bindings).empty(), "initial readback published unfinished geometry");
    CompleteMappingCopies(gpu);
    Require(mapping.Update(frame, gpu, bindings).empty(),
            "the readback completion frame did not leave placement to the background worker");
    mapping.Reset();
    // Distinct transforms force real readbacks, even though the source buffers are shared.
    auto wall = snapshot->geometry.front();
    wall.windowCandidate = false;
    wall.structure = true;
    wall.surface.x = -1;
    for (unsigned i = 0; i < 128; ++i)
    {
        wall.world.m[0][3] = 10000.f + 200.f * i;
        snapshot->geometry.push_back(wall);
    }
    // An unsupported mesh must be rejected rather than waiting forever for batch capacity.
    wall.vertices = MakeBuffer(*gpu.device.Get(), 66 * 1024 * 1024, D3D11_BIND_VERTEX_BUFFER);
    snapshot->geometry.push_back(wall);
    unsigned frames = 0;
    const auto start = std::chrono::steady_clock::now();
    while (frames < 192)
    {
        ++frames;
        const auto& windows = mapping.Update(frame, gpu, bindings);
        if (!windows.empty())
        {
            Require(windows.size() == 1 && !windows.front().inferred,
                    "batching published incomplete window correspondence");
            break;
        }
        CompleteMappingCopies(gpu);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::cout << "Interior entry: " << frames << " world frames for 130 supported meshes, "
              << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()
              << " ms on WARP\n";
    Require(frames < 12, "interior entry still serializes geometry across world frames");
    // Changing rooms with a full batch pending must discard every old staging owner.
    mapping.Reset();
    Require(mapping.Update(frame, gpu, bindings).empty(), "reset reused a completed room");
    ++frame.cell;
    Require(mapping.Update(frame, gpu, bindings).empty(), "pending batch leaked into another room");
}

// Run the component checks on a software Direct3D device.
int main(int argc, char** argv)
{
    try
    {
        ComPtr<ID3D11Device> device;
        RequireD3D(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                     &device, nullptr, nullptr));
        CheckRetention(*device.Get());
        CheckWindowMaterialPriority(*device.Get());
        CheckTerrainAndStructureRetention(*device.Get());
        CheckAttachedFacadeRetention(*device.Get());
        CheckDistantObjectBlockRetention(*device.Get());
        CheckDistantSurfaceRetention(*device.Get());
        CheckIncrementalRetention(*device.Get());
        CheckPaneCaptureReuse(*device.Get());
        CheckCancelledPaneRetirement(*device.Get());
        ws::Config settings;
        ws::RenderDevice gpu;
        Require(gpu.Initialize(device.Get(), settings), "production GPU initialization failed");
        if (argc > 1)
        {
            return ws::replay::Render(gpu, argc, argv);
        }
        return test::Run({
            {"live sampling and material filtering", [&] { CheckLiveRenderResources(gpu, settings); }},
            {"low-detail buildings under texture memory pressure", [&] { CheckLowDetailBuildings(gpu, settings); }},
            {"material bindings", [&] { CheckBindings(gpu, settings); }},
            {"automatic scenery input diagnostics", [&] { CheckSceneryDiagnostics(gpu); }},
            {"offline scenery GPU replay inputs", [&] { CheckSceneryReplay(gpu); }},
            {"actual visible window diagnostic capture", [&] { CheckSceneryReplayWindow(gpu); }},
            {"terrain detail wraps independently of diffuse tiles",
             [&] { CheckTerrainNoiseWrapping(gpu, settings); }},
            {"projected snow preferences through capture and production bindings",
             [&] { CheckProjectedSurfaceRendering(gpu, settings); }},
            {"layered terrain and active material UVs", [&] { CheckLandscapeRendering(gpu, settings); }},
            {"coarse mountains preserve loaded terrain detail",
             [&] { CheckTerrainLODOcclusion(gpu, settings); }},
            {"terrain front faces through the native camera projection",
             [&] { CheckTerrainFrontFaces(gpu, settings); }},
            {"exterior water ripples and depth", [&] { CheckWaterRendering(gpu, settings); }},
            {"stable exterior detail across LOD overlaps", [&] { CheckExteriorLODDepth(gpu, settings); }},
            {"exterior windows independent of room apertures",
             [&] { CheckExteriorWindowMaterials(gpu, settings); }},
            {"wind and LOD vertex opacity", [&] { CheckWindOpacity(gpu, settings); }},
            {"terrain back faces and opposing cutout layers", [&] { CheckThinSurfaceSidedness(gpu, settings); }},
            {"retained bone animation in the exterior draw", [&] { CheckSkinnedRendering(gpu, settings); }},
            {"shadow publication", [&] { CheckShadows(gpu, settings); }},
            {"retained window correspondence", [&] { CheckWindowMapping(gpu); }},
            {"window placement independent of the scenery budget", [&] { CheckBudgetIndependentWindowPlacement(gpu); }},
            {"background placement keeps the render update moving", [&] { CheckNonBlockingPlacement(gpu); }},
            {"pane refresh keeps unchanged windows transparent", [&] { CheckPaneRefreshContinuity(gpu); }},
            {"mounted glazing shares a single exterior draw", [&] { CheckMountedWindowRenderDraw(gpu); }},
            {"leaded window lights share one exterior view per opening", [&] { CheckLeadedWindowRenderDraws(gpu); }},
            {"mapping diagnostics skip resource-only refresh", [&] { CheckMappingDiagnosticReuse(gpu); }},
            {"batched interior entry latency", [&] { CheckBatchedInteriorEntry(gpu); }},
            {"attached facade window readback", [&] { CheckAttachedFacadeReadback(gpu); }},
            {"large facade keeps the last exterior match", [&] { CheckLargeWindowMapping(gpu); }},
            {"neighboring building ownership and courtyard readback",
             [&] { CheckIndependentBuildingReadback(gpu); }},
            {"recessed entrance and courtyard back-wall readback",
             [&] { CheckRecessedEntranceReadback(gpu); }},
            {"framed drum buffer readback", [&] { CheckFramedDrumReadback(gpu); }},
            {"per-window sky, clipping and shadows", CheckWindowLighting},
            {"deferred automatic window masks and view refresh", [&] { CheckAutomaticWindowMapping(*device.Get()); }},
            {"deferred window commands preserve host context", [&] { CheckContextRestoration(gpu, settings); }},
        });
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
