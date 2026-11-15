// Replay reviewed building placements through the live mapping pipeline.
#include "TestSupport.h"
#include "scene/BuildingFacade.h"
#include "windows/MappingSnapshot.h"
#include "windows/WindowPlacementRules.h"
#include <map>
#include <numbers>
#include <numeric>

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
#include "fixtures/FacadePlacementCaptures.h"
#include "fixtures/MultipleEntrancePlacementCapture.h"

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
    Require(placement.matched == (counterpart >= 0) && (placement.exterior >= 0) == placement.matched,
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
                    const auto& placement = placements[interior];
                    if (exterior >= 0)
                    {
                        Require(std::any_of(report.exteriorOpenings.begin(), report.exteriorOpenings.end(),
                                            [&](const WindowOpening& opening)
                                            {
                                                return std::find(opening.pieces.begin(), opening.pieces.end(),
                                                                 static_cast<size_t>(exterior)) != opening.pieces.end() &&
                                                       std::find(opening.pieces.begin(), opening.pieces.end(),
                                                                 static_cast<size_t>(placement.exterior)) != opening.pieces.end();
                                            }),
                                "reviewed window was assigned to another exterior opening");
                    }
                    CheckReviewedPose(label, inside.surfaces[interior], placement, exterior, rendered[label.interior]);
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

// Build a vertical wall section from its corners in the tested facade frame.
void AddWallSection(std::vector<FacadeTriangle>& walls, Vec3 center, Vec3 outward,
                    float left, float right, float bottom, float top, float depth)
{
    const Vec3 tangent{-outward.y, outward.x, 0};
    const auto point = [&](float lateral, float height)
    {
        return center + Vec3{tangent.x * lateral + outward.x * depth,
                             tangent.y * lateral + outward.y * depth, height};
    };
    const std::array vertices{point(left, bottom), point(right, bottom), point(right, top), point(left, top)};
    const std::array<std::uint16_t, 6> indices{0, 1, 2, 0, 2, 3};
    const auto triangles = ReadFacadeTriangles(vertices, indices, std::array{IndexRange{0, 6}});
    walls.insert(walls.end(), triangles.begin(), triangles.end());
}

// Check the paired exterior glazing against the same clip plane used to draw scenery.
void CheckChapelGlazingClip(const WindowPlacement& placement, const WindowSurface& pane,
                           const WindowSurface& target)
{
    const auto portal = FacadeWindowPortal(placement);
    const float clearance = ExteriorGlazingClearance(placement, portal, pane.normal, target.frontDepth);
    const auto clip = WindowExteriorClipPlane(portal, pane.center, pane.normal, clearance);
    const Vec3 tangent{-target.normal.y, target.normal.x, 0};
    for (const float side : {-1.f, 1.f})
    {
        const float edge = side * .5f * target.width;
        const auto point = Transform(portal, target.center + Vec3{edge * tangent.x, edge * tangent.y, 0});
        Require(WindowDot({clip[0], clip[1], clip[2]}, point) + clip[3] < 0,
                "paired exterior glazing remains visible through the interior pane");
    }
}

// Reorder exterior mesh batches while preserving the surface order within each mesh.
std::vector<size_t> ChapelExteriorOrder(bool reverse)
{
    static_assert(std::accumulate(std::begin(chapelExteriorMeshSizes), std::end(chapelExteriorMeshSizes),
                                  size_t{0}) == std::size(chapelOutside));
    std::vector<size_t> order(std::size(chapelOutside));
    if (!reverse)
    {
        std::iota(order.begin(), order.end(), 0);
        return order;
    }
    auto destination = order.begin();
    size_t begin = order.size();
    for (auto mesh = std::rbegin(chapelExteriorMeshSizes); mesh != std::rend(chapelExteriorMeshSizes); ++mesh)
    {
        begin -= *mesh;
        std::iota(destination, destination + *mesh, begin);
        destination += *mesh;
    }
    return order;
}

// Compare the portal center and the physical counterpart against the reviewed capture.
void CheckChapelPlacement(size_t index, const WindowPlacement& placement, const WindowSurface& pane,
                          const WindowMatchReport& report, std::span<const size_t> exteriorOrder,
                          std::span<const WindowSurface> outside)
{
    const auto& label = chapelPlacements[index];
    const auto name = "chapel surface " + std::to_string(index);
    Require(placement.valid && placement.matched == (label.exterior >= 0), (name + " lost its placement").c_str());
    Mat4 inverse{};
    Require(Inverse(placement.portal, inverse), (name + " has a singular portal").c_str());
    // Reordered groups can select a different coplanar piece as the opening's representative.
    constexpr float centerTolerance = 4.f;
    Require(Distance2(Transform(inverse, pane.center), label.center) <= centerTolerance * centerTolerance,
            (name + " moved away from the reviewed center").c_str());
    if (placement.matched)
    {
        const auto expected = static_cast<size_t>(std::find(exteriorOrder.begin(), exteriorOrder.end(),
                                                           label.exterior) - exteriorOrder.begin());
        const auto actual = static_cast<size_t>(placement.exterior);
        Require(std::any_of(report.exteriorOpenings.begin(), report.exteriorOpenings.end(),
                            [&](const WindowOpening& opening)
                            {
                                const auto& pieces = opening.pieces;
                                return std::find(pieces.begin(), pieces.end(), expected) != pieces.end() &&
                                       std::find(pieces.begin(), pieces.end(), actual) != pieces.end();
                            }),
                (name + " changed exterior opening").c_str());
        CheckChapelGlazingClip(placement, pane, outside[actual]);
    }
}

// Replay all chapel door links against the last capture's measured exterior glazing.
void CheckChapelEntrances()
{
    const auto inside = ReadPanes(chapelInside, chapelMeshes, false);
    static_assert(std::size(chapelPlacements) == std::size(chapelInside));
    auto doors = std::to_array(chapelDoors);
    auto shells = std::to_array(chapelShells);
    for (auto& door : doors)
    {
        door.host = FindHost(std::span<const FacadeShell>(chapelShells), door.outside);
    }
    Require(std::count_if(doors.begin(), doors.end(), [](const Door& door) { return !door.host; }) == 4,
            "the chapel capture no longer reproduces the unhosted doors");
    for (const bool reverse : {false, true})
    {
        if (reverse)
        {
            std::reverse(doors.begin(), doors.end());
            std::reverse(shells.begin(), shells.end());
        }
        const auto exteriorOrder = ChapelExteriorOrder(reverse);
        for (const auto& door : doors)
        {
            // Only the used door needs to have been retained by the transition search.
            const auto facade = BindBuildingFacade(door, shells, doors, std::span(&door, 1));
            Require(facade.anchor.exterior == reviewedChapelEntrance,
                    "a chapel door changed the placement anchor");
            std::vector<CapturedPane> selected;
            for (const auto surface : exteriorOrder)
            {
                const auto& pane = chapelOutside[surface];
                if (std::find(facade.owners.begin(), facade.owners.end(), pane.owner) != facade.owners.end())
                {
                    selected.push_back(pane);
                }
            }
            Require(selected.size() == std::size(chapelOutside), "an entrance lost exterior glazing shells");
            const auto outside = ReadPanes(selected, chapelMeshes, false);
            const auto portal = ExteriorToInterior(facade.anchor.inside, facade.anchor.insideYaw,
                                                   facade.anchor.outside, facade.anchor.outsideYaw);
            const WindowPlacementInput input{portal, facade.volume, facade.anchor.outside,
                                             inside.surfaces, outside.surfaces, inside.sources, outside.sources, {}};
            WindowMatchReport report;
            const auto placements = PlaceWindows(input, report, {});
            for (size_t index = 0; index < placements.size(); ++index)
            {
                CheckChapelPlacement(index, placements[index], inside.surfaces[index], report, exteriorOrder,
                                     outside.surfaces);
            }
        }
    }
}

// Keep independent facades and distant links out of the placement anchor selection.
void CheckUnrelatedFacadeEntrances()
{
    const std::array shells{
        FacadeShell{10, {}, 0, MakeHostVolume(Mat4::Identity(), {-100, -500, 0}, {100, 500, 500})},
        FacadeShell{20, {}, 0, MakeHostVolume(Mat4::Identity(), {1000, -500, 0}, {1200, 500, 500})},
        FacadeShell{30, {}, 0, MakeHostVolume(Mat4::Identity(), {40, -400, 0}, {400, 400, 500})}};
    const std::array doors{Door{1, 0, 100, 1, 10, {0, -520, 100}},
                           Door{2, 0, 100, 1, 20, {1100, -520, 100}},
                           Door{3, 0, 200, 1, 30, {300, 0, 100}},
                           Door{4, 0, 100, 2, 30, {300, 0, 100}}};
    const Door vestibule{5, 0, 100, 1, 0, {300, 0, 100}};
    const auto connected = BindBuildingFacade(vestibule, shells, doors);
    Require(connected.anchor.exterior == doors[0].exterior && connected.owners == std::vector<std::uint32_t>{10},
            "an entrance to another cell or worldspace claimed the vestibule");
    const auto independent = BindBuildingFacade(doors[1], shells, doors);
    Require(independent.anchor.exterior == doors[1].exterior && independent.owners == std::vector<std::uint32_t>{20},
            "a disconnected building lost its own placement anchor");
    const Door remote{6, 0, 100, 1, 0, {4800, 0, 100}};
    const auto unbound = BindBuildingFacade(remote, shells, doors);
    Require(unbound.anchor.exterior == remote.exterior && unbound.owners.empty(),
            "a distant unhosted entrance took over a different building's facade");
}

// Ensure attached exterior windows and their trim sit behind the rendered Mistveil portal.
void CheckKeepAttachedWindows()
{
    const auto& capture = keepFacadeCapture;
    const auto inside = ReadPanes(capture.inside, capture.meshes, false);
    const auto outside = ReadPanes(capture.outside, capture.meshes, false);
    const WindowPlacementInput input{capture.doorPortal, capture.hostVolume, capture.entrance,
                                     inside.surfaces, outside.surfaces, inside.sources, outside.sources, {}};
    std::vector<FacadeTriangle> walls, details;
    for (const auto& label : capture.expected)
    {
        const auto& pane = capture.outside[label.exterior];
        AddWallSection(walls, pane.center, pane.normal, -15, 15, -30, 100, 8);
        AddWallSection(details, pane.center, pane.normal, -15, 15, -30, 100, 20.77f);
        AddWallSection(details, pane.center, pane.normal, -15, 15, -30, 100, 110);
    }
    const std::array wallMeshes{std::span<const FacadeTriangle>(walls)};
    const std::array detailMeshes{std::span<const FacadeTriangle>(details)};
    WindowMatchReport report;
    const auto placements = PlaceWindows(input, report, wallMeshes, wallMeshes, detailMeshes);
    for (const auto& label : capture.expected)
    {
        const auto& insidePane = inside.surfaces[label.interior];
        const auto& exteriorPane = outside.surfaces[label.exterior];
        Mat4 rendered{};
        CheckReviewedPose(label, insidePane, placements[label.interior], label.exterior, rendered);
        const auto anchor = Transform(rendered, insidePane.center);
        const float depth = WindowDot(anchor - exteriorPane.center, exteriorPane.normal);
        Require(std::abs(depth - 20.77f) < .1f,
                "the rendered window must clear attached glazing without moving to distant scenery");
    }
}

// Verify that paired rows of glazing at the inn use the corresponding measured exterior lights.
void CheckInnWindowRows()
{
    const auto& capture = innFacadeCapture;
    const auto inside = ReadPanes(capture.inside, capture.meshes, false);
    const auto outside = ReadPanes(capture.outside, capture.meshes, false);
    const WindowPlacementInput input{capture.doorPortal, capture.hostVolume, capture.entrance,
                                     inside.surfaces, outside.surfaces, inside.sources, outside.sources, {}};
    WindowMatchReport report;
    const auto placements = PlaceWindows(input, report, {});
    constexpr std::array pairs{std::array{0, 1, 0, 1}, std::array{4, 5, 4, 5},
                               std::array{14, 15, 8, 9}, std::array{22, 23, 12, 13},
                               std::array{9, 10, 16, 17}};
    for (const auto& pair : pairs)
    {
        for (size_t level = 0; level < 2; ++level)
        {
            const auto& placement = placements[pair[level]];
            Require(placement.valid && placement.matched, "a corresponding exterior light became an estimate");
            const auto& target = outside.surfaces[placement.exterior];
            const auto& expected = outside.surfaces[pair[level + 2]];
            Require(std::abs(target.center.z - expected.center.z) < .1f &&
                        WindowDot(target.normal, expected.normal) > .999f,
                    "a paired light moved to a different row or facade");
        }
    }
}

// Replay the captured tower and check the lower ring and two types of wall obstruction.
void CheckCollegeFacades()
{
    const auto& capture = collegeFacadeCapture;
    const auto inside = ReadPanes(capture.inside, capture.meshes, false);
    const auto outside = ReadPanes(capture.outside, capture.meshes, false);
    const WindowPlacementInput input{capture.doorPortal, capture.hostVolume, capture.entrance,
                                     inside.surfaces, outside.surfaces, inside.sources, outside.sources,
                                     capture.framedCircles};
    WindowMatchReport report;
    const auto placements = PlaceWindows(input, report, {});
    const auto views = CurrentWindowViews(report, placements);
    size_t smallWindows = 0;
    for (size_t index = 0; index < views.size(); ++index)
    {
        const auto& surface = report.interiorOpenings[index].surface;
        const auto& placement = placements[report.interiorOpenings[index].pieces.front()];
        if (placement.method == WindowPlacementMethod::Curve && surface.height < surface.width)
        {
            ++smallWindows;
            Require(std::abs(views[index].center.z - capture.framedCircles.front().circle.center.z) < 1.f,
                    "an upper window in this interior cell skipped to a higher exterior storey");
        }
    }
    Require(smallWindows >= 10, "the small curved windows lost their facade registration");

    for (const size_t pane : {12, 17, 24, 39})
    {
        const auto opening = std::find_if(report.interiorOpenings.begin(), report.interiorOpenings.end(),
                                          [&](const WindowOpening& item) { return item.pieces.front() == pane; });
        Require(opening != report.interiorOpenings.end(), "the captured long window is missing");
        const auto view = views[opening - report.interiorOpenings.begin()];
        Require(view.valid && view.target < 0 && placements[pane].method == WindowPlacementMethod::Curve,
                "the captured long window lost its inferred bay");

        const float width = opening->surface.width / view.scale;
        const float height = opening->surface.height / view.scale;
        const auto interiorCenter = opening->surface.center;
        const bool blockedCenter = pane == 12 || pane == 24;
        std::vector<FacadeTriangle> walls;
        if (blockedCenter)
        {
            // A faceted projection covers the center, but offers no single wall across the aperture.
            AddWallSection(walls, view.center, view.normal, -.6f * width, 0, -height, height, width);
            AddWallSection(walls, view.center, view.normal, 0, .6f * width, -height, height, .9f * width);
        }
        else
        {
            AddWallSection(walls, view.center, view.normal, -2 * width, 2 * width, -height, height, 12);
            const float side = pane == 17 ? -1.f : 1.f;
            const float edge = side * .2f * width, end = side * 2 * width;
            AddWallSection(walls, view.center, view.normal, std::min(edge, end), std::max(edge, end),
                           -height, height, width);
        }
        const std::array meshes{std::span<const FacadeTriangle>(walls)};
        const auto fitted = PlaceWindows(input, report, meshes, meshes);
        const auto& result = fitted[pane];
        Mat4 inverse{};
        Require(result.valid && result.facadeSupported && Inverse(FacadeWindowPortal(result), inverse),
                "the obstructed curved bay did not find a usable facade");
        const auto actual = Transform(inverse, interiorCenter);
        const auto offset = actual - view.center;
        const Vec3 tangent{-view.normal.y, view.normal.x, 0};
        if (blockedCenter)
        {
            Require(WindowDot(offset, view.normal) >= width - .1f &&
                        std::abs(WindowDot(offset, tangent)) < 1.f,
                    "the near-door bay remained behind the projecting wall");
        }
        else
        {
            Require(std::abs(WindowDot(offset, view.normal) - 12.f) < 1.f &&
                        std::abs(WindowDot(offset, tangent)) >= .3f * width - 1.f &&
                        result.facadeClearance < 1.f,
                    "the next curved bay did not move beside the projecting wall");
        }
    }
}

} // namespace

// Run the reviewed placement captures.
int main()
{
    return test::Run({{"Jorrvaskr reviewed windows", [] { CheckCapture(jorrvaskrCapture); }},
                      {"Blue Palace reviewed windows", [] { CheckCapture(bluePalaceCapture); }},
                      {"Candlehearth reviewed windows", [] { CheckCapture(candlehearthCapture); }},
                      {"Chapel placement is shared by all exterior doors", CheckChapelEntrances},
                      {"Independent and remote doors keep separate facades", CheckUnrelatedFacadeEntrances},
                      {"Mistveil reviewed stacked lights", [] { CheckCapture(keepFacadeCapture); }},
                      {"Mistveil attached exterior windows", CheckKeepAttachedWindows},
                      {"Inn measured glazing rows stay aligned", CheckInnWindowRows},
                      {"College curved windows and wall obstructions", CheckCollegeFacades}});
}
