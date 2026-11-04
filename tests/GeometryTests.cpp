#include "TestSupport.h"
#include <RE/Skyrim.h>
#include "geometry/GeometryPolicy.h"
#include "geometry/HostGeometry.h"
#include "geometry/GeometryRanges.h"
#include <iostream>
#include <algorithm>
#include <array>

using test::Require;
namespace
{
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

void CheckVisibleRanges()
{
    // A visible distant section shares an index buffer with a hidden, nearer
    // low-detail wall. The latter must not cover the detailed wall in a window.
    std::array<RE::SegmentData, 3> segments{{{0, 2, 1, 6, 1}, {6, 2, 0, 2, 1}, {12, 2, 1, 0, 0}}};
    const auto ranges = ws::VisibleSegments(std::span<const RE::SegmentData>(segments), 18, false);
    Require(!(!ranges || ranges->size() != 2 || (*ranges)[0].first != 0 || (*ranges)[0].count != 6 ||
              (*ranges)[1].first != 12 || (*ranges)[1].count != 6),
            "Hidden LOD sections reappeared or stale coalesced visibility was used");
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
}

void CheckMeshLOD()
{
    constexpr std::array<std::uint32_t, 3> lodCounts{2, 3, 1};
    const auto single = ws::MeshLODRange(lodCounts, 0x81, 18), prefix = ws::MeshLODRange(lodCounts, 2, 18);
    Require(!(!single || single->first != 6 || single->count != 9 || !prefix || prefix->first ||
              prefix->count != 15 || ws::MeshLODRange(lodCounts, 0x83, 18) ||
              ws::MeshLODRange(lodCounts, 3, 17)),
            "mesh LOD selection changed");
}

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
}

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
int main()
{
    return test::Run({
        {"CheckProxyClassification", CheckProxyClassification},
        {"CheckVisibleRanges", CheckVisibleRanges},
        {"CheckMeshLOD", CheckMeshLOD},
        {"CheckHostBounds", CheckHostBounds},
        {"CheckHostSelection", CheckHostSelection},
        {"CheckCaptureOrder", CheckCaptureOrder},
        {"CheckGeometryTypes", CheckGeometryTypes},
    });
}
