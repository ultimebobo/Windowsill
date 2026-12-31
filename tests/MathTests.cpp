// Verify window visibility and reveal, portal mapping, exterior depth, and scene viewport math.
#include "TestSupport.h"
#include "core/PortalMath.h"
#include "rendering/ProjectionPolicy.h"
#include "rendering/WindowVisibility.h"
#include "rendering/WindowReveal.h"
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

    const Window stereoWindows[]{{{{0, 0, .5f}, .01f}}, {{{1.5f, 0, .5f}, .01f}}};
    auto otherEye = view;
    otherEye.m[0][3] = -.7f;
    const auto stereo = SelectVisibleWindows(std::span<const Window>(stereoWindows), view, {1, 0, 0}, 2, 1,
                                             &otherEye);
    Require(stereo.size() == 1 && stereo.front() == &stereoWindows[1],
            "the shared pane budget ignored a nearer window seen only by the other eye");
}

struct RevealTestWindow
{
    struct Bounds
    {
        Vec3 center;
    } pane;
    std::uint64_t revealId;
};

// Reveal a room full of eligible panes gradually and keep previously revealed panes stable.
void CheckWindowReveal()
{
    using namespace std::chrono_literals;
    std::vector<RevealTestWindow> windows;
    for (unsigned index = 0; index < 29; ++index)
    {
        windows.push_back({{{float(29 - index), 0, 0}}, index});
    }
    std::vector<const RevealTestWindow*> visible;
    for (const auto& window : windows)
    {
        visible.push_back(&window);
    }
    const auto selected = std::span<const RevealTestWindow* const>(visible);
    WindowReveal reveal;
    const WindowReveal::Clock::time_point start{};
    Require(reveal.Advance(selected, {}, start).empty(), "first frame submitted the room's exterior views");
    const auto first = reveal.Advance(selected, {}, start + 16ms);
    Require(first.size() == 1 && first.front().window == &windows.back() &&
                first.front().opacity > 0 && first.front().opacity < 0.1f,
            "first visible pane did not start a gentle blend");
    for (unsigned frame = 2; frame <= windows.size(); ++frame)
    {
        Require(reveal.Advance(selected, {}, start + 16ms * frame).size() == frame,
                "reveal submitted more than one new exterior view in a frame or dropped an eligible pane");
    }
    for (auto elapsed = 480ms; elapsed < 1s; elapsed += 16ms)
    {
        reveal.Advance(selected, {}, start + elapsed);
    }
    const auto complete = reveal.Advance(selected, {}, start + 1s);
    Require(complete.size() == windows.size() &&
                std::all_of(complete.begin(), complete.end(), [](const auto& pane) { return pane.opacity == 1; }),
            "pane opacity did not converge to its full configured transparency");
    std::reverse(visible.begin(), visible.end());
    const auto reordered = reveal.Advance(selected, {}, start + 2s);
    Require(reordered.size() == windows.size() && reordered.front().window == &windows.back() &&
                reordered.front().opacity == 1,
            "visible order or camera motion restarted the fade");
    reveal.Reset();
    Require(reveal.Advance(selected, {}, start + 3s).empty(), "entering a room reused its previous reveal");
}

// Check the fade curve and ensure a long frame or an offscreen interval cannot skip it.
void CheckWindowRevealTiming()
{
    using namespace std::chrono_literals;
    const RevealTestWindow window{{{0, 0, 0}}, 1};
    const RevealTestWindow* visible[]{&window};
    const std::span<const RevealTestWindow* const> selected(visible);
    const WindowReveal::Clock::time_point start{};
    WindowReveal reveal;
    Require(reveal.Advance(selected, {}, start).empty(), "reveal covered the original glass on admission");

    const auto afterHitch = reveal.Advance(selected, {}, start + 1s);
    Require(afterHitch.size() == 1 && afterHitch.front().opacity > 0 && afterHitch.front().opacity < .05f,
            "a loading hitch skipped the beginning of the fade");
    Require(reveal.Advance(std::span<const RevealTestWindow* const>{}, {}, start + 2s).empty(),
            "an offscreen pane was submitted");
    const auto returned = reveal.Advance(selected, {}, start + 3s);
    Require(returned.size() == 1 && returned.front().opacity == afterHitch.front().opacity,
            "an offscreen pane changed opacity before it returned to view");

    float previousOpacity = returned.front().opacity;
    for (auto elapsed = 50ms; elapsed <= 350ms; elapsed += 50ms)
    {
        const auto frame = reveal.Advance(selected, {}, start + 3s + elapsed);
        Require(frame.size() == 1 && frame.front().opacity > previousOpacity,
                "the exterior did not grow steadily more visible");
        previousOpacity = frame.front().opacity;
        if (elapsed == 150ms)
        {
            Require(std::abs(previousOpacity - .5f) < .001f, "the fade missed half opacity at 200 ms");
        }
    }
    Require(previousOpacity == 1.f, "the fade did not reach the configured transparency at 400 ms");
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

// Distinguish two D32 renderers by camera convention and keep jitter when rebuilding reversed depth.
void CheckRoomDepthProjection()
{
    for (const float nearPlane : {.05f, 1.f, 15.f})
    {
        constexpr float farPlane = 350000.f;
        const float range = farPlane - nearPlane;
        for (const float forward : {-1.f, 1.f})
        {
            auto lens = RoomProjection();
            lens.m[3][2] = forward;
            lens = ShiftProjection(lens, .17f, -.06f);
            auto standard = lens;
            standard.m[2][2] = forward * farPlane / range;
            standard.m[2][3] = -nearPlane * farPlane / range;
            auto reversed = lens;
            reversed.m[2][2] = -forward * nearPlane / range;
            reversed.m[2][3] = nearPlane * farPlane / range;
            float standardRowVector[4][4], reversedRowVector[4][4];
            for (unsigned row = 0; row < 4; ++row)
            {
                for (unsigned column = 0; column < 4; ++column)
                {
                    standardRowVector[column][row] = standard.m[row][column];
                    reversedRowVector[column][row] = reversed.m[row][column];
                }
            }
            Require(!UsesReversedPerspectiveDepth(standard.m, nearPlane, farPlane) &&
                        !UsesReversedPerspectiveDepth(standardRowVector, nearPlane, farPlane),
                    "a conventional camera would invert float room depth");
            Require(UsesReversedPerspectiveDepth(reversed.m, nearPlane, farPlane) &&
                        UsesReversedPerspectiveDepth(reversedRowVector, nearPlane, farPlane),
                    "the published reversed perspective was not recognized");
            const auto glass = CameraRelativePerspective(standard, nearPlane, farPlane, true);
            const auto exterior = ConventionalViewDepth(reversed);
            for (const float distance : {nearPlane, 20.f, farPlane})
            {
                const Vec3 point{.7f * distance, -.2f * distance, forward * distance};
                const Vec3 native = Transform(reversed, point);
                const Vec3 pane = Transform(glass, point);
                const Vec3 conventional = Transform(exterior, point);
                Require(std::abs(native.z - pane.z) < distance * 1e-6f &&
                            native.x == pane.x && native.y == pane.y,
                        "the rebuilt glass projection disagreed with the rendered camera");
                Require(std::abs((conventional.z + pane.z) / distance - 1.f) < 1e-6f,
                        "the exterior view did not recover conventional depth");
            }
        }
    }
    const auto orthographic = Mat4::Identity();
    Require(!UsesReversedPerspectiveDepth(orthographic.m, 5.f, 1000.f),
            "an auxiliary orthographic camera was classified as reversed perspective");
}

// Preserve each eye's asymmetric lens and world-space position through the exterior projection.
void CheckStereoProjection()
{
    const Vec3 positions[]{{510, -70, 65}, {516, -70, 65}};
    const Vec3 pane{513, -68, 105};
    float paneScreenX[2]{};
    for (unsigned eye = 0; eye < 2; ++eye)
    {
        const auto relative = ShiftProjection(RoomProjection(), eye == 0 ? .12f : -.09f, .02f);
        float engineMatrix[4][4];
        for (unsigned row = 0; row < 4; ++row)
        {
            for (unsigned column = 0; column < 4; ++column)
            {
                engineMatrix[column][row] = relative.m[row][column];
            }
        }
        const auto absolute = AbsoluteEyeProjection(engineMatrix, positions[eye]);
        const auto expected = Transform(relative, pane - positions[eye]);
        Equal(Transform(absolute, pane), expected);
        const auto exterior = ExteriorDepthProjection(absolute, 5);
        const auto exteriorClip = Transform(exterior, pane);
        Equal(exteriorClip.x, expected.x);
        Equal(exteriorClip.y, expected.y);
        Equal(exteriorClip.z, 5);
        paneScreenX[eye] = exteriorClip.x / (pane.z - positions[eye].z);
    }
    Require(std::abs(paneScreenX[0] - paneScreenX[1]) > .1f, "the eyes received identical window rays");
}

// Partition the scaled stereo region without entering the unused part of the texture.
void CheckStereoViewport()
{
    const auto width = SceneViewportExtent(4000, 4000, .75f);
    const auto height = SceneViewportExtent(2200, 2200, .75f);
    const auto left = SceneViewportForEye(width, height, 2, 0);
    const auto right = SceneViewportForEye(width, height, 2, 1);
    Require(left.x == 0 && left.width == 1500 && left.height == 1650 &&
                right.x == 1500 && right.width == 1500 && right.height == 1650,
            "the eyes did not partition the active viewport");
    const auto oddRight = SceneViewportForEye(2999, height, 2, 1);
    Require(oddRight.x == 1499 && oddRight.x + oddRight.width == 2999,
            "an odd active width lost the last column");
}
} // namespace
// Run the standalone projection and mapping checks.
int main()
{
    return test::Run({{"portal mapping", CheckPortalMapping},
                      {"frustum clipping", CheckFrustum},
                      {"unlimited and budgeted window visibility", CheckWindowVisibility},
                      {"paced window reveal", CheckWindowReveal},
                      {"window reveal timing", CheckWindowRevealTiming},
                      {"independent exterior depth", CheckExteriorDepth},
                      {"stable projection", CheckStableProjection},
                      {"exterior sample scale", CheckExteriorSampleScale},
                      {"scene viewport", CheckSceneViewport},
                      {"native room depth projection", CheckRoomDepthProjection},
                      {"stereo projection", CheckStereoProjection},
                      {"stereo viewport", CheckStereoViewport}});
}
