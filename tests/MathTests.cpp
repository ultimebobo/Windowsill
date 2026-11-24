// Verify portal mapping, exterior depth, and scene viewport math.
#include "TestSupport.h"
#include "core/PortalMath.h"
#include "rendering/ProjectionPolicy.h"
#include "rendering/WindowVisibility.h"
using namespace ws;
using test::Require;
namespace
{
// Compare two coordinates using the fixture's world-space tolerance.
void Equal(float a, float b)
{
    if (std::abs(a - b) > 0.02f)
    {
        std::cerr << a << " != " << b << '\n';
        throw std::runtime_error("coordinate mismatch");
    }
}
// Compare each coordinate of the transformed point.
void Equal(Vec3 a, Vec3 b)
{
    Equal(a.x, b.x);
    Equal(a.y, b.y);
    Equal(a.z, b.z);
}
// Build a representative perspective projection for the room.
Mat4 RoomProjection()
{
    Mat4 room{};
    room.m[0][0] = room.m[1][1] = 1;
    room.m[2][2] = 1000.f / 995;
    room.m[2][3] = -5000.f / 995;
    room.m[3][2] = 1;
    return room;
}
// Verify that the portal aligns entrances and preserves distinct view rays.
void CheckPortalMapping()
{
    const Vec3 inside{123, -456, 70}, outside{50000, -72000, 2300};
    auto portal = ExteriorToInterior(inside, 0, outside, 0);
    Equal(Transform(portal, outside), inside);
    Equal(Transform(portal, outside + Vec3{0, 100, 0}), inside + Vec3{0, -100, 0});
    auto turned = ExteriorToInterior(inside, 0, outside, 3.14159265358979323846f / 2);
    Equal(Transform(turned, outside + Vec3{0, 100, 0}), inside + Vec3{100, 0, 0});
    auto scaled = ExteriorToInterior(inside, 0, outside, 0, 0, 2);
    Equal(Transform(scaled, outside + Vec3{0, 0, 100}), inside + Vec3{0, 0, 200});
    Equal(Transform(portal * Mat4::Identity(), outside), inside);
    // Every pane is a distinct view ray through the same mapped exterior, not a repeated image.
    auto left = Transform(portal, outside + Vec3{-50, 0, 50});
    auto right = Transform(portal, outside + Vec3{50, 0, 50});
    Equal(std::sqrt(Distance2(left, right)), 100);
}
// Check the room frustum's culling boundaries.
void CheckFrustum()
{
    auto clip = Mat4::Identity();
    Require(!(!SphereVisible(clip, {0, 0, .5f}, .1f) || SphereVisible(clip, {3, 0, .5f}, .1f) ||
              SphereVisible(clip, {0, 0, -1}, .1f) || SphereVisible(clip, {0, 0, 2}, .1f) ||
              !SphereVisible(clip, {1.05f, 0, .5f}, .1f)),
            "Frustum culling failed");
}
// Verify unlimited selection, explicit budgets, stable ties, and ordinary visibility filters.
void CheckWindowVisibility()
{
    struct Window
    {
        struct Bounds
        {
            Vec3 center;
            float radius;
        } pane;
    };
    std::vector<Window> windows(300, {{{0, 0, .5f}, .01f}});
    const auto view = Mat4::Identity();
    const auto all = SelectVisibleWindows(std::span<const Window>(windows), view, {}, 2, 0);
    Require(all.size() == windows.size(), "unlimited windows inherited a hidden surface cap");
    const auto limited = SelectVisibleWindows(std::span<const Window>(windows), view, {}, 2, 96);
    Require(limited.size() == 96 && limited.front() == &windows.front() && limited.back() == &windows[95],
            "an explicit pane limit lost its budget or stable tie order");
    windows[0].pane.center.z = .8f;
    windows[1].pane.center.z = .2f;
    const auto nearest = SelectVisibleWindows(std::span<const Window>(windows), view, {}, 2, 1);
    Require(nearest.size() == 1 && nearest.front() == &windows[1], "pane budget did not prioritize the nearest surface");
    windows[0].pane.center.x = 3;
    windows[1].pane.center.z = -.5f;
    windows[2].pane.center.z = 1.5f;
    const auto filtered = SelectVisibleWindows(std::span<const Window>(windows), view, {}, .6f, 0);
    Require(filtered.size() == windows.size() - 3, "unlimited panes bypassed range or frustum clipping");
    Require(SelectVisibleWindows(std::span<const Window>{}, view, {}, 2, 0).empty(),
            "empty window geometry produced a visible pane");
}

// Check exterior clipping with an independent far plane.
void CheckExteriorDepth()
{
    const auto room = RoomProjection();
    const auto scenery = ExteriorDepthProjection(room, 5);
    Require(!(SphereVisible(room, {0, 0, 6000}, 1) || !SphereVisible(scenery, {0, 0, 6000}, 1) ||
              !SphereVisible(scenery, {0, 0, 500000}, 1) || SphereVisible(scenery, {0, 0, 1}, .1f) ||
              SphereVisible(scenery, {9000, 0, 6000}, 1)),
            "Exterior inherited the room far plane or lost near/side clipping");
    for (unsigned row : {0u, 1u, 3u})
    {
        for (unsigned col = 0; col < 4; ++col)
        {
            Equal(scenery.m[row][col], room.m[row][col]);
        }
    }
}
// Verify recovery of the authored lens across jitter phases.
void CheckStableProjection()
{
    // Remove jitter once, with either an already stable or shifted camera,
    // preserving asymmetric lenses and large camera origins.
    const auto room = RoomProjection();
    auto absolute = room;
    absolute.m[0][3] = 50000;
    absolute.m[1][3] = -72000;
    for (unsigned phase = 0; phase < 16; ++phase)
    {
        const float x = (int(phase % 4) - 1.5f) / 3440, y = (int(phase / 4) - 1.5f) / 1440;
        for (bool cameraJittered : {false, true})
        {
            for (bool asymmetric : {false, true})
            {
                auto lens = asymmetric ? ShiftProjection(absolute, .13f, -.07f) : absolute;
                auto camera = cameraJittered ? ShiftProjection(lens, x, y) : lens;
                Mat4 stable{};
                Require(StablePresentationProjection(camera, asymmetric ? -1.13f : -1.f,
                                                     asymmetric ? .87f : 1.f, asymmetric ? -.93f : -1.f,
                                                     asymmetric ? 1.07f : 1.f, stable),
                        "Valid temporal camera was rejected");
                for (unsigned row = 0; row < 4; ++row)
                {
                    for (unsigned col = 0; col < 4; ++col)
                    {
                        Require(std::abs(stable.m[row][col] - lens.m[row][col]) <= 0.000001f,
                                "Camera jitter survived stable presentation");
                    }
                }
            }
        }
    }
    Mat4 ignored{};
    Require(!(StablePresentationProjection(room, 1, -1, -1, 1, ignored) ||
              StablePresentationProjection(Mat4{}, -1, 1, -1, 1, ignored)),
            "Invalid camera/frustum was accepted");
}
// Check supersampling limits and explicit overrides.
void CheckExteriorSampleScale()
{
    Require(ExteriorSampleScale(1920, 1080, 0) == 2 && ExteriorSampleScale(3440, 1440, 0) == 1,
            "automatic sampling exceeded the 1080p supersampling budget");
    Require(ExteriorSampleScale(1920, 1080, 1) == 1 && ExteriorSampleScale(3440, 1440, 2) == 2 &&
                ExteriorSampleScale(9000, 1440, 2) == 1,
            "sampling overrides ignored user choice or the maximum texture dimensions");
}
// Resolve both a reduced viewport and an already resized target.
void CheckSceneViewport()
{
    Require(SceneViewportExtent(3440, 3440, .5f) == 1720 &&
                SceneViewportExtent(1720, 3440, .5f) == 1720 &&
                SceneViewportExtent(1720, 1720, 1.f) == 1720,
            "scene scaling either ignored the render subrect or scaled a resized target twice");
    Require(SceneViewportExtent(1440, 1440, .75f) == 1080 &&
                SceneViewportExtent(720, 1440, 1.f) == 720 &&
                SceneViewportExtent(720, 0, 0.f) == 720,
            "scene viewport exceeded its target or lost a valid fallback extent");
}
} // namespace
// Run the standalone projection and mapping checks.
int main()
{
    return test::Run({{"portal mapping", CheckPortalMapping},
                      {"frustum clipping", CheckFrustum},
                      {"unlimited and budgeted window visibility", CheckWindowVisibility},
                      {"independent exterior depth", CheckExteriorDepth},
                      {"stable projection", CheckStableProjection},
                      {"exterior sample scale", CheckExteriorSampleScale},
                      {"scene viewport", CheckSceneViewport}});
}
