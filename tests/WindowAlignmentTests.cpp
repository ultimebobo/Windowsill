#include "TestSupport.h"
#include "WindowAlignment.h"
#include <set>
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
void CheckMatching()
{
    const auto door = ExteriorToInterior({1000, 2000, 0}, .2f, {50000, -70000, 0}, 1.1f, 0, 1.5f);
    std::vector<WindowSurface> outside{Surface({50100, -69900, 300}), Surface({50500, -69900, 300}),
                                       Surface({50800, -69900, 300})};
    std::vector<WindowSurface> inside;
    for (unsigned i : {2u, 0u, 1u})
    {
        auto pane = outside[i];
        pane.center = Transform(door, pane.center) + Vec3{50, 70, 20};
        pane.normal = WindowUnit(TransformDirection(door, pane.normal));
        pane.width *= 1.5f;
        pane.height *= 1.5f;
        inside.push_back(pane);
    }
    auto matches = MatchWindows(inside, outside, door);
    Require(matches == std::vector<int>({2, 0, 1}),
            "door estimate did not preserve window order after floorplan offsets");
    outside.erase(outside.begin() + 1);
    matches = MatchWindows(inside, outside, door);
    Require(std::count(matches.begin(), matches.end(), -1) == 1,
            "missing counterpart did not retain one original window");
    std::set<int> used;
    for (auto match : matches)
    {
        if (match >= 0)
        {
            Require(used.insert(match).second, "exterior window was reused");
        }
    }
    const std::vector<WindowSurface> wrongWall{Surface({0, 0, 0}, {1, 0, 0})};
    const std::vector<WindowSurface> room{Surface({0, 0, 0})};
    Require(MatchWindows(room, wrongWall, Mat4::Identity())[0] == -1, "perpendicular wall was matched");
    auto distant = room;
    distant[0].center.z = 10000;
    Require(MatchWindows(distant, room, Mat4::Identity())[0] == -1, "distant floor was matched");
    auto bad = room;
    bad[0].center.x = std::numeric_limits<float>::quiet_NaN();
    Require(MatchWindows(bad, room, Mat4::Identity())[0] == -1, "nonfinite match was accepted");
    // The first interior can use either opening, but the second can only use
    // the first. Global assignment preserves both instead of greedily stealing.
    const std::vector<WindowSurface> constrainedInside{Surface({0, 0, 0}), Surface({-1800, 0, 0})};
    const std::vector<WindowSurface> constrainedOutside{Surface({-300, 0, 0}), Surface({600, 0, 0})};
    Require(MatchWindows(constrainedInside, constrainedOutside, Mat4::Identity()) == std::vector<int>({1, 0}),
            "nearest-first assignment stole the only viable counterpart");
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
                      {"one-to-one correspondence", CheckMatching},
                      {"window-centered viewpoint and parallax", CheckViewpoint},
                      {"glass versus atlas trim", CheckGlassSelection},
                      {"window frustum culling", CheckWindowCulling}});
}
