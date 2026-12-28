// Verify scene capture eligibility, retained geometry ranges, and building bounds.
#include "TestSupport.h"
#include <RE/Skyrim.h>
#include "geometry/GeometryPolicy.h"
#include "geometry/HostGeometry.h"
#include "geometry/GeometryRanges.h"
#include "scene/ExteriorLODGlobals.h"
#include "scene/SceneVisibility.h"
#include "scene/ExteriorLODRoots.h"
#include "geometry/TreeInstance.h"
#include <iostream>
#include <algorithm>
#include <array>

using test::Require;
namespace
{
// Filter actors by reference type while preserving supported animated scenery.
void CheckReferenceGeometryEligibility()
{
    Require(!ws::CanCaptureReferenceGeometry(RE::FormType::ActorCharacter),
            "an actor root could enter deferred scenery capture before its user data is cleared");
    for (const auto type : {RE::FormType::Reference, RE::FormType::Static, RE::FormType::MovableStatic,
                            RE::FormType::Activator, RE::FormType::Door, RE::FormType::Furniture})
    {
        Require(ws::CanCaptureReferenceGeometry(type), "supported scenery was excluded with actors");
    }
}

// Exercise the same root enumeration used by capture when distant objects and trees are independent.
void CheckIndependentLODRoots()
{
    int terrain = 1, objects = 2, trees = 3;
    const auto roots = ws::ExteriorLODRoots(std::array{&terrain, &objects, &trees});
    Require(roots == std::vector<int*>{&terrain, &objects, &trees},
            "separate distant mountain or tree roots were omitted");
    Require(ws::ExteriorLODRoots(std::array{&terrain, &terrain, static_cast<int*>(nullptr)}) ==
                std::vector<int*>{&terrain},
            "aliased LOD roots were duplicated or missing roots were dereferenced");
    int managerTerrain = 4, master = 5;
    Require(ws::ExteriorLODRoots(std::array{&terrain, &managerTerrain, &objects, &trees, &master}).size() ==
                5,
            "a separate terrain-manager or master LOD branch was omitted");
}

// Prefer mapped VR terrain slots and supply the upstream master root offset for its matching runtime.
void CheckOptionalVRTerrainLODGlobals()
{
    std::array<ws::TerrainLODRoot, 5> image{};
    const auto base = reinterpret_cast<std::uintptr_t>(image.data());
    constexpr auto slotSize = sizeof(ws::TerrainLODRoot);
    constexpr REL::Version supportedVR{1, 4, 15, 0};
    constexpr REL::Version otherVR{1, 4, 16, 0};
    auto* const masterRoot = reinterpret_cast<ws::TerrainLODRoot*>(base + 0x2FE8D90);

    const std::array incomplete{
        REL::IDDB::mapping_t{516174, slotSize}, REL::IDDB::mapping_t{516170, 2 * slotSize},
        REL::IDDB::mapping_t{516173, 3 * slotSize}, REL::IDDB::mapping_t{516171, 4 * slotSize}};
    Require(ws::FindVRTerrainLODGlobals(incomplete, base, supportedVR) ==
                ws::TerrainLODGlobals{&image[3], &image[1], &image[2], masterRoot},
            "Skyrim VR 1.4.15 must use the upstream master root when ID 516172 is missing");
    Require(ws::FindVRTerrainLODGlobals(incomplete, base, otherVR) ==
                ws::TerrainLODGlobals{&image[3], &image[1], &image[2], nullptr},
            "the fallback master root offset must only be used on its matching VR runtime");

    auto complete = incomplete;
    complete.back().id = 516172;
    Require(ws::FindVRTerrainLODGlobals(complete, base, supportedVR) ==
                ws::TerrainLODGlobals{&image[3], &image[1], &image[2], &image[4]},
            "a mapped VR master root must take precedence over the fallback offset");

    const std::array unavailable{REL::IDDB::mapping_t{516172, 0}, REL::IDDB::mapping_t{516171, slotSize}};
    Require(ws::FindVRTerrainLODGlobals(unavailable, base, supportedVR) ==
                ws::TerrainLODGlobals{nullptr, nullptr, nullptr, masterRoot},
            "a zero offset must be treated as an unavailable mapping");
    Require(ws::FindVRTerrainLODGlobals(unavailable, base, otherVR) == ws::TerrainLODGlobals{},
            "absent or zero-offset VR globals must leave all terrain-manager slots empty");
    int localLand = 1;
    Require(ws::ExteriorLODRoots(std::array<int*, 5>{&localLand}) == std::vector<int*>{&localLand},
            "local landscape must still be visited when no terrain-manager roots are available");
}

// Match the native distant-tree shader's packed translation, rotation, scale and visibility.
void CheckDistantTreeInstances()
{
    std::array<std::uint16_t, 8> packed;
    const float values[]{128, -256, 64, 2, 0, 1, 1, 0};
    for (unsigned index = 0; index < packed.size(); ++index)
    {
        packed[index] = DirectX::PackedVector::XMConvertFloatToHalf(values[index]);
    }
    const auto transform = ws::TreeInstanceTransform(packed);
    Require(transform.has_value(), "valid distant-tree instance disappeared");
    const auto position = ws::Transform(*transform, {3, 5, 7});
    Require(ws::Distance2(position, {118, -250, 78}) < .001f,
            "distant-tree transform differed from the exterior instance shader");
    const ws::Vec3 vertices[]{{-4, 0, 0}, {4, 0, 12}};
    const auto bounds = ws::MeasureTreePrototype(std::as_bytes(std::span(vertices)), sizeof(ws::Vec3), 2);
    Require(bounds && ws::Distance2(bounds->center, {0, 0, 6}) < .001f && bounds->radius < 8,
            "tree instances retained forest-wide culling bounds");
    Require(!ws::MeasureTreePrototype(std::as_bytes(std::span(vertices)), sizeof(ws::Vec3), 3),
            "truncated prototype vertices were accepted");
    packed[6] = 0;
    Require(!ws::TreeInstanceTransform(packed), "hidden tree impostor became visible");
    packed[6] = 0x3c00;
    packed[3] = 0x7c00;
    Require(!ws::TreeInstanceTransform(packed), "non-finite tree scale reached a retained transform");
}

// Reject editor-only bases even when the world has loaded their geometry.
void CheckEditorMarkers()
{
    using Type = RE::FormType;
    // The same authored flag is used by the position/heading and map markers in the College capture.
    constexpr std::uint32_t editorMarker = 0x00800000;
    for (const auto type : {Type::Static, Type::Activator, Type::Furniture, Type::Door})
    {
        Require(ws::IsEditorMarker(type, editorMarker | 0x08000000), "an editor marker reached scene capture");
        Require(!ws::IsEditorMarker(type, 0x00008000), "visible scenery was treated as an editor marker");
    }
    Require(!ws::IsEditorMarker(Type::MovableStatic, RE::BGSMovableStatic::RecordFlags::kMustUpdateAnims),
            "the movable-static animation flag hid animated scenery");
    Require(!ws::IsEditorMarker(Type::Light, editorMarker), "an unrelated record flag was interpreted as Is Marker");
}

// Keep app culling on ordinary detail while allowing an animated static root to be inspected.
void CheckExteriorDetailVisibility()
{
    using Visibility = ws::GeometryVisibility;
    const auto ordinary = ws::ExteriorDetailVisibility(true, false);
    const auto animated = ws::ExteriorDetailVisibility(true, true);
    Require(!ws::VisitCulledBranch(ordinary, true, false) && !ws::VisitCulledBranch(ordinary, false, true),
            "hidden ordinary detail was admitted");
    Require(ws::VisitCulledBranch(animated, true, false) && !ws::VisitCulledBranch(animated, false, true),
            "animated root recovery hid birds or revealed hidden child geometry");
    Require(ws::ExteriorDetailVisibility(false, true) == Visibility::RespectCulling,
            "non-static detail bypassed app culling");
    const auto tree = ws::ExteriorDetailVisibility(false, false, true);
    Require(ws::VisitCulledBranch(tree, true, false) && ws::VisitCulledBranch(tree, false, true) &&
                !ws::VisitCulledBranch(tree, false, false),
            "loaded trees disappeared behind culled roots/bounds or revealed hidden leaves");
    Require(ws::VisitCulledBranch(Visibility::IncludeStructureBounds, false, true) &&
                ws::VisitCulledBranch(Visibility::IncludeCulled, false, false),
            "structural bounds or the water-root recovery policy changed");
}

// Check which atmospheric materials the capture supports.
void CheckUnsupportedEffectFades()
{
    using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
    using Flags = decltype(RE::BSShaderProperty::flags);
    struct Material
    {
        const char* name;
        bool effect;
        std::uint64_t flags;
        bool omit;
    };
    // Numeric shader flags from local vanilla NIF inspection. The smoke/glow
    // sheets lie between Candlehearth and the Windhelm gate. No assets ship.
    const std::array materials{
        Material{"smoke wisps", true, 0x40000030e0000058ull, true},
        Material{"blowing snow", true, 0x40000030e0000048ull, true},
        Material{"round glow fill", true, 0x40000020e0000048ull, true},
        Material{"window glow", true, 0x40000020a0000048ull, true},
        Material{"animated fire atlas", true, 0x0000002080000038ull, false},
        Material{"fire coals", true, 0x0000002180000010ull, false},
        Material{"falloff only", true, static_cast<std::uint64_t>(Flag::kFalloff), true},
        Material{"soft effect only", true, static_cast<std::uint64_t>(Flag::kSoftEffect), true},
        Material{"ordinary lighting", false, 0x40000030e0000058ull, false},
    };
    for (const auto& material : materials)
    {
        const Flags flags{static_cast<Flag>(material.flags)};
        Require(ws::UnsupportedEffectFades(material.effect, flags.any(Flag::kFalloff),
                                           flags.any(Flag::kSoftEffect)) == material.omit,
                material.name);
    }
    Require(ws::UnsupportedRefraction(true, false) && ws::UnsupportedRefraction(false, true) &&
                !ws::UnsupportedRefraction(false, false),
            "heat-distortion exclusion changed");
}

// Check terrain and static roof materials while preserving authored two-sided surfaces.
void CheckThinSurfaceSidedness()
{
    using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
    using Flags = decltype(RE::BSShaderProperty::flags);
    // Both stock market roof meshes use these shader and alpha-property flags.
    const Flags flags{static_cast<Flag>(0x0000802182400300ull)};
    constexpr std::uint16_t alphaFlags = 0x12ec;
    const bool roofAlphaTest = (alphaFlags & (1 << 9)) != 0;
    Require(!flags.any(Flag::kTreeAnim) && roofAlphaTest,
            "the captured roofs no longer exercise static cutout geometry");
    Require(ws::CullSceneryBackFaces(true, flags.any(Flag::kTreeAnim), roofAlphaTest,
                                     flags.any(Flag::kTwoSided)),
            "a static cutout roof still renders its opposing underside");
    for (const bool wind : {false, true})
    {
        for (const bool alphaTest : {false, true})
        {
            Require(!ws::CullSceneryBackFaces(true, wind, alphaTest, true),
                    "an explicitly two-sided lighting material lost its back face");
            Require(!ws::CullSceneryBackFaces(false, wind, alphaTest, false),
                    "an effect material inherited lighting-material culling");
        }
    }
    Require(!ws::CullSceneryBackFaces(true, false, false, false),
            "ordinary opaque scenery lost its two-sided replay");
    Require(ws::CullSceneryBackFaces(true, true, false, false),
            "a wind material lost its original back-face culling");
    Require(ws::CullSceneryBackFaces(true, false, false, false, true),
            "opaque terrain retained the back faces that enclose detailed mountains");
    Require(!ws::CullSceneryBackFaces(true, false, false, true, true),
            "explicitly two-sided landscape lost its back face");
    Require(!ws::CullSceneryBackFaces(false, false, false, false, true),
            "landscape classification enabled lighting culling on an effect surface");
}

// Separate object LOD proxies from normal scenery.
void CheckProxyClassification()
{
    Require(!(!ws::ClipHostProxy(true, true) || ws::ClipHostProxy(true, false) ||
              ws::ClipHostProxy(false, true) || ws::ClipHostProxy(false, false) ||
              !ws::IsObjectLODProxy(true, false, "textures/custom/atlas.dds") ||
              !ws::IsObjectLODProxy(false, false, "Textures\\LOD\\BuildingAtlas.dds") ||
              !ws::IsObjectLODProxy(false, false, "lod/custom.dds") ||
              ws::IsObjectLODProxy(false, false, "textures/architecture/wood.dds") ||
              ws::IsObjectLODProxy(false, false, "textures/clod/dirt.dds") ||
              ws::IsObjectLODProxy(false, false, "textures/blood.dds") ||
              ws::IsObjectLODProxy(true, true, "textures/lod/terrain.dds")),
            "Object-LOD classification erased ordinary scenery/terrain or lost a proxy");
}

// Check index ranges for the currently visible mesh segments.
void CheckVisibleRanges()
{
    // A visible distant section shares an index buffer with a hidden, nearer
    // low-detail wall. The latter must not cover the detailed wall in a window.
    std::array<RE::SegmentData, 3> segments{{{0, 2, 1, 6, 1}, {6, 2, 0, 2, 1}, {12, 2, 1, 0, 0}}};
    using Type = RE::BSGeometry::Type;
    for (const auto type : {Type::kSubIndexTriShape, Type::kSubIndexLandTriShape})
    {
        Require(ws::UsesSegmentedIndices(type), "segmented scenery would draw its full index buffer");
        const auto ranges = ws::VisibleSegments(std::span<const RE::SegmentData>(segments), 18, false);
        Require(ranges && ranges->size() == 2 && (*ranges)[0].first == 0 && (*ranges)[0].count == 6 &&
                    (*ranges)[1].first == 12 && (*ranges)[1].count == 6,
                "Hidden LOD sections reappeared or stale coalesced visibility was used");
    }
    Require(!ws::UsesSegmentedIndices(Type::kTriShape) && !ws::UsesSegmentedIndices(Type::kLODMultiIndexTriShape),
            "a non-segmented shape would be read as segmented geometry");
    segments[1].unkFlags = 1;
    const auto merged = ws::VisibleSegments(std::span<const RE::SegmentData>(segments), 18, false);
    Require(!(!merged || merged->size() != 1 || merged->front().count != 18),
            "adjacent ranges did not merge");
    segments[2].unkTriCount = 0xffffffff;
    Require(!(ws::VisibleSegments(std::span<const RE::SegmentData>(segments), 18, false)),
            "invalid triangle range was accepted");
    segments[0].unkFlags = 0;
    const auto hidden = ws::VisibleSegments(std::span<const RE::SegmentData>(segments), 18, true);
    Require(!(!hidden || !hidden->empty()), "hidden geometry became visible");
    segments[0].unkFlags = 1;
    const auto whole = ws::VisibleSegments(std::span<const RE::SegmentData>(segments), 18, true);
    Require(!(!whole || whole->size() != 1 || whole->front().count != 18), "whole geometry range changed");
    // The engine's whole-mesh visibility fast path initializes the coalesced cache directly.
    // Authored flags can remain inactive while this clean cache is the submitted draw.
    const std::array<RE::SegmentData, 2> wholeCache{{{0, 0, 0, 6, 1}, {0, 0, 0, 0, 0}}};
    const auto cached = ws::VisibleSegments(std::span<const RE::SegmentData>(wholeCache), 18, false, false);
    Require(cached && cached->size() == 1 && cached->front().first == 0 && cached->front().count == 18,
            "a valid whole-mesh visibility cache lost the distant mountain mesh");
    const auto dirty = ws::VisibleSegments(std::span<const RE::SegmentData>(wholeCache), 18, false, true);
    Require(dirty && dirty->empty(), "a dirty cache overrode newly authored hidden segments");
    const std::array<RE::SegmentData, 3> coalesced{{{0, 2, 1, 4, 1}, {6, 2, 1, 2, 0}, {12, 2, 0, 2, 0}}};
    const auto nativeRanges =
        ws::VisibleSegments(std::span<const RE::SegmentData>(coalesced), 18, false, false);
    Require(nativeRanges && nativeRanges->size() == 1 && nativeRanges->front().count == 12,
            "clean coalesced caches duplicated merged ranges or exposed hidden segments");
}

// Select the correct index range for each mesh LOD.
void CheckMeshLOD()
{
    constexpr std::array<std::uint32_t, 3> lodCounts{2, 3, 1};
    const auto single = ws::MeshLODRange(lodCounts, 0x81, 18), prefix = ws::MeshLODRange(lodCounts, 2, 18);
    Require(!(!single || single->first != 6 || single->count != 9 || !prefix || prefix->first ||
              prefix->count != 15 || ws::MeshLODRange(lodCounts, 0x83, 18) ||
              ws::MeshLODRange(lodCounts, 3, 17)),
            "mesh LOD selection changed");
}

// Transform building bounds into the window view.
void CheckHostBounds()
{
    auto placement = ws::Mat4::Identity();
    const float angle = .61f, scale = 1.75f;
    placement.m[0][0] = placement.m[1][1] = std::cos(angle) * scale;
    placement.m[0][1] = -std::sin(angle) * scale;
    placement.m[1][0] = std::sin(angle) * scale;
    placement.m[2][2] = scale;
    placement.m[0][3] = 30000;
    placement.m[1][3] = -5000;
    placement.m[2][3] = 200;
    const auto volume = ws::MakeHostVolume(placement, {-100, -200, -50}, {100, 200, 300}, 0);
    const auto portal = ws::ExteriorToInterior({500, 600, 700}, .2f, {30000, -5000, 200}, 1.3f, 0, 1.2f);
    ws::Mat4 inversePortal{};
    Require(!(!ws::Inverse(portal, inversePortal)), "portal inverse failed");
    const ws::HostVolume mapped{volume.worldToBox * inversePortal, true};
    Require(!(!volume.valid || !volume.Contains(ws::Transform(placement, {0, 0, 0})) ||
              !volume.Contains(ws::Transform(placement, {99, 199, 299})) ||
              volume.Contains(ws::Transform(placement, {101, 0, 0})) ||
              volume.Contains(ws::Transform(placement, {0, 201, 0})) ||
              volume.Contains(ws::Transform(placement, {0, 0, 301})) ||
              !mapped.Contains(ws::Transform(portal, ws::Transform(placement, {0, 0, 0}))) ||
              mapped.Contains(ws::Transform(portal, ws::Transform(placement, {101, 0, 0}))) ||
              ws::MakeHostVolume(ws::Mat4{}, {-1, -1, -1}, {1, 1, 1}).valid ||
              ws::MakeHostVolume(placement, {0, 0, 0}, {0, 1, 1}).valid ||
              ws::HostVolume{}.Contains({0, 0, 0})),
            "Host volume lost rotation, scale, translation, outside scenery, or safe invalid-bound handling");
    const float outsideDistance = volume.DistanceSquared(ws::Transform(placement, {110, 220, 300}));
    Require(
        !(volume.DistanceSquared(ws::Transform(placement, {0, 0, 0})) != 0 ||
          std::abs(outsideDistance - 500 * scale * scale) > .5f || // Float transforms at 30000 world units.
          std::isfinite(ws::HostVolume{}.DistanceSquared({0, 0, 0}))),
        "Host-box distance lost reference rotation/scale or invalid-bound handling: ");
}

// Match entrances to supported building bounds.
void CheckHostSelection()
{
    // An elongated inn's entrance is far from its bound center. A nearby
    // building has a closer sphere center, but its actual box misses the door.
    struct Shell
    {
        unsigned owner;
        ws::Vec3 center;
        float radius;
        ws::HostVolume volume;
    };
    const auto box = [](ws::Vec3 low, ws::Vec3 high)
    { return ws::MakeHostVolume(ws::Mat4::Identity(), low, high, 0); };
    std::array<Shell, 3> shells{{{1, {0, 800, 0}, 1000, box({-200, -10, -200}, {200, 1610, 200})},
                                 {2, {300, 0, 0}, 500, box({200, -200, -200}, {400, 200, 200})},
                                 {3, {0, 0, 0}, 500, {}}}};
    const auto host = [&](ws::Vec3 door) { return ws::FindHost(std::span<const Shell>(shells), door); };
    Require(!(host({0, 0, 0}) != 1 || host({300, 0, 0}) != 2 || host({5000, 0, 0}) != 0),
            "entrance host selection changed");
    std::reverse(shells.begin(), shells.end());
    Require(!(host({0, 0, 0}) != 1), "host selection depends on iteration order");
    // Invalid OBND still permits the conservative legacy sphere fallback.
    shells[1].volume = {};
    shells[2].volume = {};
    Require(!(host({0, 0, 0}) != 3), "invalid bounds lost sphere fallback");
}

// Resolve ownership where adjacent cellar bounds overlap.
void CheckAmbiguousCellarDoorHost()
{
    struct Shell
    {
        unsigned owner;
        ws::Vec3 center;
        float radius;
        ws::HostVolume volume;
    };
    const auto box = [](ws::Vec3 low, ws::Vec3 high)
    { return ws::MakeHostVolume(ws::Mat4::Identity(), low, high, 0); };
    std::vector<Shell> shells{{10, {-500, 0, 500}, 2000, box({-1000, -1200, -600}, {1000, 1000, 1600})},
                              {11, {-1200, 400, 400}, 1600, box({-1500, 100, -500}, {-850, 800, 1400})},
                              {20, {1000, 0, 0}, 1700, box({800, -600, -200}, {2600, 600, 1500})}};
    const std::array<ws::Vec3, 4> doors{{{0, -1190, 0}, {940, 0, -100}, {2400, 0, 0}, {2300, 500, -100}}};
    const std::array<unsigned, 4> cells{100, 100, 200, 200}, expected{10, 10, 20, 20};
    Require(shells[0].volume.DistanceSquared(doors[1]) == 0 &&
                shells[2].volume.DistanceSquared(doors[1]) == 0 &&
                ws::Distance2(shells[2].center, doors[1]) < ws::Distance2(shells[0].center, doors[1]),
            "cellar fixture no longer reproduces overlapping containment and the misleading bound centre");
    Require(std::abs(shells[0].volume.SideDistanceSquared(doors[1]) - 3600) < .1f,
            "door-to-facade distance includes the cellar floor instead of the vertical side");
    const auto verify = [&](const auto& points)
    {
        std::vector<ws::HostEntrance> entrances;
        for (size_t i = 0; i < points.size(); ++i)
        {
            const auto owner = ws::FindHost(std::span<const Shell>(shells), points[i]);
            Require(owner == expected[i],
                    "an ambiguous cellar door claimed the independently entered neighbor");
            entrances.push_back({owner, cells[i]});
        }
        std::vector<unsigned> owners;
        for (const auto i : ws::ConnectedHostShells(std::span<const Shell>(shells), 10u, entrances, 100))
        {
            owners.push_back(shells[i].owner);
        }
        std::sort(owners.begin(), owners.end());
        Require(owners == std::vector<unsigned>({10, 11}),
                "a misassociated secondary entrance merged the neighboring building");
    };
    verify(doors);
    const auto pose = ws::ExteriorToInterior({50000, -70000, 2000}, .7f, {}, 0, 0, 1.7f);
    ws::Mat4 inverse{};
    Require(ws::Inverse(pose, inverse), "cellar test pose is singular");
    for (auto& shell : shells)
    {
        shell.volume.worldToBox = shell.volume.worldToBox * inverse;
        shell.center = ws::Transform(pose, shell.center);
        shell.radius *= 1.7f;
    }
    auto moved = doors;
    for (auto& point : moved)
    {
        point = ws::Transform(pose, point);
    }
    std::reverse(shells.begin(), shells.end());
    verify(moved);
}
// Keep separately entered buildings out of the same window mapping.
void CheckIndependentBuildingEntrances()
{
    struct Shell
    {
        unsigned owner;
        ws::HostVolume volume;
    };
    const auto box = [](ws::Vec3 low, ws::Vec3 high)
    { return ws::MakeHostVolume(ws::Mat4::Identity(), low, high, 0); };
    std::vector<Shell> shells{
        {10, box({-500, -700, 0}, {500, 700, 1200})}, {11, box({-900, 200, 0}, {-400, 700, 800})},
        {12, box({400, -300, 1000}, {600, 0, 1800})}, {20, box({450, 400, 0}, {1000, 1100, 1500})},
        {21, box({850, 900, 0}, {1400, 1600, 1500})}, {22, box({450, -500, 0}, {1300, 400, 1200})},
        {23, box({950, 1000, 0}, {1400, 1500, 1200})}};
    std::vector<ws::HostEntrance> entrances{{10, 100}, {20, 200}, {21, 201}, {22, 202}};
    Require(ws::ConnectedHostShells(std::span<const Shell>(shells), 10u).size() == 7,
            "ownership fixture no longer reproduces the overlapping-neighbor chain");
    const auto verify = [&]
    {
        std::vector<unsigned> owners;
        for (const auto i : ws::ConnectedHostShells(std::span<const Shell>(shells), 10u, entrances, 100))
        {
            owners.push_back(shells[i].owner);
        }
        std::sort(owners.begin(), owners.end());
        Require(owners == std::vector<unsigned>({10, 11, 12}),
                "an independently entered building or its chained annex joined the host");
    };
    verify();
    const auto pose = ws::ExteriorToInterior({50000, -70000, 2000}, .7f, {}, 0, 0, 1.5f);
    ws::Mat4 inverse{};
    Require(ws::Inverse(pose, inverse), "ownership test pose is singular");
    for (auto& shell : shells)
    {
        shell.volume.worldToBox = shell.volume.worldToBox * inverse;
    }
    std::reverse(shells.begin(), shells.end());
    std::reverse(entrances.begin(), entrances.end());
    verify();
    // One exterior shell can legitimately contain several interiors. A door
    // into the current interior is positive ownership evidence for that shell.
    entrances.push_back({20, 100});
    const auto shared = ws::ConnectedHostShells(std::span<const Shell>(shells), 10u, entrances, 100);
    Require(std::any_of(shared.begin(), shared.end(), [&](size_t i) { return shells[i].owner == 20; }),
            "a shared shell's own entrance was ignored");
}
// Retain skyline draws and broad structure geometry within the capture limit.
void CheckCaptureOrder()
{
    // A two-draw budget previously filled with nearby clutter and lost mountains.
    struct Candidate
    {
        bool distant;
        float distance;
    };
    std::array<Candidate, 4> candidates{{{false, 1}, {false, 2}, {true, 100000}, {true, 50000}}};
    std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b)
              { return ws::CaptureBefore(a.distant, a.distance, b.distant, b.distance); });
    Require(!(!candidates[0].distant || !candidates[1].distant || candidates[0].distance != 50000 ||
              candidates[2].distance != 1),
            "Loaded skyline lost priority under a capped draw budget");
    Require(ws::IsExteriorStructure("architecture/example/house.nif", 400) &&
                ws::IsExteriorStructure("meshes/dungeons/example/tower.nif", 600) &&
                ws::IsExteriorStructure("custom/large-mod-asset.nif", 1000) &&
                !ws::IsExteriorStructure("meshes/lod/city-proxy.nif", 2000) &&
                !ws::IsExteriorStructure("architecture/example/bench.nif", 80),
            "structural coverage did not distinguish buildings, custom landmarks and small clutter");
}

// Distinguish ordinary triangle geometry from dynamic and instanced formats.
void CheckGeometryTypes()
{
    using Type = RE::BSGeometry::Type;
    using Set = RE::BSGeometry::BSGeometryTypeSet;
    // Reproduce the actual failing CommonLib call using its real enum/wrapper.
    const Set ordinary{Type::kTriShape};
    Require(!(!ordinary.any(Type::kDynamicTriShape, Type::kMultiStreamInstanceTriShape)),
            "Regression precondition changed: inspect the CommonLib geometry discriminator");
    for (const auto type : {Type::kTriShape, Type::kMeshLODTriShape, Type::kLODMultiIndexTriShape,
                            Type::kMultiIndexTriShape, Type::kSubIndexTriShape, Type::kSubIndexLandTriShape})
    {
        Require(!(ws::RequiresSeparateGeometryPipeline(Set{type}.get())),
                "A static geometry type was rejected as dynamic or instanced");
    }
    for (const auto type : {Type::kDynamicTriShape, Type::kMultiStreamInstanceTriShape})
    {
        Require(!(!ws::RequiresSeparateGeometryPipeline(Set{type}.get())),
                "Unsupported dynamic/instanced geometry was accepted");
    }
}
} // namespace
// Run the scene capture and geometry regression cases.
int main()
{
    return test::Run({
        {"reference geometry eligibility", CheckReferenceGeometryEligibility},
        {"editor marker flags", CheckEditorMarkers},
        {"independent terrain, object and tree LOD roots", CheckIndependentLODRoots},
        {"optional VR terrain-manager LOD globals", CheckOptionalVRTerrainLODGlobals},
        {"packed distant-tree instance transforms", CheckDistantTreeInstances},
        {"app culling and animated static roots", CheckExteriorDetailVisibility},
        {"unsupported atmospheric fades and supported flames", CheckUnsupportedEffectFades},
        {"terrain, static cutout roof and authored material sidedness", CheckThinSurfaceSidedness},
        {"CheckProxyClassification", CheckProxyClassification},
        {"CheckVisibleRanges", CheckVisibleRanges},
        {"CheckMeshLOD", CheckMeshLOD},
        {"CheckHostBounds", CheckHostBounds},
        {"CheckHostSelection", CheckHostSelection},
        {"ambiguous cellar door host and ownership", CheckAmbiguousCellarDoorHost},
        {"independent entrance ownership across overlapping shells", CheckIndependentBuildingEntrances},
        {"CheckCaptureOrder", CheckCaptureOrder},
        {"CheckGeometryTypes", CheckGeometryTypes},
    });
}
