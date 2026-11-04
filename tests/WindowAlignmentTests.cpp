#include "TestSupport.h"
#include "windows/FacadeMapping.h"
#include <set>
#include <cstring>
using namespace ws;
using test::Require;
namespace
{
void Equal(Vec3 a, Vec3 b)
{
    Require(Distance2(a, b) < .01f, "window coordinates differ");
}
WindowSurface Surface(Vec3 center, Vec3 normal = {0, 1, 0})
{
    return {center, normal, 100, 200, 112, {}};
}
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
}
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
}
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
    Require(!AlignWindows(inside, {}, identity)[0].valid, "missing facade data invented an exterior");
}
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
void CheckWindowCulling()
{
    const auto window = CropWindowClip(Mat4::Identity(), -.8f, -.4f, -.4f, .4f);
    Require(SphereVisible(window, {-.6f, 0, .5f}, .01f) && !SphereVisible(window, {.6f, 0, .5f}, .01f) &&
                !SphereVisible(window, {-.6f, .7f, .5f}, .01f) &&
                SphereVisible(window, {-.39f, 0, .5f}, .02f),
            "per-window culling submitted another opening's scenery or lost a crossing surface");
}
} // namespace
int main()
{
    return test::Run({{"split facade windows", CheckSplit},
                      {"window-centered viewpoint and parallax", CheckViewpoint},
                      {"facade pairs across scale and order", CheckFacadePairs},
                      {"courtyard walls and signed facing", CheckCourtyardNormals},
                      {"storey constraints with extra tower levels", CheckStoreysAndExtraTowerLevels},
                      {"exposed facades and complete fallback coverage", CheckExposedFacadeAndFallback},
                      {"physical openings and multipart shells", CheckOpeningPiecesAndConnectedShells},
                      {"glass versus atlas trim", CheckGlassSelection},
                      {"window frustum culling", CheckWindowCulling}});
}
