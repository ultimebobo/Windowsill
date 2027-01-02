// Verify window visibility and reveal, portal mapping, exterior depth, and scene viewport math.
#include "TestSupport.h"
#include "core/PortalMath.h"
#include "rendering/ProjectionPolicy.h"
#include "rendering/SceneryVisibility.h"
#include "rendering/WindowVisibility.h"
#include "rendering/WindowReveal.h"
#include "rendering/WindowSceneryPass.h"
#include "windows/WindowAlignment.h"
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
// Project all in-view bounds with the actual eye projection, including the screen edge.
void CheckWindowVisibility()
{
    auto view = RoomProjection();
    view.m[2][2] = 50000.f / 49995;
    view.m[2][3] = -5 * view.m[2][2];
    const WindowVisibility visibility(view, {100, 0, 0}, 1000, 1000, 3);
    const auto visible = [&](Vec3 center, WindowPaneSize size)
    {
        const auto radius = .5f * std::hypot(size.width, size.height);
        return visibility.Bounds(center, radius, {0, 1, 0}, size);
    };
    Require(visible({100, 0, 10000}, {80, 80, 0}).has_value(),
            "a window inside the eye's far plane still had a player distance cutoff");
    const auto edge = visible({201, 0, 100}, {4, 4, 0});
    Require(edge && edge->right == 1000 && edge->left < edge->right,
            "a window entering the edge was culled before it could contribute");
    Require(!visible({300, 0, 100}, {4, 4, 0}) && !visible({100, 0, -100}, {4, 4, 0}) &&
                !visible({100, 0, 60000}, {4, 4, 0}),
            "a window outside the eye's field of view still needed an exterior pass");
    const WindowVisibility otherEye(ShiftProjection(view, -.1f, 0), {100, 0, 0}, 1000, 1000, 3);
    Require(!visible({208, 0, 100}, {4, 4, 0}) &&
                otherEye.Bounds({208, 0, 100}, 3, {0, 1, 0}, {4, 4, 0}),
            "a window seen by only one eye was not scheduled correctly");

    const WindowVisibility reversed(ConventionalViewDepth(view), {100, 0, 0}, 1000, 1000, 3, true);
    const WindowPaneSize crossing{2, 1, 2};
    const auto conventionalBounds = visibility.Bounds({100, 2, 6}, 4, {0, 1, 0}, crossing);
    const auto reversedBounds = reversed.Bounds({100, 2, 6}, 4, {0, 1, 0}, crossing);
    Require(conventionalBounds && reversedBounds && conventionalBounds->left == reversedBounds->left &&
                conventionalBounds->right == reversedBounds->right && reversedBounds->right < 750,
            "a pane crossing the reversed near plane requested a larger scenery pass");
}

struct RevealTestWindow
{
    std::uint64_t revealId;
};

// Fully mapped windows share the readiness clock even when the camera sees none of them.
void CheckWindowReveal()
{
    using namespace std::chrono_literals;
    std::vector<RevealTestWindow> windows;
    for (unsigned index = 0; index < 300; ++index)
    {
        windows.push_back({index});
    }
    const auto mapped = std::span<const RevealTestWindow>(windows);
    WindowReveal reveal;
    const WindowReveal::Clock::time_point start{};
    reveal.Advance(mapped, start);
    Require(reveal.Opacity(0) == 0 && reveal.Opacity(299) == 0, "glass changed before the mapping fade began");
    reveal.Advance(mapped, start + 1s);
    const auto afterHitch = reveal.Opacity(0);
    Require(afterHitch > 0 && afterHitch < .05f && reveal.Opacity(299) == afterHitch,
            "a hitch skipped the fade or a window waited for admission");

    for (auto elapsed = 50ms; elapsed <= 350ms; elapsed += 50ms)
    {
        reveal.Advance(mapped, start + 1s + elapsed);
        if (elapsed == 150ms)
        {
            Require(reveal.Opacity(0) == .5f && reveal.Opacity(299) == .5f,
                    "the room fade missed half opacity at 200 ms");
        }
    }
    for (const auto& window : windows)
    {
        Require(reveal.Opacity(window.revealId) == 1, "a mapped window still faded on entering the view");
    }
    windows.push_back({300});
    reveal.Advance(std::span<const RevealTestWindow>(windows), start + 1400ms);
    Require(reveal.Opacity(299) == 1 && reveal.Opacity(300) == 0,
            "incremental mapping restarted the fade on previously ready windows");
    reveal.Reset();
    Require(reveal.Opacity(299) == 0, "a new room inherited the previous fade");
}

// Verify sharing, scissor bounds, stable blending, and independent weather and replay coverage.
void CheckWindowSceneryPasses()
{
    const WindowSceneryView common{Mat4::Identity(), {0, 1, 0, -5}};
    auto shifted = common;
    shifted.portal.m[0][3] = .25f;
    auto differentFacade = common;
    differentFacade.clipPlane[3] = -8;
    const WindowPassPane left{0, {0, 0, 40, 40}, 1};
    const WindowPassPane right{1, {50, 0, 90, 40}, .5f};
    const WindowPassPane touching{2, {35, 0, 75, 40}, 1};
    const WindowPassPane distant{3, {1000, 0, 1040, 40}, 1};
    std::vector<WindowSceneryPass> passes;
    AddWindowSceneryPass(passes, common, left, true);
    AddWindowSceneryPass(passes, common, right, true);
    Require(passes.size() == 1 && passes.front().panes.size() == 2 && passes.front().bounds.left == 0 &&
                passes.front().bounds.right == 90 && passes.front().panes[1].opacity == .5f,
            "equivalent nearby panes did not share scenery or lost their own glass parameters");
    AddWindowSceneryPass(passes, common, touching, true);
    Require(passes.size() == 2, "overlapping weather apertures shared particle samples");
    AddWindowSceneryPass(passes, common, distant, false);
    Require(passes.size() == 3, "the pass shaded a large gap between windows");

    passes.clear();
    AddWindowSceneryPass(passes, common, left, false);
    AddWindowSceneryPass(passes, shifted, touching, false);
    AddWindowSceneryPass(passes, common, right, false);
    Require(passes.size() == 3 && passes[1].view == shifted && passes[2].panes.front().index == right.index,
            "distinct portal parallax was merged or glass moved ahead of an overlapping draw");
    AddWindowSceneryPass(passes, differentFacade, touching, false);
    Require(passes.size() == 4, "distinct facade clip planes shared a scenery pass");
    passes.clear();
    AddWindowSceneryPass(passes, common, left, false);
    AddWindowSceneryPass(passes, common, right, false, true);
    Require(passes.size() == 2 && passes[1].isolated, "the diagnostic replay lost its own window scissor");

    passes.clear();
    for (std::size_t index = 0; index < 300; ++index)
    {
        auto view = common;
        view.portal.m[0][3] = static_cast<float>(index);
        AddWindowSceneryPass(passes, view, {index, left.bounds, 1}, false);
    }
    Require(passes.size() == 300 && passes.back().panes.front().index == 299,
            "incompatible panes inherited a hidden submission cap");
}

// Check indexed scenery against the complete scan for separate narrow window frusta.
void CheckSceneryVisibility()
{
    struct Draw
    {
        Vec3 center;
        float radius;
        bool motion{};
    };
    std::vector<Draw> draws;
    for (int row = -20; row <= 20; ++row)
    {
        for (int column = -125; column <= 125; ++column)
        {
            draws.push_back({{float(column) * 40, float(row) * 40, 350}, 18});
        }
    }
    draws.push_back({{5000, 0, 0}, 16, true});
    const auto movingIndex = draws.size() - 1;
    SceneryVisibility visibility;
    visibility.Build(std::span<const Draw>(draws));
    std::vector<std::size_t> candidates;
    auto projection = ExteriorDepthProjection(RoomProjection(), 5);
    for (const float shift : {-.8f, 0.f, .8f})
    {
        const SphereFrustum frustum(CropWindowClip(projection, shift - .1f, -.15f, shift + .1f, .15f));
        visibility.Query(frustum, candidates);
        std::vector<std::size_t> expected;
        for (std::size_t index = 0; index < draws.size(); ++index)
        {
            const auto& draw = draws[index];
            if (draw.motion || frustum.Visible(draw.center, draw.radius))
            {
                expected.push_back(index);
            }
        }
        Require(candidates == expected && candidates.size() > 1 && candidates.size() < draws.size() / 100 &&
                    candidates.back() == movingIndex,
                "scenery indexing changed draw order, dropped moving scenery, or retained offscreen draws");
    }
    visibility.Build(std::span<const Draw>{});
    visibility.Query(SphereFrustum(projection), candidates);
    Require(candidates.empty(), "an empty snapshot reused the previous scene's candidates");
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
                      {"camera-independent window reveal", CheckWindowReveal},
                      {"shared window scenery passes", CheckWindowSceneryPasses},
                      {"indexed window scenery", CheckSceneryVisibility},
                      {"independent exterior depth", CheckExteriorDepth},
                      {"stable projection", CheckStableProjection},
                      {"exterior sample scale", CheckExteriorSampleScale},
                      {"scene viewport", CheckSceneViewport},
                      {"native room depth projection", CheckRoomDepthProjection},
                      {"stereo projection", CheckStereoProjection},
                      {"stereo viewport", CheckStereoViewport}});
}
