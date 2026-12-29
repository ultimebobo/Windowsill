// Exercise window correspondence, facade estimates, and their render transforms.
#include "TestSupport.h"
#include "rendering/WindowRenderBounds.h"
#include "windows/FacadeMapping.h"
#include "windows/WindowFacadeClamp.h"
#include "fixtures/CurvedGlassGeometry.h"
#include <set>
#include <cstring>
using namespace ws;
using test::Require;
namespace
{
// Compare world positions to the fixture's tolerance.
void Equal(Vec3 a, Vec3 b)
{
    Require(Distance2(a, b) < .01f, "window coordinates differ");
}
// Create a standard upright window surface for correspondence fixtures.
WindowSurface Surface(Vec3 center, Vec3 normal = {0, 1, 0})
{
    return {center, normal, 100, 200, 112, {}};
}
// Verify splitting across UV seams, disconnected panes, and corners.
void CheckSplit()
{
    // Two coplanar windows share one material; UV seams duplicate vertices on
    // the first window, and a third opening turns around the facade corner.
    const std::vector<Vec3> vertices{{0, 0, 0},     {100, 0, 0},   {100, 0, 200}, {0, 0, 0},
                                     {100, 0, 200}, {0, 0, 200},   {300, 0, 0},   {400, 0, 0},
                                     {400, 0, 200}, {300, 0, 200}, {400, 100, 0}, {400, 100, 200}};
    const std::vector<std::uint16_t> indices{0, 1, 2, 3, 4, 5, 6, 7, 8, 6, 8, 9, 7, 10, 11, 7, 11, 8};
    const std::vector<IndexRange> ranges{{0, 18}};
    const auto windows = SplitWindowSurfaces(vertices, indices, ranges);
    Require(windows.size() == 3, "combined window mesh lost disconnected panes, UV seams, or facade corner");
    std::set<unsigned> retained;
    for (const auto& window : windows)
    {
        Require(std::abs(window.width - 100) < .01f && std::abs(window.height - 200) < .01f,
                "surface bounds include another window");
        for (const auto range : window.ranges)
        {
            for (unsigned i = range.first; i < range.first + range.count; ++i)
            {
                Require(retained.insert(i).second, "a triangle belongs to multiple windows");
            }
        }
    }
    Require(retained.size() == indices.size(), "window triangles were lost");
    const auto hidden = SplitWindowSurfaces(vertices, indices, std::vector<IndexRange>{{6, 6}});
    Require(hidden.size() == 1, "hidden index ranges reappeared in window mapping");
    Equal(hidden[0].center, {350, 0, 100});
    auto invalid = indices;
    invalid[0] = 65535;
    Require(SplitWindowSurfaces(vertices, invalid, ranges).empty(), "invalid index accepted");
    auto badVertices = vertices;
    badVertices[0].x = std::numeric_limits<float>::quiet_NaN();
    Require(SplitWindowSurfaces(badVertices, indices, ranges).empty(), "invalid position accepted");
    Require(SplitWindowSurfaces(vertices, indices, std::vector<IndexRange>{{17, 3}}).empty(),
            "invalid range accepted");
    const std::vector<Vec3> warped{{0, 0, 0}, {80, 0, 0}, {80, 12, 180}, {0, 12, 180}};
    const std::vector<std::uint16_t> quad{0, 1, 2, 0, 2, 3};
    const std::vector<IndexRange> whole{{0, 6}};
    Require(SplitWindowSurfaces(warped, quad, whole).empty() &&
                SplitWindowSurfaces(warped, quad, whole, {}, true).size() == 1,
            "warped framing was lost or structural tolerance changed glass classification");
}
// Retain every mask-confirmed triangle of slightly warped, faceted glass.
void CheckWarpedGlass()
{
    using namespace test::curvedGlass;
    const std::vector<IndexRange> ranges{{0, unsigned(indices.size())}};
    const auto selected = WindowGlassTriangles(uv, indices, [](float u, float v)
                                               { return u > .5f && u < 1 && v > 0 && v < .5f; });
    const auto surfaces = SplitWindowSurfaces(vertices, indices, ranges, selected);
    std::set<unsigned> retained;
    for (const auto& surface : surfaces)
    {
        for (const auto range : surface.ranges)
        {
            for (unsigned first = range.first; first < range.first + range.count; first += 3)
            {
                Require(retained.insert(first / 3).second, "Curved pane triangle rendered twice");
            }
        }
    }
    Require(retained.size() == indices.size() / 3, "Warped glass lost entire opaque-looking pane sections");
    // Confirmed material does not make steep or horizontal geometry into a facade.
    const std::vector<Vec3> sloped{{0, 0, 0}, {80, 0, 0}, {80, 40, 180}, {0, 40, 180}};
    const std::vector<std::uint16_t> quad{0, 1, 2, 0, 2, 3};
    Require(
        SplitWindowSurfaces(sloped, quad, std::vector<IndexRange>{{0, 6}}, std::vector<std::uint8_t>{1, 1})
            .empty(),
        "Material evidence promoted a steep surface to upright glass");
}
// Verify exterior camera alignment, scale, parallax, and facade clipping.
void CheckViewpoint()
{
    const auto outside = Surface({50000, -70000, 2300});
    const auto inside = Surface({-200, 100, 400}, {1, 0, 0});
    auto door = Mat4::Identity();
    door.m[0][0] = door.m[1][1] = 0;
    door.m[0][1] = 1;
    door.m[1][0] = -1;
    const auto portal = WindowPortal(inside, outside, door, 2);
    Equal(Transform(portal, outside.center), inside.center);
    Equal(WindowUnit(TransformDirection(portal, outside.normal)), inside.normal);
    Equal(TransformDirection(portal, {0, 0, 1}), {0, 0, 2});
    Mat4 inverse{};
    Require(Inverse(portal, inverse), "window portal not invertible");
    // The eye maps just behind the outdoor opening, rather than behind the
    // solid facade implied by the entrance-based layout. Sideways movement
    // moves the exterior eye continuously at the configured world scale.
    Equal(Transform(inverse, inside.center + Vec3{-200, 0, 0}), outside.center + Vec3{0, -100, 0});
    Equal(Transform(inverse, inside.center + Vec3{-200, 40, 0}), outside.center + Vec3{-20, -100, 0});
    const auto flippedInside = Surface(inside.center, {-1, 0, 0});
    const auto flippedOutside = Surface(outside.center, {0, -1, 0});
    const auto flipped = WindowPortal(flippedInside, flippedOutside, door, 2);
    Equal(Transform(flipped, outside.center + Vec3{0, -100, 0}), inside.center + Vec3{-200, 0, 0});

    const auto fitted = UprightWindowPortal(inside.center, outside.center, {-1, 0, 0}, outside.normal, 2);
    const std::array layers{
        Surface(outside.center + Vec3{0, 48, 0}),
        Surface(outside.center + Vec3{200, 55, 0}),
        Surface(outside.center + Vec3{0, 60, 0}, {1, 0, 0}),
        Surface(outside.center + Vec3{0, 100, 0})};
    const float front = WindowFrontDepth(outside, layers);
    Require(std::abs(front - 48) < .01f, "window clearance included another facade or missed the outer trim");
    Require(Inverse(fitted, inverse), "exterior view portal not invertible");
    for (const float roomDistance : {30.f, 200.f})
    {
        const auto eye = inside.center + Vec3{roomDistance, 40, 20};
        Equal(Transform(inverse, eye), outside.center + Vec3{20, -roomDistance / 2, 10});
    }
    const auto [x, y, z, offset] = WindowExteriorClipPlane(fitted, inside.center, inside.normal, front + 4);
    // Evaluate the plane at a given distance beyond the exterior glass.
    const auto distanceToPlane = [&](float distance)
    {
        const auto point = Transform(fitted, outside.center + Vec3{0, distance, 0});
        return WindowDot({x, y, z}, point) + offset;
    };
    Require(distanceToPlane(front) < 0 && std::abs(distanceToPlane(front + 4)) < .01f &&
                distanceToPlane(front + 8) > 0,
            "facade plane did not apply the measured clearance at the portal scale");
}
// Verify facade pairing across different scales and capture orders.
void CheckFacadePairs()
{
    const auto identity = Mat4::Identity();
    const auto host = MakeHostVolume(identity, {-500, -900, 0}, {500, 900, 1300}, 0);
    std::vector<WindowSurface> inside, outside;
    for (float side : {-1.f, 1.f})
    {
        for (float y : {-600.f, -200.f, 200.f, 600.f})
        {
            auto a = Surface({1400 * side, y * 3, 2200}, {-side, 0, 0});
            a.width = 250;
            a.height = 450;
            inside.push_back(a);
            auto b = Surface({400 * side, y, 800}, {side, 0, 0});
            b.width = 80;
            b.height = 160;
            outside.push_back(b);
        }
        for (float y : {-200.f, 200.f})
        {
            auto a = Surface({800 * side, y * 3, 100}, {-side, 0, 0});
            a.width = 200;
            a.height = 400;
            inside.push_back(a);
            auto b = Surface({550 * side, y, 100}, {side, 0, 0});
            b.width = 80;
            b.height = 160;
            outside.push_back(b);
        }
    }
    // Reordered geometry, three-times room spacing and independently sized
    // apertures: all eight must pair with their actual exterior side windows.
    std::reverse(outside.begin(), outside.end());
    const auto placements = AlignWindows(inside, outside, identity, host);
    std::set<int> used;
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Require(placements[i].valid && placements[i].matched && !placements[i].estimated,
                "scale mismatch prevented an exterior opening correspondence");
        Require(used.insert(placements[i].exterior).second, "an exterior opening was paired twice");
        const auto& target = outside[placements[i].exterior];
        Require(std::abs(target.center.y - inside[i].center.y / 3) < .01f &&
                    target.center.x * inside[i].center.x > 0 &&
                    std::abs(target.center.z - (inside[i].center.z > 1000 ? 800.f : 100.f)) < .01f,
                "facade matching swapped side, order, or floor");
        Mat4 inverse{};
        Require(Inverse(placements[i].portal, inverse), "matched portal inverse failed");
        Equal(Transform(inverse, inside[i].center), target.center);
        const float scale = WindowOpeningScale(inside[i], target);
        Equal(Transform(inverse, inside[i].center + Vec3{0, 30, 0}), target.center + Vec3{0, 30 / scale, 0});
        const Vec3 right{-inside[i].normal.y, inside[i].normal.x, 0};
        const auto edge = Transform(inverse, inside[i].center + Vec3{right.x * inside[i].width * .5f,
                                                                     right.y * inside[i].width * .5f,
                                                                     inside[i].height * .5f});
        Require(std::abs(edge.y - target.center.y) <= target.width * .5f + .01f &&
                    std::abs(edge.z - target.center.z) <= target.height * .5f + .01f,
                "matched aperture extends outside its exterior opening");
    }
    const auto exteriorPose = ExteriorToInterior({50000, -70000, 1000}, .8f, {}, 0);
    const auto interiorPose = ExteriorToInterior({1000, 2000, 300}, .2f, {}, 0, 0, 2);
    Mat4 undoExterior{};
    Require(Inverse(exteriorPose, undoExterior), "exterior pose inverse failed");
    auto rotatedInside = inside, rotatedOutside = outside;
    for (auto& a : rotatedInside)
    {
        a.center = Transform(interiorPose, a.center);
        a.normal = WindowUnit(TransformDirection(interiorPose, a.normal));
        a.width *= 2;
        a.height *= 2;
    }
    for (auto& a : rotatedOutside)
    {
        a.center = Transform(exteriorPose, a.center);
        a.normal = WindowUnit(TransformDirection(exteriorPose, a.normal));
    }
    const auto rotatedHost = MakeHostVolume(exteriorPose, {-500, -900, 0}, {500, 900, 1300}, 0);
    const auto rotated =
        AlignWindows(rotatedInside, rotatedOutside, interiorPose * undoExterior, rotatedHost);
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Mat4 inverse{};
        Require(rotated[i].matched && rotated[i].exterior == placements[i].exterior &&
                    Inverse(rotated[i].portal, inverse),
                "rotated or scaled facade changed correspondence");
        Equal(Transform(undoExterior, Transform(inverse, rotatedInside[i].center)),
              outside[rotated[i].exterior].center);
    }
}
// Verify that courtyard and outer walls retain their signed facing directions.
void CheckCourtyardNormals()
{
    const auto identity = Mat4::Identity();
    const auto host = MakeHostVolume(identity, {-1000, -1000, 0}, {1000, 1000, 1000}, 0);
    std::vector<WindowSurface> inside, outside;
    for (float side : {-1.f, 1.f})
    {
        for (bool courtyard : {false, true})
        {
            for (float along : {-240.f, 0.f, 240.f})
            {
                const float distance = courtyard ? 400.f : 1000.f;
                const Vec3 outward{courtyard ? -side : side, 0, 0};
                auto exterior = Surface({side * distance, along, 300}, outward);
                outside.push_back(exterior);
                auto interior = exterior;
                interior.center = {side * distance * 1.5f, along * 1.5f, 500};
                interior.normal = {-outward.x, 0, 0};
                interior.width *= 1.5f;
                interior.height *= 1.5f;
                inside.push_back(interior);
            }
        }
    }
    const auto mapped = AlignWindows(inside, outside, identity, host);
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Require(mapped[i].matched && mapped[i].exterior == static_cast<int>(i),
                "shape-context row matching confused courtyard and outer walls");
        Mat4 inverse{};
        Require(Inverse(mapped[i].portal, inverse), "courtyard portal is singular");
        const auto eye = Transform(inverse, inside[i].center + Vec3{inside[i].normal.x * 50, 0, 0});
        Require(WindowDot(eye - outside[i].center, outside[i].normal) < 0,
                "room-facing winding did not map behind its courtyard opening");
        Require(std::abs(mapped[i].portal.m[0][1]) < .001f && mapped[i].portal.m[0][0] > 0,
                "a global building centre or axis reflection flipped window orientation");
    }
}
// Keep each window on its own storey when the exterior has extra levels.
void CheckStoreysAndExtraTowerLevels()
{
    const auto identity = Mat4::Identity();
    const auto host = MakeHostVolume(identity, {-800, -500, 0}, {800, 500, 3200}, 0);
    std::vector<WindowSurface> inside, outside;
    for (float x : {-200.f, 200.f})
    {
        for (bool upper : {false, true})
        {
            auto a = Surface({x, 0, upper ? 800.f : 200.f}, {0, -1, 0});
            a.height = 300;
            inside.push_back(a);
            auto b = Surface({x * 2, 500, upper ? 1600.f : 400.f});
            b.height = 600;
            outside.push_back(b);
        }
    }
    for (float z : {2400.f, 2900.f})
    {
        outside.push_back(Surface({700, 0, z}, {1, 0, 0}));
    }
    WindowMatchReport report;
    const auto paired = AlignWindows(inside, outside, identity, host, Vec3{0, 0, 0}, &report);
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Require(paired[i].matched && paired[i].exterior == static_cast<int>(i),
                "unrelated tower windows shifted a ground/upper-storey correspondence");
        Require(paired[i].interiorFloor == paired[i].exteriorFloor, "a window crossed a storey boundary");
    }
    std::vector<WindowOpening> sillVariation{{Surface({0, 0, 200}), {0}},
                                             {Surface({200, 0, 230}), {1}},
                                             {Surface({400, 0, 250}), {2}},
                                             {Surface({0, 0, 900}), {3}}};
    const auto levels = WindowLevels(sillVariation, 0, true);
    Require(levels.size() == 2 && levels[0].openings.size() == 3,
            "small sill-height variations created spurious floor levels");
}
// Exercise matching on the exposed facade and estimates for missing openings.
void CheckExposedFacadeAndFallback()
{
    const auto identity = Mat4::Identity();
    const auto host = MakeHostVolume(identity, {-1200, -1000, 0}, {1200, 1000, 1600}, 0);
    std::vector<WindowSurface> inside, outside;
    for (float x : {-900.f, -300.f, 300.f, 900.f})
    {
        inside.push_back(Surface({x, 200, 900}, {0, -1, 0}));
    }
    for (float x : {-900.f, -300.f, 300.f, 900.f})
    {
        outside.push_back(Surface({x, 1000, 600}));
    }
    outside.push_back(Surface({-300, 350, 600}, {0, -1, 0}));
    outside.push_back(Surface({300, 350, 600}, {0, -1, 0}));
    outside.push_back(Surface({0, -1000, 600}, {0, -1, 0}));
    const auto placements = AlignWindows(inside, outside, identity, host);
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Mat4 inverse{};
        Require(placements[i].matched && placements[i].exterior < 4 && Inverse(placements[i].portal, inverse),
                "a recessed entrance window chose an inner parallel plane");
        Equal(Transform(inverse, inside[i].center), outside[placements[i].exterior].center);
    }
    const auto one = AlignWindows(inside, std::span(outside).first(1), identity, host);
    Require(std::count_if(one.begin(), one.end(), [](const auto& p) { return p.matched; }) == 1,
            "one exterior opening did not supply exactly one correspondence");
    std::set<int> positions;
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Mat4 inverse{};
        Require(one[i].valid && Inverse(one[i].portal, inverse),
                "extra interior window lost its facade render");
        const auto p = Transform(inverse, inside[i].center);
        Require(std::abs(p.y - 1000) < .01f, "an extra window looked behind the exterior facade");
        positions.insert(static_cast<int>(std::round(p.x)));
    }
    Require(positions.size() == inside.size(), "extra windows repeated one exterior view");
    const std::vector<WindowSurface> walls{
        Surface({4000, 0, 700}, {-1, 0, 0}), Surface({-4000, 0, 700}, {1, 0, 0}),
        Surface({0, 4000, 700}, {0, -1, 0}), Surface({0, -4000, 700}, {0, 1, 0})};
    const auto shell = AlignWindows(walls, {}, identity, host);
    for (size_t i = 0; i < walls.size(); ++i)
    {
        Mat4 inverse{};
        Require(shell[i].valid && shell[i].estimated && !shell[i].matched &&
                    Inverse(shell[i].portal, inverse),
                "missing outdoor glass removed a facade view");
        const auto p = Transform(host.worldToBox, Transform(inverse, walls[i].center));
        Require(std::abs(std::max(std::abs(p.x), std::abs(p.y)) - 1) < .01f,
                "shell-only view is behind the facade");
    }
    auto invalid = inside;
    invalid[0].center.x = std::numeric_limits<float>::quiet_NaN();
    Require(!AlignWindows(invalid, outside, identity, host)[0].valid,
            "invalid surface created a render portal");
    const auto entrance = ExteriorToInterior({200, 300, 0}, .5f, {1000, 500, 40}, 1, 0, 2);
    const auto entranceViews = AlignWindows(inside, {}, entrance);
    for (size_t i = 0; i < inside.size(); ++i)
    {
        const auto& view = entranceViews[i];
        Require(view.valid && view.estimated && !view.matched && !view.facadeSupported &&
                    view.method == WindowPlacementMethod::Entrance,
                "missing facade data dropped an eligible window");
        Equal(Transform(view.portal, {1000, 500, 40}), Transform(entrance, {1000, 500, 40}));
        Equal(TransformDirection(view.portal, {1, 0, 0}), TransformDirection(entrance, {1, 0, 0}));
    }
}
// Preserve the entrance-relative sill height when estimating a placement.
void CheckEntranceFallbackSill()
{
    const auto identity = Mat4::Identity();
    const auto host = MakeHostVolume(identity, {-1400, -900, 600}, {1400, 900, 3300}, 0);
    const Vec3 entrance{0, 900, 1000};
    std::vector<WindowSurface> inside{
        Surface({-400, 600, 1332}, {0, -1, 0}), Surface({400, 600, 1332}, {0, -1, 0}),
        Surface({1300, 600, 1332}, {0, -1, 0}), Surface({400, 600, 2300}, {0, -1, 0})};
    for (size_t i = 0; i < 3; ++i)
    {
        inside[i].height = 600;
    }
    const auto baseline = AlignWindows(inside, {}, identity, host);
    const auto placements = AlignWindows(inside, {}, identity, host, entrance);
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Mat4 previous{}, anchored{};
        Require(placements[i].estimated && Inverse(baseline[i].portal, previous) &&
                    Inverse(placements[i].portal, anchored),
                "shell fallback did not provide a usable estimate");
        const Vec3 sill = inside[i].center - Vec3{0, 0, inside[i].height * .5f};
        auto expected = Transform(previous, sill);
        if (i < 2)
        {
            Require(expected.z < entrance.z, "fixture does not reproduce a buried sill");
            expected.z = sill.z;
        }
        Equal(Transform(anchored, sill), expected);
        Equal(TransformDirection(anchored, {0, 0, 1}), TransformDirection(previous, {0, 0, 1}));
    }
}
// Verify that pane pieces and connected exterior shells are grouped correctly.
void CheckOpeningPiecesAndConnectedShells()
{
    const auto identity = Mat4::Identity();
    std::vector<WindowSurface> inside{Surface({-30, 0, 100}, {0, -1, 0}), Surface({30, 0, 100}, {0, -1, 0})};
    for (auto& s : inside)
    {
        s.width = 50;
        s.height = 160;
    }
    std::vector<WindowSurface> outside{Surface({-50, 500, 100}), Surface({50, 500, 100})};
    for (auto& s : outside)
    {
        s.width = 90;
        s.height = 240;
    }
    const auto openings = WindowOpenings(inside);
    Require(openings.size() == 1 && openings[0].pieces.size() == 2,
            "leading split one physical opening into independent matches");
    const auto paired = AlignWindows(inside, outside, identity);
    Require(paired[0].matched && paired[1].matched &&
                std::memcmp(&paired[0].portal, &paired[1].portal, sizeof(Mat4)) == 0,
            "glass sections of one physical opening received inconsistent portals");

    // Adjacent cupola bays can have nearly parallel faces and a shallow setback.
    const std::vector<WindowSurface> cupola{{{0, 0, 100}, {0, 1, 0}, 81, 182, 0, {}},
                                            {{102, 1, 100}, {.007f, .9999755f, 0}, 81, 182, 0, {}}};
    const auto bays = WindowOpenings(cupola);
    Require(bays.size() == 2 && bays[0].pieces == std::vector<size_t>{0} &&
                bays[1].pieces == std::vector<size_t>{1},
            "a pier between neighboring cupola windows was treated as leading");
    struct Shell
    {
        unsigned owner;
        HostVolume volume;
    };
    const std::array<Shell, 3> shells{
        {{10, MakeHostVolume(identity, {-604, -745, -160}, {663, 413, 1544}, 0)},
         {11, MakeHostVolume(identity, {-1472, 207, -160}, {1519, 1517, 2306}, 0)},
         {99, MakeHostVolume(identity, {1519, 207, -160}, {3000, 1517, 2306}, 0)}}};
    const auto connected = ConnectedHostShells(std::span<const Shell>(shells), 10u);
    Require(connected == std::vector<size_t>({0, 1}),
            "multipart building omitted its main hall or absorbed a touching neighbor");
    const auto merged = MergeHostVolume(shells[0].volume, shells[1].volume);
    Require(merged.Contains({1400, 1400, 1000}) && merged.Contains({0, -700, 0}),
            "combined facade bounds lost part of the building");
}
// Verify that UV decoding and mask coverage select only glazing.
void CheckGlassSelection()
{
    Require(WindowUVHalf(0x3c00) == 1 && WindowUVHalf(0xb800) == -.5f &&
                std::abs(WindowUVHalf(1) - std::ldexp(1.f, -24)) < 1e-12f &&
                !std::isfinite(WindowUVHalf(0x7c00)),
            "captured half-precision UVs were decoded incorrectly");
    const std::vector<UVPoint> uv{{.1f, .1f}, {.4f, .1f}, {.1f, .4f}, {.7f, .7f}, {.9f, .7f}, {.7f, .9f}};
    const std::vector<std::uint16_t> indices{0, 1, 2, 3, 4, 5};
    const auto glass = WindowGlassTriangles(uv, indices, [](float u, float v) { return u < .5f && v < .5f; });
    Require(glass == std::vector<std::uint8_t>({1, 0}), "opaque atlas trim became an exterior opening");
    const std::vector<Vec3> vertices{{0, 0, 0},   {100, 0, 0}, {0, 0, 200},
                                     {300, 0, 0}, {400, 0, 0}, {300, 0, 200}};
    const auto surfaces = SplitWindowSurfaces(vertices, indices, std::vector<IndexRange>{{0, 6}}, glass);
    Require(surfaces.size() == 1 && surfaces[0].ranges[0].count == 3,
            "opaque atlas trim survived surface splitting");
}
// Verify placement when a room spans only part of the exterior wing.
void CheckPartialWingCorrespondence()
{
    const auto identity = Mat4::Identity();
    const auto host = MakeHostVolume(identity, {-1500, -1300, 0}, {1500, 1300, 1200}, 0);
    std::vector<WindowSurface> inside, outside;
    std::vector<std::pair<size_t, size_t>> expected;
    const auto add = [&](Vec3 a, Vec3 b, Vec3 normal, bool assertPair)
    {
        const auto i = inside.size(), j = outside.size();
        inside.push_back(Surface(a, {-normal.x, -normal.y, 0}));
        outside.push_back(Surface(b, normal));
        if (assertPair)
        {
            expected.emplace_back(i, j);
        }
    };
    // A complete clerestory describes both wings. Only the near wing has
    // lower courtyard windows. These must use the first two courtyard slots,
    // not the two ends of that long exterior row or a short entrance facade.
    for (const auto [x, y] : std::array<std::pair<float, float>, 5>{
             {{0.f, -900.f}, {600.f, -600.f}, {3000.f, 300.f}, {3300.f, 600.f}, {3600.f, 900.f}}})
    {
        add({x, 0, 700}, {y, 500, 700}, {0, -1, 0}, true);
        add({x, 800, 700}, {y, 1100, 700}, {0, 1, 0}, false);
    }
    for (float x : {-300.f, 0.f})
    {
        outside.push_back(Surface({x, 500, 700}, {0, -1, 0}));
    }
    for (float x = -900; x <= 900; x += 300)
    {
        outside.push_back(Surface({x, 500, 200}, {0, -1, 0}));
        outside.push_back(Surface({x, 1100, 200}));
    }
    for (size_t i = 0; i < 2; ++i)
    {
        const auto courtyard = inside.size();
        inside.push_back(Surface({600.f * i, 0, 200}));
        expected.emplace_back(courtyard, 12 + 2 * i);
        const auto front = inside.size();
        inside.push_back(Surface({600.f * i, 800, 200}, {0, -1, 0}));
        expected.emplace_back(front, 13 + 2 * i);
    }
    // Sparse side windows sit between the courtyard and front walls. The
    // other wing has no interior; normalizing this two-window row alone would
    // incorrectly send its first pane to that uninhabited wing.
    for (float y : {-950.f, -650.f, -350.f, 350.f, 650.f, 950.f})
    {
        outside.push_back(Surface({-1350, y, 200}, {-1, 0, 0}));
    }
    const auto side = inside.size(), end = outside.size();
    inside.push_back(Surface({-150, 150, 200}, {1, 0, 0}));
    inside.push_back(Surface({-150, 650, 200}, {1, 0, 0}));
    expected.emplace_back(side, end - 2);
    expected.emplace_back(side + 1, end - 1);
    outside.push_back(Surface({0, -300, 200}, {0, -1, 0}));
    outside.push_back(Surface({600, -300, 200}, {0, -1, 0}));
    const auto verify = [&](const auto& a, const auto& b, const Mat4& door, const HostVolume& volume,
                            const std::vector<size_t>& order)
    {
        const auto paired = AlignWindows(a, b, door, volume);
        for (const auto [i, j] : expected)
        {
            Require(paired[i].matched && order[paired[i].exterior] == j,
                    "partial room row shifted a courtyard/front/side pane to another opening or wing");
            Mat4 inverse{};
            Require(Inverse(paired[i].portal, inverse), "partial row portal is singular");
            Equal(Transform(inverse, a[i].center), b[paired[i].exterior].center);
        }
    };
    std::vector<size_t> order(outside.size());
    std::iota(order.begin(), order.end(), 0);
    verify(inside, outside, identity, host, order);
    // The acceptance oracle is opening identity, also under independent world
    // poses, scale and shuffled discovery. It is not just a paired count.
    const auto exteriorPose = ExteriorToInterior({50000, -70000, 1000}, .7f, {}, 0);
    const auto interiorPose = ExteriorToInterior({2000, 3000, 400}, .2f, {}, 0, 0, 2);
    Mat4 undo{};
    Require(Inverse(exteriorPose, undo), "test pose is singular");
    for (auto& s : inside)
    {
        s.center = Transform(interiorPose, s.center);
        s.normal = WindowUnit(TransformDirection(interiorPose, s.normal));
        s.width *= 2;
        s.height *= 2;
    }
    for (auto& s : outside)
    {
        s.center = Transform(exteriorPose, s.center);
        s.normal = WindowUnit(TransformDirection(exteriorPose, s.normal));
    }
    std::reverse(outside.begin(), outside.end());
    std::reverse(order.begin(), order.end());
    verify(inside, outside, interiorPose * undo,
           MakeHostVolume(exteriorPose, {-1500, -1300, 0}, {1500, 1300, 1200}, 0), order);
}
// Keep an arch cap and its glazing together as one opening.
void CheckArchCapsShareOneOpening()
{
    std::vector<WindowSurface> inside, outside;
    for (float x : {0.f, 400.f})
    {
        inside.push_back({{x, 0, 330}, {0, -1, 0}, 175, 168, 0, {}});
        inside.push_back({{x + 3.5f, 0, 463}, {0, -1, 0}, 128, 40, 0, {}});
        inside.push_back({{x - 49, 0, 312}, {0, -1, 0}, 84, 133, 0, {}});
        outside.push_back({{x * .5f, 500, 253}, {0, 1, 0}, 88, 131, 0, {}});
        outside.push_back({{x * .5f + 7, 500, 325.5f}, {0, 1, 0}, 48, 13, 0, {}});
    }
    const auto openings = WindowOpenings(inside);
    Require(openings.size() == 2 && openings[0].pieces.size() == 3 && openings[1].pieces.size() == 3,
            "broad leading split a tapered arch cap from its physical opening");
    const auto paired = AlignWindows(inside, outside, Mat4::Identity());
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Require(paired[i].matched && paired[i].exterior == static_cast<int>((i / 3) * 2) &&
                    std::memcmp(&paired[i].portal, &paired[(i / 3) * 3].portal, sizeof(Mat4)) == 0,
                "an arch cap/body selected a different opening, storey or portal");
    }
    auto separate = inside;
    separate.push_back({{0, 0, 800}, {0, -1, 0}, 250, 40, 0, {}});
    Require(WindowOpenings(separate).size() == 3,
            "an independent clerestory was absorbed into the lower arch");
}
// Preserve doorway-local pairs alongside distant openings on the same plane.
void CheckEntranceAndDistantCoplanarRows()
{
    std::vector<WindowSurface> inside, outside;
    const auto pair = [&](Vec3 source, Vec3 target, Vec3 normal)
    {
        inside.push_back(Surface(source, {-normal.x, -normal.y, 0}));
        outside.push_back(Surface(target, normal));
    };
    pair({100, -150, 200}, {-800, -150, 200}, {-1, 0, 0});
    pair({100, 150, 200}, {-800, 150, 200}, {-1, 0, 0});
    for (float side : {-1.f, 1.f})
    {
        // An entrance segment and a distant wing share an interior plane,
        // while their exterior counterparts have different facade setbacks.
        pair({300, side * 400, 200}, {-500, side * 350, 200}, {0, side, 0});
        pair({600, side * 400, 200}, {-200, side * 350, 200}, {0, side, 0});
        pair({2200, side * 400, 200}, {1400, side * 600, 200}, {0, side, 0});
        pair({2500, side * 400, 200}, {1700, side * 600, 200}, {0, side, 0});
    }
    const auto verify = [&](const std::vector<WindowSurface>& a, const std::vector<WindowSurface>& b,
                            const Mat4& door, Vec3 entrance, const std::vector<size_t>& order,
                            const std::vector<size_t>& sources)
    {
        const auto placements = AlignWindows(a, b, door, {}, entrance);
        std::set<int> used;
        for (size_t i = 0; i < a.size(); ++i)
        {
            Require(placements[i].matched && order[placements[i].exterior] == sources[i] &&
                        used.insert(placements[i].exterior).second,
                    "entrance segment or distant coplanar wing selected another facade/opening");
        }
    };
    std::vector<size_t> order(outside.size());
    std::iota(order.begin(), order.end(), 0);
    auto sources = order;
    verify(inside, outside, Mat4::Identity(), {}, order, sources);
    const auto exteriorPose = ExteriorToInterior({50000, -70000, 1000}, .7f, {}, 0);
    const auto interiorPose = ExteriorToInterior({2000, 3000, 400}, .2f, {}, 0, 0, 2);
    Mat4 undo{};
    Require(Inverse(exteriorPose, undo), "entrance test pose is singular");
    for (auto& s : inside)
    {
        s.center = Transform(interiorPose, s.center);
        s.normal = WindowUnit(TransformDirection(interiorPose, s.normal));
        s.width *= 2;
        s.height *= 2;
    }
    for (auto& s : outside)
    {
        s.center = Transform(exteriorPose, s.center);
        s.normal = WindowUnit(TransformDirection(exteriorPose, s.normal));
    }
    std::reverse(outside.begin(), outside.end());
    std::reverse(order.begin(), order.end());
    std::reverse(inside.begin(), inside.end());
    std::reverse(sources.begin(), sources.end());
    verify(inside, outside, interiorPose * undo, Transform(exteriorPose, {}), order, sources);
}
// Keep recessed entrance windows on their own side of the courtyard.
void CheckRecessedCourtyardEntrance()
{
    std::vector<WindowSurface> inside, outside;
    for (float y : {-200.f, 0.f, 200.f})
    {
        inside.push_back(Surface({100, y, 200}, {1, 0, 0}));
        // A farther front facade has exactly the same window pattern. Pattern
        // similarity must not send a recessed doorway across its courtyard.
        outside.push_back(Surface({-900, y, 200}, {-1, 0, 0}));
    }
    for (float y : {-400.f, 400.f})
    {
        outside.push_back(Surface({-300, y, 200}, {-1, 0, 0}));
    }
    const auto verify = [&](const auto& a, const auto& b, const Mat4& door, Vec3 entrance, const Mat4& undo)
    {
        const auto placements = AlignWindows(a, b, door, {}, entrance);
        size_t paired = 0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            Mat4 inverse{};
            Require(placements[i].valid && Inverse(placements[i].portal, inverse),
                    "recessed courtyard entrance lost a view");
            const auto point = Transform(undo, Transform(inverse, a[i].center));
            Require(std::abs(point.x + 300) < .05f,
                    "doorway-local fit chose the front facade across the courtyard instead of its back wall");
            if (placements[i].matched)
            {
                ++paired;
                Require(std::abs(Transform(undo, b[placements[i].exterior].center).x + 300) < .05f,
                        "a courtyard pane used a more similar window on the remote front facade");
            }
        }
        Require(paired == 2, "recessed entrance did not preserve its two real courtyard openings");
    };
    verify(inside, outside, Mat4::Identity(), {}, Mat4::Identity());
    const auto exteriorPose = ExteriorToInterior({50000, -70000, 1000}, .7f, {}, 0);
    const auto interiorPose = ExteriorToInterior({2000, 3000, 400}, .2f, {}, 0, 0, 2);
    Mat4 undo{};
    Require(Inverse(exteriorPose, undo), "courtyard test pose is singular");
    for (auto& s : inside)
    {
        s.center = Transform(interiorPose, s.center);
        s.normal = WindowUnit(TransformDirection(interiorPose, s.normal));
        s.width *= 2;
        s.height *= 2;
    }
    for (auto& s : outside)
    {
        s.center = Transform(exteriorPose, s.center);
        s.normal = WindowUnit(TransformDirection(exteriorPose, s.normal));
    }
    std::reverse(inside.begin(), inside.end());
    std::reverse(outside.begin(), outside.end());
    verify(inside, outside, interiorPose * undo, Transform(exteriorPose, {}), undo);
}
// Keep sparse courtyard placements on the entrance side.
void CheckSparseCourtyardEntrance()
{
    const auto pane = [](Vec3 center, float facing)
    { return WindowSurface{center, {facing, 0, 0}, 66, 100, 0, {}}; };
    const std::vector<WindowSurface> inside{
        pane({80, -288, -32}, 1), pane({80, 288, -32}, 1), pane({690, -304, -32}, 1)};
    const std::vector<WindowSurface> outside{
        pane({-164, -304, 12}, -1), pane({-2640, -900, 35}, -1), pane({-2640, 900, 35}, -1)};
    const auto placements = AlignWindows(inside, outside, Mat4::Identity(), {}, Vec3{});
    for (size_t i = 0; i < 2; ++i)
    {
        const auto& p = placements[i];
        Mat4 inverse{};
        Require(p.valid && p.estimated && !p.matched && p.exterior == -1 && Inverse(p.portal, inverse),
                "entrance panes should estimate distinct views on the sparse courtyard wall");
        Equal(Transform(inverse, inside[i].center), {-164, inside[i].center.y, 12});
        Equal(WindowUnit(TransformDirection(inverse, {-1, 0, 0})), {-1, 0, 0});
    }
    Require(placements[2].matched && placements[2].exterior == 0,
            "the sparse courtyard fit took the side room's real opening");
}
// Verify correspondence and facing on angled entrance walls.
void CheckAngledEntranceOpening()
{
    const std::vector<WindowSurface> inside{
        {{430, 67, 72}, WindowUnit({-.766f, .643f, 0}), 54, 180, 0, {}},
        {{-173, 67, 72}, WindowUnit({.766f, .643f, 0}), 54, 180, 0, {}},
        {{200, 700, 72}, {0, -1, 0}, 54, 180, 0, {}}};
    const std::vector<WindowSurface> outside{
        {{299, 42, 37}, WindowUnit({.354f, -.935f, 0}), 41, 134, 0, {}},
        {{-156, 42, 37}, WindowUnit({-.354f, -.935f, 0}), 41, 134, 0, {}},
        {{200, 700, 37}, {0, 1, 0}, 41, 134, 0, {}}};
    const auto host = MakeHostVolume(Mat4::Identity(), {-1000, 0, 0}, {1000, 800, 450}, 0);
    const auto verify = [&](const std::vector<WindowSurface>& a, const std::vector<WindowSurface>& b,
                            const Mat4& door, const HostVolume& volume, Vec3 entrance, size_t adjacent)
    {
        const auto placements = AlignWindows(a, b, door, volume, entrance);
        Mat4 inverse{};
        Require(placements[0].matched && placements[0].exterior == static_cast<int>(adjacent) &&
                    Inverse(placements[0].portal, inverse),
                "angled entrance pane used the building bounds instead of the adjacent opening");
        Equal(Transform(inverse, a[0].center), b[adjacent].center);
        Equal(WindowUnit(TransformDirection(inverse, {-a[0].normal.x, -a[0].normal.y, 0})),
              WindowUnit(b[adjacent].normal));
        const auto baseline = AlignWindows(a, b, door, volume);
        for (size_t i = 1; i < a.size(); ++i)
        {
            Require(placements[i].exterior == baseline[i].exterior &&
                        std::memcmp(&placements[i].portal, &baseline[i].portal, sizeof(Mat4)) == 0,
                    "fixing the angled pane changed another window's view");
        }
    };
    verify(inside, outside, Mat4::Identity(), host, {}, 0);
    auto shuffled = outside;
    std::reverse(shuffled.begin(), shuffled.end());
    verify(inside, shuffled, Mat4::Identity(), host, {}, 2);
}
// Use structural framing to place windows on a circular facade.
void CheckCircularFraming()
{
    std::vector<WindowSurface> inside, frames;
    const Vec3 sourceCenter{2500, 3000, 800}, targetCenter{-500, 600, 1200};
    for (unsigned i = 0; i < 24; ++i)
    {
        const float angle = i * 6.283185308f / 24;
        const Vec3 normal{std::cos(angle), std::sin(angle), 0};
        inside.push_back(
            Surface(sourceCenter + Vec3{normal.x * 1000, normal.y * 1000, 0}, {-normal.x, -normal.y, 0}));
        frames.push_back(Surface(targetCenter + Vec3{normal.x * 500, normal.y * 500, 0}, normal));
    }
    // Reversed frame reveals and unrelated dormers cannot become extra drums.
    auto noise = frames;
    for (auto& s : noise)
    {
        s.normal = {-s.normal.x, -s.normal.y, 0};
    }
    noise.insert(noise.end(), frames.begin(), frames.end());
    noise.push_back(Surface({2500, 0, 2000}));
    const auto circles = CircularWindowFacades(noise);
    Require(circles.size() == 1 && circles[0].openings.size() == 24,
            "circular frame consensus accepted inward reveals or lost outward openings");
    Equal(circles[0].center, targetCenter);
    std::vector<FramedWindowCircle> framed{{circles[0], noise}};
    const auto host = MakeHostVolume(Mat4::Identity(), {-1500, -1500, 0}, {1500, 1500, 2400}, 0);
    // Cardinal dormers have the same storey as the drum and would previously
    // steal a few panes while the rest were projected onto unrelated box faces.
    const std::vector<WindowSurface> dormers{Surface({-1400, 0, 1200}, {-1, 0, 0}),
                                             Surface({1400, 0, 1200}, {1, 0, 0}), Surface({0, 1400, 1200}),
                                             Surface({0, -1400, 1200}, {0, -1, 0})};
    const auto paired = AlignWindows(inside, dormers, Mat4::Identity(), host, {}, nullptr, framed);
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Mat4 inverse{};
        Require(paired[i].valid && paired[i].estimated && !paired[i].matched &&
                    Inverse(paired[i].portal, inverse),
                "framed drum placement was mislabeled or missing");
        Equal(Transform(inverse, inside[i].center), frames[i].center);
        const auto eye = Transform(inverse, inside[i].center + inside[i].normal);
        Require(WindowDot(eye - frames[i].center, frames[i].normal) < 0,
                "drum eye crossed to the outdoor side of its frame");
    }
    auto anotherRoom = inside;
    anotherRoom.push_back(Surface(sourceCenter + Vec3{1000, 3000, 0}, {-1, 0, 0}));
    auto anotherOutside = dormers;
    anotherOutside.push_back(Surface(targetCenter + Vec3{500, 2500, 0}, {1, 0, 0}));
    const auto separate =
        AlignWindows(anotherRoom, anotherOutside, Mat4::Identity(), host, {}, nullptr, framed);
    Require(separate.back().valid && separate.back().matched && separate.back().exterior == 4,
            "a drum consumed another room's coplanar row or exterior opening");
    const std::vector<WindowSurface> box{frames[0], frames[6], frames[12], frames[18]};
    Require(CircularWindowFacades(box).empty(), "four box walls were classified as a circular drum");
    auto partial = std::vector<WindowSurface>(frames.begin(), frames.begin() + 8);
    Require(CircularWindowFacades(partial).empty(), "a partial arc invented a complete drum");
    auto sparse = frames;
    for (int i : {21, 15, 9, 3})
    {
        sparse.erase(sparse.begin() + i);
    }
    const auto sparseCircles = CircularWindowFacades(sparse);
    Require(sparseCircles.size() == 1, "a few missing frame planes lost the whole drum");
    const std::array<FramedWindowCircle, 1> sparseFramed{{{sparseCircles[0], sparse}}};
    const auto filled = AlignWindows(inside, dormers, Mat4::Identity(), host, {}, nullptr, sparseFramed);
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Mat4 inverse{};
        Require(filled[i].valid && Inverse(filled[i].portal, inverse), "sparse drum lost an interior view");
        Equal(Transform(inverse, inside[i].center), frames[i].center);
    }
    std::vector<WindowSurface> multipleInside, multipleFrames;
    std::vector<Vec3> multipleExpected;
    for (unsigned c = 0; c < 3; ++c)
    {
        const Vec3 sourceOffset{c == 1 ? 6000.f : 0.f, 0, c == 2 ? 2000.f : 0.f};
        const Vec3 targetOffset{c == 1 ? 3000.f : 0.f, 0, c == 2 ? 1000.f : 0.f};
        for (size_t i = 0; i < inside.size(); ++i)
        {
            auto s = inside[i], t = frames[i];
            s.center = s.center + sourceOffset;
            t.center = t.center + targetOffset;
            multipleInside.push_back(s);
            multipleFrames.push_back(t);
            multipleExpected.push_back(t.center);
        }
    }
    std::reverse(multipleFrames.begin(), multipleFrames.end());
    std::vector<FramedWindowCircle> multipleFramed;
    for (const auto& circle : CircularWindowFacades(multipleFrames))
    {
        multipleFramed.push_back({circle, multipleFrames});
    }
    Require(multipleFramed.size() == 3, "distinct wings or stacked drums were merged");
    const auto multiple = AlignWindows(multipleInside, {}, Mat4::Identity(), {}, {}, nullptr, multipleFramed);
    for (size_t i = 0; i < multipleInside.size(); ++i)
    {
        Mat4 inverse{};
        Require(multiple[i].valid && Inverse(multiple[i].portal, inverse), "multiple drums lost a view");
        Equal(Transform(inverse, multipleInside[i].center), multipleExpected[i]);
    }
    const auto exteriorPose = ExteriorToInterior({50000, -70000, 1000}, .7f, {}, 0);
    const auto interiorPose = ExteriorToInterior({2000, 3000, 400}, .2f, {}, 0, 0, 2);
    Mat4 undo{};
    Require(Inverse(exteriorPose, undo), "circle test pose is singular");
    for (auto& s : inside)
    {
        s.center = Transform(interiorPose, s.center);
        s.normal = WindowUnit(TransformDirection(interiorPose, s.normal));
        s.width *= 2;
        s.height *= 2;
    }
    for (auto& s : frames)
    {
        s.center = Transform(exteriorPose, s.center);
        s.normal = WindowUnit(TransformDirection(exteriorPose, s.normal));
    }
    std::reverse(frames.begin(), frames.end());
    const auto movedCircles = CircularWindowFacades(frames);
    Require(movedCircles.size() == 1, "world transform changed drum recognition");
    const std::array<FramedWindowCircle, 1> movedFramed{{{movedCircles[0], frames}}};
    const auto moved = AlignWindows(inside, {}, interiorPose * undo, {}, {}, nullptr, movedFramed);
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Mat4 inverse{};
        Require(moved[i].valid && Inverse(moved[i].portal, inverse), "transformed drum lost a view");
        Equal(Transform(inverse, inside[i].center), frames[23 - i].center);
    }
}
// Exercise a partly discovered room against measured glazing on a rotated exterior ring.
void CheckGlazedArc()
{
    constexpr float phase = .12217305f;
    const Vec3 interiorCenter{600, 400, 600}, exteriorCenter{-650, -450, 840};
    std::vector<WindowSurface> inside, outside;
    for (size_t i = 0; i < 24; ++i)
    {
        const float angle = i * WindowTurn / 24;
        const Vec3 source{std::cos(angle), std::sin(angle), 0};
        const Vec3 target{std::cos(angle + phase), std::sin(angle + phase), 0};
        if (i < 12)
        {
            inside.push_back(Surface(interiorCenter + Vec3{source.x * 370, source.y * 370, 0},
                                     {-source.x, -source.y, 0}));
        }
        outside.push_back(Surface(exteriorCenter + Vec3{target.x * 410, target.y * 410, 0}, target));
    }
    outside.push_back(Surface({1600, 0, 840}, {1, 0, 0}));
    outside.push_back(Surface({0, 1600, 840}, {0, 1, 0}));
    const auto placements = AlignWindows(inside, outside, Mat4::Identity());
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Mat4 inverse{};
        const auto& placement = placements[i];
        Require(placement.valid && placement.matched && placement.method == WindowPlacementMethod::Curve &&
                    placement.exterior == static_cast<int>(i) && Inverse(placement.portal, inverse),
                "partial glazed arc reused a bay or lost the shared angular registration");
        Equal(Transform(inverse, inside[i].center), outside[i].center);
    }
}

// Verify that a supported local layout replaces distant proposals across walls and levels.
void CheckWindowNeighborhood()
{
    const std::vector<WindowSurface> inside{
        Surface({0, 0, 300}, {1, 0, 0}), Surface({0, 220, 300}, {1, 0, 0}),
        Surface({0, 0, 650}, {1, 0, 0}), Surface({-180, 280, 310}, {0, 1, 0})};
    std::vector<WindowSurface> outside;
    WindowMatchReport report;
    std::vector<WindowPlacement> placements;
    const Vec3 offset{750, -300, 190};
    for (const auto& source : inside)
    {
        auto destination = source;
        destination.center = source.center + offset;
        outside.push_back(destination);
    }
    outside.push_back(Surface({2750, 3000, 490}, {1, 0, 0}));
    outside.push_back(Surface({750, -3000, 840}, {1, 0, 0}));
    outside.push_back(Surface({-2700, 1800, 500}, {0, 1, 0}));
    report.exteriorOpenings = WindowOpenings(outside);
    constexpr std::array<int, 4> wrong{0, 4, 5, 6};
    for (size_t i = 0; i < inside.size(); ++i)
    {
        auto source = inside[i];
        const auto outward = source.normal;
        source.normal = {-outward.x, -outward.y, 0};
        report.interiorOpenings.push_back({source, {i}});
        const auto& target = outside[wrong[i]];
        placements.push_back({UprightWindowPortal(source.center, target.center, outward, target.normal, 1),
                              wrong[i], true, true});
    }
    RefineWindowNeighborhoods(inside, outside, std::vector<bool>(inside.size()),
                              std::vector<bool>(outside.size()), report, 1, {}, placements);
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Mat4 inverse{};
        const auto& placement = placements[i];
        Require(placement.matched && placement.method == WindowPlacementMethod::Neighborhood &&
                    placement.exterior == static_cast<int>(i) && Inverse(placement.portal, inverse),
                "nearby views could not use a common wall and storey layout");
        Equal(Transform(inverse, inside[i].center), outside[i].center);
    }
}

// Verify that opposite faces of one thin aperture use one exterior location.
void CheckOppositeWindowFaces()
{
    const std::vector<WindowSurface> inside{
        Surface({12, 0, 200}, {1, 0, 0}), Surface({0, 0, 200}, {-1, 0, 0})};
    const std::vector<WindowSurface> outside{
        Surface({100, 0, 200}, {1, 0, 0}), Surface({-2100, 2000, 200}, {-1, 0, 0})};
    const auto placements = AlignWindows(inside, outside, Mat4::Identity());
    Mat4 first{}, second{};
    Require(placements[0].valid && placements[1].valid && Inverse(placements[0].portal, first) &&
                Inverse(placements[1].portal, second),
            "one face of a two-sided opening lost its exterior view");
    Equal(Transform(first, inside[0].center), outside[0].center);
    Equal(Transform(second, inside[1].center), outside[0].center);
    Require(placements[0].matched != placements[1].matched, "both faces claimed the same exterior opening");
}

// Keep an upper row above its measured lower window when exterior wings have different storey counts.
void CheckStackedFacadeEvidence()
{
    const Vec3 outward{0, 1, 0}, inward{0, -1, 0};
    const std::vector<WindowSurface> inside{
        Surface({-300, 0, 650}, inward), Surface({0, 0, 650}, inward),
        Surface({300, 0, 650}, inward), Surface({-300, 0, 300}, inward)};
    const std::vector<WindowSurface> outside{
        Surface({-300, 100, 300}), Surface({-150, 400, 570}), Surface({150, 400, 570}),
        Surface({-150, 400, 820}), Surface({150, 400, 820}), Surface({-300, 240, 650}),
        Surface({0, 240, 650}), Surface({300, 240, 650})};
    const std::array<std::uint32_t, 8> owners{1, 1, 1, 1, 1, 2, 2, 2};
    WindowMatchReport report;
    report.interiorOpenings = WindowOpenings(inside);
    report.exteriorOpenings = WindowOpenings(outside);
    report.interiorRows = WindowRows(report.interiorOpenings, WindowLevels(report.interiorOpenings, 0, false), true);
    report.exteriorRows = WindowRows(report.exteriorOpenings, WindowLevels(report.exteriorOpenings, 0, false), false);
    auto projected = inside;
    std::vector<WindowPlacement> placements;
    for (size_t i = 0; i < inside.size(); ++i)
    {
        projected[i].normal = outward;
        const int target = i == 3 ? 0 : static_cast<int>(i + 5);
        const auto portal = UprightWindowPortal(inside[i].center, outside[target].center, outward, outward, 1);
        placements.push_back({portal, target, true, true});
    }
    placements.back().method = WindowPlacementMethod::Projection;
    RefineWindowStackTops(report.interiorOpenings, projected, outside, owners, report, 1, placements);
    Require(placements[0].exterior == 3 && placements[2].exterior == 4 && placements[3].exterior == 0,
            "the top row borrowed another wing or took an intermediate exterior storey");
    Mat4 inverse{};
    Require(placements[1].estimated && Inverse(placements[1].portal, inverse),
            "the missing middle bay lost its view");
    Equal(Transform(inverse, inside[1].center), {0, 400, 820});
}

// Keep the same left-to-right order after independently proposed bays have crossed.
void CheckFinalFacadeOrder()
{
    const Vec3 outward{0, 1, 0}, inward{0, -1, 0};
    const std::vector<WindowSurface> inside{
        Surface({200, 0, 200}, inward), Surface({0, 0, 200}, inward), Surface({-200, 0, 200}, inward)};
    const std::vector<WindowSurface> outside{
        Surface({220, 300, 200}), Surface({0, 300, 200}), Surface({-220, 300, 200})};
    WindowMatchReport report;
    report.interiorOpenings = WindowOpenings(inside);
    report.exteriorOpenings = WindowOpenings(outside);
    report.interiorRows = WindowRows(report.interiorOpenings, WindowLevels(report.interiorOpenings, 0, false), true);
    report.exteriorRows = WindowRows(report.exteriorOpenings, WindowLevels(report.exteriorOpenings, 0, false), false);
    auto projected = inside;
    std::vector<WindowPlacement> placements;
    for (size_t i = 0; i < inside.size(); ++i)
    {
        projected[i].normal = outward;
        const int target = static_cast<int>(inside.size() - 1 - i);
        const auto portal = UprightWindowPortal(inside[i].center, outside[target].center, outward, outward, 1);
        placements.push_back({portal, target, true, true});
    }
    OrderWindowFacades(projected, outside, report, 1, placements);
    for (size_t i = 0; i < inside.size(); ++i)
    {
        Require(placements[i].exterior == static_cast<int>(i), "the last pass reversed a facade row");
    }
}

// A single measured corner bay can host two windows without stacking their views.
void CheckSharedCornerSlots()
{
    const Vec3 side{1, 0, 0}, front{0, 1, 0};
    const std::vector<WindowSurface> inside{
        Surface({100, 50, 150}, {-1, 0, 0}), Surface({100, 200, 150}, {-1, 0, 0}),
        Surface({0, 0, 150}, {0, -1, 0})};
    const std::vector<WindowSurface> outside{
        Surface({900, 250, 400}, side), Surface({800, 200, 400}, front)};
    WindowMatchReport report;
    report.interiorOpenings = WindowOpenings(inside);
    report.exteriorOpenings = WindowOpenings(outside);
    report.interiorRows = WindowRows(report.interiorOpenings, WindowLevels(report.interiorOpenings, 0, false), true);
    report.exteriorRows = WindowRows(report.exteriorOpenings, WindowLevels(report.exteriorOpenings, 0, false), false);
    auto projected = inside;
    projected[0].normal = projected[1].normal = side;
    projected[2].normal = front;
    std::vector<WindowPlacement> placements;
    for (size_t i = 0; i < 2; ++i)
    {
        placements.push_back({UprightWindowPortal(inside[i].center, inside[i].center, side, side, 1),
                              -1, true, false, true});
    }
    placements.push_back({UprightWindowPortal(inside[2].center, outside[1].center, front, front, 1),
                          1, true, true});
    placements.back().method = WindowPlacementMethod::Projection;
    const std::array<std::uint32_t, 2> owners{1, 1};
    RefineAdjacentFacades(projected, outside, owners, report, 1, placements);
    const std::vector<Vec3> wall{{900, 100, 0},   {900, 500, 0},   {900, 500, 600}, {900, 100, 600},
                                 {920, 200, 350}, {920, 248, 350}, {920, 248, 450}, {920, 200, 450}};
    const std::array<std::uint16_t, 12> indices{0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7};
    const auto triangles = ReadFacadeTriangles(wall, indices, std::array{IndexRange{0, 12}});
    const std::array meshes{std::span<const FacadeTriangle>(triangles)};
    ClampWindowFacades(report, placements, meshes);
    for (size_t i = 0; i < 2; ++i)
    {
        Mat4 inverse{};
        Require(placements[i].exterior == 0 && placements[i].facadeSupported &&
                    Inverse(FacadeWindowPortal(placements[i]), inverse),
                "the shared destination lost one window after facade clamping");
        Equal(Transform(inverse, inside[i].center), {900, i == 0 ? 225.f : 275.f, 400});
        Require(std::abs(TransformDirection(inverse, {0, 100, 0}).y) < 50,
                "a shared view extends outside its slot");
        Require(std::abs(placements[i].facadeClearance - (i == 0 ? 20.f : 0.f)) < .01f,
                "uneven trim moved the shared anchor or was omitted from the clip plane");
    }
}

// Check that measured glass and inferred openings use the finite exterior wall.
void CheckFacadeClamp()
{
    const std::vector<Vec3> positions{{-100, 60, 0},  {100, 60, 0},  {100, 60, 300},  {-100, 60, 300},
                                      {14, 85, 145},  {18, 85, 145}, {18, 85, 155},   {14, 85, 155},
                                      {-100, 200, 0}, {100, 200, 0}, {100, 200, 300}, {-100, 200, 300}};
    const std::vector<std::uint16_t> indices{0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 8, 9, 10, 8, 10, 11};
    // The final face is outside the retained ranges and must not affect the clamp.
    const std::array ranges{IndexRange{0, 12}};
    const auto walls = ReadFacadeTriangles(positions, indices, ranges);
    const std::array meshes{std::span<const FacadeTriangle>(walls)};
    const Vec3 facing{0, 1, 0};
    const std::array<std::uint8_t, 6> glass{0, 0, 1, 1, 0, 0};
    const auto solidOnly = ReadFacadeTriangles(positions, indices, ranges, glass);
    const std::array solidMeshes{std::span<const FacadeTriangle>(solidOnly)};
    Equal(WindowFacadeOffset({0, 0, 150}, facing, 100, 200, true, solidMeshes).value(), {0, 60, 0});
    Equal(WindowFacadeOffset({0, 0, 150}, facing, 100, 200, true, meshes).value(), {0, 85, 0});
    Equal(WindowFacadeOffset({0, 120, 150}, facing, 100, 200, true, meshes).value(), {});
    Equal(WindowFacadeOffset({0, 120, 150}, facing, 100, 200, false, meshes).value(), {0, -60, 0});
    Equal(WindowFacadeOffset({130, 0, 150}, facing, 40, 200, false, meshes).value(), {-50, 60, 0});
    Require(!WindowFacadeOffset({130, 0, 150}, facing, 40, 200, false, meshes, {}, {-INFINITY, 20}),
            "wall snapping crossed the neighboring window's boundary");
    Require(!WindowFacadeOffset({0, 0, 600}, facing, 100, 200, false, meshes),
            "a distant ledge was accepted as a wall for a full window");
    Equal(WindowFacadeOffset({0, 0, 600}, facing, 100, 200, true, meshes).value(), {});
    const std::array ledge{std::span<const FacadeTriangle>(walls).last(2)};
    Require(!WindowFacadeOffset({16, 84, 150}, facing, 40, 100, false, ledge) &&
                !WindowFacadeOffset({0, 59, 150}, {1, 0, 0}, 40, 100, false, meshes),
            "a ledge or sideways face was accepted as a supporting wall");

    const auto source = Surface({20, 30, 40}, {0, -1, 0});
    const auto destination = Surface({0, 0, 150});
    WindowMatchReport report;
    report.interiorOpenings.push_back({source, {0, 1}});
    report.exteriorOpenings.push_back({destination, {0}});
    const WindowPlacement paired{UprightWindowPortal(source.center, destination.center, facing, facing, 2), 0,
                                 true, true};
    std::array placements{paired, paired};
    ClampWindowFacades(report, placements, meshes);
    for (const auto& placement : placements)
    {
        Mat4 inverse{};
        Require(placement.exterior == 0 && Inverse(FacadeWindowPortal(placement), inverse),
                "wall clamp lost the measured opening or its render portal");
        Equal(Transform(inverse, source.center), {0, 85, 150});
        Equal(TransformDirection(inverse, {0, 2, 0}), facing);
    }
    WindowRow row;
    row.normal = facing;
    row.openings = {0};
    report.interiorRows.push_back(row);
    placements.fill({UprightWindowPortal(source.center, {0, 120, 150}, facing, {0, -1, 0}, 1),
                     -1, true, false, true});
    ClampWindowFacades(report, placements, meshes);
    Mat4 estimated{};
    Require(placements.front().facadeSupported && Inverse(FacadeWindowPortal(placements.front()), estimated),
            "a supported wall lost its view");
    Equal(Transform(estimated, source.center), {0, 60, 150});
    Equal(TransformDirection(estimated, facing), facing);
    Require(std::abs(placements.front().facadeClearance - 25.f) < .01f,
            "foreground trim moved the supported anchor or was not clipped");

    // The same wall must not support a view aimed into its back side.
    report.interiorRows.front().normal = {0, -1, 0};
    placements.fill({UprightWindowPortal(source.center, {0, 60, 150}, facing, {0, -1, 0}, 1),
                     -1, true, false, true});
    ClampWindowFacades(report, placements, solidMeshes);
    Require(!placements[0].valid && !placements[1].valid, "a back-facing wall received a rendered view");

    placements.fill({UprightWindowPortal(source.center, {0, 240, 150}, facing, {0, -1, 0}, 1),
                     -1, true, false, true});
    ClampWindowFacades(report, placements, solidMeshes);
    Require(placements[0].valid && !placements[0].facadeSupported,
            "a distant wall was mistaken for the back of the estimated opening");

    report.exteriorOpenings.front().surface.normal = facing;
    placements.fill({UprightWindowPortal(source.center, destination.center, facing, {0, -1, 0}, 1),
                     0, true, true});
    ClampWindowFacades(report, placements, {});
    Require(!placements[0].valid && !placements[1].valid, "a measured opening rendered inward");
}

// Exercise the cropped frustum used to render each window's scene.
void CheckWindowCulling()
{
    const auto window = CropWindowClip(Mat4::Identity(), -.8f, -.4f, -.4f, .4f);
    Require(SphereVisible(window, {-.6f, 0, .5f}, .01f) && !SphereVisible(window, {.6f, 0, .5f}, .01f) &&
                !SphereVisible(window, {-.6f, .7f, .5f}, .01f) &&
                SphereVisible(window, {-.39f, 0, .5f}, .02f),
            "per-window culling submitted another opening's scenery or lost a crossing surface");
}

// Verify the production crop preserves glazing and rejects scenery beside a narrow street-facing window.
void CheckProjectedWindowBounds()
{
    Mat4 projection{};
    projection.m[0][0] = 1;
    projection.m[1][2] = 1;
    projection.m[2][1] = projection.m[3][1] = 1;
    projection.m[2][3] = -1;
    constexpr unsigned width = 800, height = 600;
    constexpr float padding = 6;
    constexpr WindowPaneSize tall{1, 6, .05f};
    const auto bounds = ProjectWindowBounds(projection, {0, 10, 0}, {0, -1, 0}, tall, width, height, padding);
    Require(bounds.left <= 374 && bounds.right >= 426 && bounds.top <= 204 && bounds.bottom >= 396 &&
                bounds.right - bounds.left < 56,
            "a tall pane cropped away glass or used the width of its bounding sphere");
    const auto crop =
        CropWindowClip(ExteriorDepthProjection(projection, 1), 2.f * bounds.left / width - 1,
                       1 - 2.f * bounds.bottom / height, 2.f * bounds.right / width - 1,
                       1 - 2.f * bounds.top / height);
    Require(SphereVisible(crop, {0, 100, 0}, 1) && !SphereVisible(crop, {15, 100, 0}, 1) &&
                SphereVisible(crop, {6, 100, 0}, 1),
            "the crop still submitted nearby clutter or discarded scenery within the distortion margin");
}

// Check the projected crop at the near plane and in each eye of an oblique view.
void CheckProjectedWindowNearPlane()
{
    // The real glass lies in the XZ plane and the viewer is angled along the window.
    Mat4 view{};
    view.m[0][1] = 1;
    view.m[1][2] = 1;
    view.m[2][0] = view.m[3][0] = 1;
    view.m[2][3] = -1;
    constexpr WindowPaneSize pane{3, 1, .1f};
    constexpr unsigned width = 800, height = 600;
    const auto leftEye = ProjectWindowBounds(view, {1, .35f, 0}, {0, 1, 0}, pane, width, height, 2);
    const auto rightEye = ProjectWindowBounds(view, {1, .55f, 0}, {0, 1, 0}, pane, width, height, 2);
    // The visible segment runs from X=1 at the near plane to X=2.5 at the far edge.
    Require(leftEye.left <= 438 && leftEye.right >= 584 && leftEye.top <= 148 && leftEye.bottom >= 452 &&
                leftEye.right < 600 && rightEye.left > leftEye.left && rightEye.right > leftEye.right,
            "near-plane crossing expanded to the whole eye or lost the pane's clipped edge");
    const auto hidden = ProjectWindowBounds(view, {-2, .35f, 0}, {0, 1, 0}, pane, width, height, 2);
    Require(hidden.left == hidden.right && hidden.top == hidden.bottom,
            "a pane entirely behind the near plane requested exterior rendering");
}
} // namespace
// Run the window geometry and correspondence cases.
int main()
{
    return test::Run(
        {{"split facade windows", CheckSplit},
         {"mask-confirmed warped glass retains every triangle", CheckWarpedGlass},
         {"window-centered viewpoint and parallax", CheckViewpoint},
         {"facade pairs across scale and order", CheckFacadePairs},
         {"courtyard walls and signed facing", CheckCourtyardNormals},
         {"storey constraints with extra tower levels", CheckStoreysAndExtraTowerLevels},
         {"exposed facades and complete fallback coverage", CheckExposedFacadeAndFallback},
         {"shell fallback keeps nearby sills above the entrance", CheckEntranceFallbackSill},
         {"physical openings and multipart shells", CheckOpeningPiecesAndConnectedShells},
         {"glass versus atlas trim", CheckGlassSelection},
         {"partial room rows preserve courtyard, front and wing identity", CheckPartialWingCorrespondence},
         {"entrance and distant coplanar facade identity", CheckEntranceAndDistantCoplanarRows},
         {"recessed entrance uses the back of its courtyard", CheckRecessedCourtyardEntrance},
         {"sparse courtyard wall anchors both entrance views", CheckSparseCourtyardEntrance},
         {"angled entrance pane uses its nearby exterior opening", CheckAngledEntranceOpening},
         {"arch caps share their body's opening and portal", CheckArchCapsShareOneOpening},
         {"circular framing preserves every drum opening", CheckCircularFraming},
         {"partial glazed rings preserve order and unique bays", CheckGlazedArc},
         {"nearby windows share a local facade and height fit", CheckWindowNeighborhood},
         {"opposite faces share one exterior opening", CheckOppositeWindowFaces},
         {"stacked windows stay on their measured building wing", CheckStackedFacadeEvidence},
         {"independent refinements preserve facade order", CheckFinalFacadeOrder},
         {"shared openings keep evenly spaced nonoverlapping views", CheckSharedCornerSlots},
         {"wall geometry clamps all pieces of a window", CheckFacadeClamp},
         {"window frustum culling", CheckWindowCulling},
         {"narrow glass bounds limit street scenery", CheckProjectedWindowBounds},
         {"near-plane clipping and per-eye window bounds", CheckProjectedWindowNearPlane}});
}
