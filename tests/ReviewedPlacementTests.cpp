// Replay reviewed building placements through the live mapping pipeline.
#include "TestSupport.h"
#include "windows/MappingSnapshot.h"
#include "windows/WindowPlacementRules.h"
#include <map>
#include <numbers>

namespace
{
using namespace ws;
using test::Require;

struct CapturedMesh
{
    const char* model;
    const char* shape;
};

struct CapturedPane
{
    Vec3 center, normal;
    float width, height;
    std::uint32_t owner;
    size_t mesh;
};

struct ExpectedPlacement
{
    size_t interior;
    int exterior;
    Vec3 center, outward;
    float radius, heightTolerance, angleTolerance;
};

struct PlacementCapture
{
    std::uint32_t cell, host;
    Vec3 entrance;
    Mat4 doorPortal;
    HostVolume hostVolume;
    std::span<const CapturedMesh> meshes;
    std::span<const CapturedPane> inside, outside;
    std::span<const FramedWindowCircle> framedCircles;
    std::span<const ExpectedPlacement> expected;
    std::span<const size_t> excluded{};
};

#include "fixtures/ReviewedPlacementCaptures.h"
#include "fixtures/CandlehearthPlacementCapture.h"

struct ReplayPanes
{
    std::vector<WindowSurface> surfaces;
    std::vector<MappingSource> sources;
};

// Reconstruct the surface inputs without loading Skyrim or the original meshes.
ReplayPanes ReadPanes(std::span<const CapturedPane> panes, std::span<const CapturedMesh> meshes, bool reverse)
{
    ReplayPanes result;
    for (const auto& pane : panes)
    {
        result.surfaces.push_back(
            {pane.center, pane.normal, pane.width, pane.height, .5f * std::hypot(pane.width, pane.height)});
        const auto& mesh = meshes[pane.mesh];
        result.sources.push_back({pane.owner, mesh.model, mesh.shape, {}});
    }
    if (reverse)
    {
        std::reverse(result.surfaces.begin(), result.surfaces.end());
        std::reverse(result.sources.begin(), result.sources.end());
    }
    return result;
}

// Recover the test anchor's captured index after the input order is reversed.
size_t ReplayIndex(size_t index, size_t count, bool reverse)
{
    return reverse ? count - 1 - index : index;
}

// Check the assigned opening and the actual portal used to render the view.
void CheckReviewedPose(const ExpectedPlacement& label, const WindowSurface& pane,
                       const WindowPlacement& placement, int counterpart, Mat4& rendered)
{
    Require(placement.valid, "reviewed window has no placement");
    Require(placement.matched == (counterpart >= 0) && placement.exterior == counterpart,
            "reviewed window has the wrong exterior opening");
    Mat4 assigned{};
    Require(Inverse(placement.portal, assigned) && Inverse(FacadeWindowPortal(placement), rendered),
            "reviewed portal has an invalid transform");
    const auto outward = WindowUnit(label.outward);
    const float minimumFacing = std::cos(label.angleTolerance * std::numbers::pi_v<float> / 180);
    for (const auto& inverse : {assigned, rendered})
    {
        const auto offset = Transform(inverse, pane.center) - label.center;
        if (std::hypot(offset.x, offset.y) > label.radius + .03f ||
            std::abs(offset.z) > label.heightTolerance)
        {
            throw std::runtime_error(std::string(MappingPlacementMethod(placement.method)) +
                                     " placement is outside the expected position tolerance by offset (" +
                                     std::to_string(offset.x) + ", " + std::to_string(offset.y) + ", " +
                                     std::to_string(offset.z) + ")");
        }
        const auto eyeDirection = WindowUnit(TransformDirection(inverse, pane.normal));
        Require(WindowDot(eyeDirection, outward) <= -minimumFacing,
                "reviewed window faces inward or away from its expected direction");
    }
}

// Require equal pitch and a centered group, in the same order as the indoor windows.
void CheckSharedSlots(const PlacementCapture& capture, std::span<const Mat4> rendered)
{
    std::map<int, std::vector<const ExpectedPlacement*>> groups;
    for (const auto& label : capture.expected)
    {
        if (label.exterior >= 0)
        {
            groups[label.exterior].push_back(&label);
        }
    }
    size_t shared = 0;
    for (auto& [exterior, labels] : groups)
    {
        if (labels.size() < 2)
        {
            continue;
        }
        ++shared;
        const auto& target = capture.outside[exterior];
        const auto normal = capture.inside[labels.front()->interior].normal;
        const Vec3 indoorTangent{normal.y, -normal.x, 0},
            exteriorTangent{-target.normal.y, target.normal.x, 0};
        std::sort(labels.begin(), labels.end(),
                  [&](const ExpectedPlacement* first, const ExpectedPlacement* second)
                  {
                      return WindowDot(capture.inside[first->interior].center -
                                           capture.inside[second->interior].center,
                                       indoorTangent) < 0;
                  });
        const float pitch = target.width / static_cast<float>(labels.size());
        for (size_t position = 0; position < labels.size(); ++position)
        {
            const auto index = labels[position]->interior;
            const auto& pane = capture.inside[index];
            const auto delta = Transform(rendered[index], pane.center) - target.center;
            const float expectedOffset = -.5f * target.width + pitch * (static_cast<float>(position) + .5f);
            Require(std::abs(WindowDot(delta, exteriorTangent) - expectedOffset) < .03f,
                    "shared window slots are uneven, off-center, or in the wrong order");
            Require(std::abs(delta.z) < .03f && std::abs(WindowDot(delta, target.normal)) < .03f,
                    "a shared slot drifted away from its aperture plane");
            const Vec3 paneWidth{pane.width * indoorTangent.x, pane.width * indoorTangent.y, 0};
            Require(std::abs(WindowDot(TransformDirection(rendered[index], paneWidth), exteriorTangent)) <=
                        pitch,
                    "a shared view overlaps another slot");
        }
    }
    Require(shared == (capture.cell == 0x00016A04 ? 3 : 0), "reviewed shared-opening coverage changed");
}

// Change the exterior world frame and reference identifiers while preserving the scene geometry.
void RelocateCapture(ReplayPanes& inside, ReplayPanes& outside, std::span<FramedWindowCircle> frames,
                     const Mat4& transform)
{
    const auto moveSurface = [&](WindowSurface& pane)
    {
        pane.center = Transform(transform, pane.center);
        pane.normal = TransformDirection(transform, pane.normal);
    };
    for (auto& pane : outside.surfaces)
    {
        moveSurface(pane);
    }
    for (auto* panes : {&inside, &outside})
    {
        for (auto& source : panes->sources)
        {
            if (source.owner)
            {
                source.owner ^= 0x03000000;
            }
        }
    }
    for (auto& frame : frames)
    {
        frame.circle.center = Transform(transform, frame.circle.center);
        for (auto& pane : frame.surfaces)
        {
            moveSurface(pane);
        }
    }
}

// Check every reviewed position after reordering or relocating the captured inputs.
void CheckCapture(const PlacementCapture& capture)
{
    auto moved = Mat4::Identity();
    moved.m[0][0] = moved.m[1][1] = 0;
    moved.m[0][1] = -1;
    moved.m[1][0] = 1;
    moved.m[0][3] = 4096;
    moved.m[1][3] = -8192;
    moved.m[2][3] = 768;
    for (const auto& transform : {Mat4::Identity(), moved})
    {
        for (const bool reverse : {false, true})
        {
            Mat4 inverse{};
            Require(Inverse(transform, inverse), "fixture transform is singular");
            auto inside = ReadPanes(capture.inside, capture.meshes, reverse);
            auto outside = ReadPanes(capture.outside, capture.meshes, reverse);
            std::vector<FramedWindowCircle> frames(capture.framedCircles.begin(),
                                                   capture.framedCircles.end());
            RelocateCapture(inside, outside, frames, transform);
            WindowMatchReport report;
            const HostVolume host{capture.hostVolume.worldToBox * inverse, capture.hostVolume.valid};
            const WindowPlacementInput input{capture.doorPortal * inverse,
                                             host,
                                             Transform(transform, capture.entrance),
                                             inside.surfaces,
                                             outside.surfaces,
                                             inside.sources,
                                             outside.sources,
                                             frames};
            const auto placements = PlaceWindows(input, report, {});
            for (const auto index : capture.excluded)
            {
                const auto surface = ReplayIndex(index, inside.surfaces.size(), reverse);
                Require(!placements[surface].valid &&
                            placements[surface].method == WindowPlacementMethod::Overlay &&
                            std::none_of(report.interiorOpenings.begin(), report.interiorOpenings.end(),
                                         [&](const WindowOpening& opening)
                                         {
                                             return std::find(opening.pieces.begin(), opening.pieces.end(),
                                                              surface) != opening.pieces.end();
                                         }),
                        "excluded panel participated in window correspondence");
            }
            size_t failures = 0;
            std::vector<Mat4> rendered(capture.inside.size());
            for (auto label : capture.expected)
            {
                label.center = Transform(transform, label.center);
                label.outward = TransformDirection(transform, label.outward);
                const auto interior = ReplayIndex(label.interior, inside.surfaces.size(), reverse);
                const int exterior =
                    label.exterior < 0
                        ? -1
                        : static_cast<int>(ReplayIndex(label.exterior, outside.surfaces.size(), reverse));
                try
                {
                    CheckReviewedPose(label, inside.surfaces[interior], placements[interior], exterior,
                                      rendered[label.interior]);
                    rendered[label.interior] = inverse * rendered[label.interior];
                }
                catch (const std::exception& error)
                {
                    ++failures;
                    std::cerr << "Interior surface " << label.interior << ", exterior "
                              << placements[interior].exterior << ": " << error.what() << '\n';
                }
            }
            Require(failures == 0, "capture disagrees with reviewed placements");
            CheckSharedSlots(capture, rendered);
        }
    }
}

} // namespace

// Run the reviewed placement captures.
int main()
{
    return test::Run({{"Jorrvaskr reviewed windows", [] { CheckCapture(jorrvaskrCapture); }},
                      {"Blue Palace reviewed windows", [] { CheckCapture(bluePalaceCapture); }},
                      {"Candlehearth reviewed windows", [] { CheckCapture(candlehearthCapture); }}});
}
