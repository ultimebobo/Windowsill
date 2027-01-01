// Replay reviewed building placements through the live mapping pipeline.
#include "TestSupport.h"
#include "config/LiveSettings.h"
#include "rendering/WindowVisibility.h"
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

struct CapturedWall
{
    Vec3 center, outward;
    float halfWidth, bottom, top;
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
    bool measureOpeningCenters{};
    HostVolume entranceVolume{};
    std::uint32_t entranceOwner{};
};

#include "fixtures/ReviewedPlacementCaptures.h"
#include "fixtures/CandlehearthPlacementCapture.h"
#include "fixtures/FacadePlacementCaptures.h"
#include "fixtures/MultipleEntrancePlacementCapture.h"
#include "fixtures/RotatedInnPlacementCapture.h"
#include "fixtures/SplitInnPlacementCapture.h"
#include "fixtures/DoorwayLevelPlacementCapture.h"
#include "fixtures/CathedralPlacementCapture.h"
#include "fixtures/CathedralEntrancePlacementCapture.h"
#include "fixtures/StreetWingPlacementCapture.h"
#include "fixtures/PairedDoorHallCapture.h"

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

// Reconstruct vertical opaque faces from the captured entrance shell's oriented bounds.
std::vector<FacadeTriangle> ReadEntranceShellWalls(const HostVolume& volume)
{
    Mat4 toWorld{};
    if (!volume.valid || !Inverse(volume.worldToBox, toWorld))
    {
        return {};
    }
    const std::array<Vec3, 8> corners{{{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
                                      {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}}};
    std::array<Vec3, 8> positions;
    std::transform(corners.begin(), corners.end(), positions.begin(),
                    [&](Vec3 point) { return Transform(toWorld, point); });
    constexpr std::array<std::uint16_t, 24> indices{0, 1, 5, 0, 5, 4, 1, 2, 6, 1, 6, 5,
                                                  2, 3, 7, 2, 7, 6, 3, 0, 4, 3, 4, 7};
    return ReadFacadeTriangles(positions, indices, std::array{IndexRange{0, 24}});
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
                                             frames,
                                             {capture.entranceVolume.worldToBox * inverse, capture.entranceVolume.valid},
                                             capture.entranceOwner ? capture.entranceOwner ^ 0x03000000 : 0};
            const auto entranceWalls = ReadEntranceShellWalls(input.entranceVolume);
            const std::array entranceMeshes{std::span<const FacadeTriangle>(entranceWalls)};
            const auto placements = PlaceWindows(input, report, {}, {}, {}, entranceMeshes);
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
                    const auto* pane = &inside.surfaces[interior];
                    if (capture.measureOpeningCenters)
                    {
                        const auto opening = std::find_if(
                            report.interiorOpenings.begin(), report.interiorOpenings.end(),
                            [&](const WindowOpening& candidate)
                            {
                                const auto& pieces = candidate.pieces;
                                return std::find(pieces.begin(), pieces.end(), interior) != pieces.end();
                            });
                        Require(opening != report.interiorOpenings.end(), "reviewed window lost its opening");
                        pane = &opening->surface;
                    }
                    CheckReviewedPose(label, *pane, placement, exterior, rendered[label.interior]);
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
            if (!capture.measureOpeningCenters)
            {
                CheckSharedSlots(capture, rendered);
            }
        }
    }
}

// Sweep a dense captured room through the renderer's visibility selection without dropping glass.
void CheckDenseRoomVisibility()
{
    struct Window
    {
        WindowSurface pane;
    };
    const auto captured = ReadPanes(recapturedCathedralCapture.inside, recapturedCathedralCapture.meshes, false);
    std::vector<Window> windows;
    Vec3 eye{};
    for (const auto& pane : captured.surfaces)
    {
        windows.push_back({pane});
        eye = eye + pane.center;
    }
    eye = {eye.x / windows.size(), eye.y / windows.size(), eye.z / windows.size()};
    const LiveSettings settings;
    size_t maximumVisible = 0;
    for (float yawDegrees : {0.f, 5.f, 10.f, 15.f, 20.f})
    {
        for (float pitchDegrees : {30.f, 35.f, 40.f, 45.f})
        {
            const float yaw = yawDegrees * std::numbers::pi_v<float> / 180;
            const float pitch = pitchDegrees * std::numbers::pi_v<float> / 180;
            const Vec3 forward{std::cos(yaw) * std::cos(pitch), std::sin(yaw) * std::cos(pitch), std::sin(pitch)};
            const Vec3 right{-std::sin(yaw), std::cos(yaw), 0};
            const Vec3 up{-std::cos(yaw) * std::sin(pitch), -std::sin(yaw) * std::sin(pitch), std::cos(pitch)};
            const float vertical = std::tan(35.f * std::numbers::pi_v<float> / 180);
            const float horizontal = vertical * 3440.f / 1440;
            Mat4 view{};
            const Vec3 rows[]{right, up, forward, forward};
            const float scales[]{1 / horizontal, 1 / vertical, 6000.f / 5985, 1};
            for (unsigned row = 0; row < 4; ++row)
            {
                view.m[row][0] = rows[row].x * scales[row];
                view.m[row][1] = rows[row].y * scales[row];
                view.m[row][2] = rows[row].z * scales[row];
                view.m[row][3] = -WindowDot(rows[row], eye) * scales[row];
            }
            view.m[2][3] -= 15.f * 6000 / 5985;
            const auto visible = SelectVisibleWindows(std::span<const Window>(windows), view, eye,
                                                       settings.paneRange, settings.maxPanes);
            const SphereFrustum frustum(view);
            size_t expected = 0;
            for (const auto& window : windows)
            {
                if (Distance2(window.pane.center, eye) <= settings.paneRange * settings.paneRange &&
                    frustum.Visible(window.pane.center, window.pane.radius))
                {
                    ++expected;
                    Require(std::find(visible.begin(), visible.end(), &window) != visible.end(),
                            "camera movement dropped an in-view glass surface under the default settings");
                }
            }
            Require(visible.size() == expected, "window selection retained out-of-view surfaces");
            maximumVisible = std::max(maximumVisible, expected);
        }
    }
    Require(maximumVisible > 96, "dense room regression no longer exceeds the former pane limit");
}

// Require independent multipart evidence and preserve existing isolated-pane placements.
void CheckCathedralCompletionEvidence()
{
    enum class Evidence
    {
        Measured,
        Ambiguous,
        Resized,
        Displaced,
        Reversed,
        SingleAnchor
    };
    for (const auto evidence : {Evidence::Measured, Evidence::Ambiguous, Evidence::Resized,
                                Evidence::Displaced, Evidence::Reversed, Evidence::SingleAnchor})
    {
        auto inside = ReadPanes(cathedralInside, cathedralMeshes, false);
        auto outside = ReadPanes(cathedralOutside, cathedralMeshes, false);
        for (const auto index : {19, 20, 21, 30, 31})
        {
            auto& pane = outside.surfaces[index];
            switch (evidence)
            {
            case Evidence::Ambiguous:
            {
                auto duplicate = pane;
                duplicate.center = duplicate.center + Vec3{8 * pane.normal.x, 8 * pane.normal.y, 0};
                outside.surfaces.push_back(duplicate);
                const auto source = outside.sources[index];
                outside.sources.push_back(source);
                break;
            }
            case Evidence::Resized:
                pane.height *= 1.5f;
                break;
            case Evidence::Displaced:
                pane.center.z += 100;
                break;
            case Evidence::Reversed:
                pane.normal = Vec3{} - pane.normal;
                break;
            default:
                break;
            }
        }
        if (evidence == Evidence::SingleAnchor)
        {
            outside.surfaces[0].height = 0;
        }
        const WindowPlacementInput input{cathedralCapture.doorPortal, cathedralCapture.hostVolume,
                                         cathedralCapture.entrance, inside.surfaces, outside.surfaces,
                                         inside.sources, outside.sources, {}};
        WindowMatchReport report;
        const auto placements = PlaceWindows(input, report, {});
        Require(placements[203].matched == (evidence == Evidence::Measured),
                "decorative glazing completion ignored missing or incompatible geometric evidence");
        if (evidence == Evidence::Measured)
        {
            const auto& large = placements[203];
            for (const auto piece : {196, 197, 198, 202, 203})
            {
                Require(placements[piece].exterior == large.exterior,
                        "a completed multipart opening received inconsistent portals");
                for (size_t row = 0; row < 4; ++row)
                {
                    Require(std::equal(std::begin(placements[piece].portal.m[row]),
                                        std::end(placements[piece].portal.m[row]), std::begin(large.portal.m[row])),
                            "a completed multipart opening received inconsistent portals");
                }
            }
            Require(placements[205].matched && placements[206].exterior == placements[205].exterior,
                    "the smaller decorative opening lost its measured counterpart");
            std::vector<std::uint32_t> exteriorOwners;
            for (const auto& source : outside.sources)
            {
                exteriorOwners.push_back(source.owner);
            }
            const auto original = AlignWindows(inside.surfaces, outside.surfaces, input.doorPortal,
                                                input.hostVolume, input.entrance, nullptr, {}, exteriorOwners);
            for (const auto piece : {135, 242})
            {
                Require(placements[piece].matched == original[piece].matched &&
                            placements[piece].exterior == original[piece].exterior,
                        "multipart completion reassigned an isolated pane");
                for (size_t row = 0; row < 4; ++row)
                {
                    Require(std::equal(std::begin(placements[piece].portal.m[row]),
                                        std::end(placements[piece].portal.m[row]),
                                        std::begin(original[piece].portal.m[row])),
                            "multipart completion moved an isolated pane");
                }
            }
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

// Reconstruct measured wall sections in the outdoor coordinate system.
std::vector<FacadeTriangle> ReadWallSections(std::span<const CapturedWall> sections, const Mat4& portal)
{
    Mat4 outdoor{};
    Require(Inverse(portal, outdoor), "the doorway frame is singular");
    std::vector<FacadeTriangle> walls;
    for (const auto& section : sections)
    {
        const auto center = Transform(outdoor, section.center);
        const auto normal = WindowUnit(TransformDirection(outdoor, section.outward));
        AddWallSection(walls, center, normal, -section.halfWidth, section.halfWidth, section.bottom, section.top, 0);
    }
    return walls;
}

// Replay the four reviewed street-level targets using the same shell selection and placement as rendering.
void CheckStreetShopDoorwayLevel()
{
    const auto facade = BindBuildingFacade(streetShopDoor, streetShopShells, std::span(&streetShopDoor, 1));
    Require(facade.owners == std::vector<std::uint32_t>{streetShopDoor.host},
            "unclaimed towers that span the storefront from base to roof entered its facade");
    const std::array ownedEntrances{HostEntrance{streetShopDoor.host, streetShopDoor.cell},
                                    HostEntrance{streetShopShells[0].owner, streetShopDoor.cell}};
    const auto withOwnDoor = ConnectedHostShells(std::span<const FacadeShell>(streetShopShells),
                                                 streetShopDoor.host, ownedEntrances, streetShopDoor.cell);
    Require(std::find(withOwnDoor.begin(), withOwnDoor.end(), size_t{0}) != withOwnDoor.end(),
            "height alone excluded a shell with positive entrance evidence");

    std::vector<CapturedPane> exterior;
    for (const auto& pane : streetShopOutside)
    {
        if (pane.owner == facade.anchor.host)
        {
            exterior.push_back(pane);
        }
    }
    const auto& door = facade.anchor;
    const auto portal = ExteriorToInterior(door.inside, door.insideYaw, door.outside, door.outsideYaw);
    const auto hostWalls = ReadWallSections(streetShopWalls, portal);
    const auto adjacentWalls = ReadWallSections(adjoiningShopWalls, portal);
    const std::array hostMesh{std::span(hostWalls)};
    const std::array localWalls{std::span(adjacentWalls), std::span(hostWalls)};
    for (const bool reverse : {false, true})
    {
        const auto inside = ReadPanes(streetShopInside, streetShopMeshes, reverse);
        const auto outside = ReadPanes(exterior, streetShopMeshes, reverse);
        const WindowPlacementInput input{portal, facade.volume, door.outside, inside.surfaces, outside.surfaces,
                                         inside.sources, outside.sources, {}, facade.entranceVolume, door.host};
        WindowMatchReport report;
        const auto placements = PlaceWindows(input, report, hostMesh, hostMesh, {}, localWalls);
        for (const auto& label : streetShopExpected)
        {
            const auto pane = ReplayIndex(label.interior, inside.surfaces.size(), reverse);
            const auto counterpart = label.exterior < 0
                                         ? -1
                                         : static_cast<int>(ReplayIndex(label.exterior, outside.surfaces.size(), reverse));
            Mat4 pose{};
            CheckReviewedPose(label, inside.surfaces[pane], placements[pane], counterpart, pose);
            Require(placements[pane].facadeSupported && placements[pane].exterior == counterpart,
                    "a ground-floor storefront view lost its reviewed wall or glazing");
        }
    }
}

// Preserve the entrance level for panes the neighborhood fit previously moved upstairs.
void CheckInnDoorwayLevel()
{
    const auto facade = BindBuildingFacade(splitInnDoors[0], splitInnShells, splitInnDoors);
    const auto& door = facade.anchor;
    const auto portal = ExteriorToInterior(door.inside, door.insideYaw, door.outside, door.outsideYaw);
    std::vector<CapturedPane> interior, exterior;
    std::vector<size_t> indices;
    for (size_t index = 0; index < std::size(splitInnInside); ++index)
    {
        const auto& pane = splitInnInside[index];
        if (facade.interiorHeight.Contains(pane.center.z))
        {
            interior.push_back(pane);
            indices.push_back(index);
        }
    }
    for (const auto& pane : splitInnOutside)
    {
        if (pane.owner == door.host)
        {
            exterior.push_back(pane);
        }
    }
    const auto inside = ReadPanes(interior, splitInnMeshes, false);
    const auto outside = ReadPanes(exterior, splitInnMeshes, false);
    const auto walls = ReadWallSections(innGroundWalls, portal);
    const std::array wallMeshes{std::span(walls)};
    const WindowPlacementInput input{portal, facade.volume, door.outside, inside.surfaces, outside.surfaces,
                                     inside.sources, outside.sources, {}, facade.entranceVolume, door.host};
    WindowMatchReport report;
    const auto placements = PlaceWindows(input, report, wallMeshes, wallMeshes, {}, wallMeshes);
    const auto check = [&](std::span<const size_t> groundPanes)
    {
        for (const auto capturedIndex : groundPanes)
        {
            const size_t index = std::find(indices.begin(), indices.end(), capturedIndex) - indices.begin();
            Require(index < indices.size(), "the replay dropped a captured ground-floor pane");
            const auto& pane = inside.surfaces[index];
            const auto& placement = placements[index];
            Mat4 rendered{};
            Require(placement.valid && placement.facadeSupported && Inverse(FacadeWindowPortal(placement), rendered),
                    "there is no supported ground-floor view for the captured pane");
            const auto point = Transform(rendered, pane.center);
            const auto outward = WindowUnit(TransformDirection(portal,
                WindowUnit(TransformDirection(rendered, Vec3{} - pane.normal))));
            Require(std::abs(point.z - door.outside.z) < pane.height &&
                        WindowDot(outward, Vec3{} - pane.normal) > .99f,
                    "a downstairs view moved to another storey or facade");
        }
    };
    check(innGroundFront);
    check(innGroundSide);
}

// Verify a rescaled corner and upper storey with misleading doorway height and yaw.
void CheckOffsetCornerLayout()
{
    const std::array<WindowSurface, 4> inside{{
        {{-140, 0, 90}, {0, -1, 0}, 58, 64},
        {{20, 0, 96}, {0, -1, 0}, 68, 68},
        {{155, 45, 102}, {-1, 0, 0}, 50, 84},
        {{-34, 0, 338}, {0, -1, 0}, 82, 76},
    }};
    const auto exteriorPoint = [](Vec3 point)
    {
        return Vec3{3400 + .75f * point.x - point.y, -860 + point.x + .75f * point.y,
                    1400 + 1.25f * point.z};
    };
    std::vector<WindowSurface> outside;
    for (const auto& source : inside)
    {
        const Vec3 outward{.8f * source.normal.y - .6f * source.normal.x,
                           -.8f * source.normal.x - .6f * source.normal.y, 0};
        outside.push_back({exteriorPoint(source.center), outward, source.width * 1.25f, source.height * 1.25f});
    }
    // These openings preserve the longest baseline on a nearby building but lack the rest of the layout.
    for (const size_t anchor : {2, 3})
    {
        auto decoy = outside[anchor];
        decoy.center = decoy.center + Vec3{800, 600, 0};
        outside.push_back(decoy);
    }
    const std::array<MappingSource, 6> exteriorSources{{{1}, {1}, {2}, {1}, {3}, {3}}};
    std::vector<FacadeTriangle> trim;
    const auto& first = outside.front();
    AddWallSection(trim, first.center, first.normal, -25, 25, -31, 31, 13);
    const std::array details{std::span<const FacadeTriangle>(trim)};
    for (const bool incorrectYaw : {false, true})
    {
        auto door = Mat4::Identity();
        if (!incorrectYaw)
        {
            door.m[0][0] = door.m[1][1] = .6f;
            door.m[0][1] = .8f;
            door.m[1][0] = -.8f;
        }
        const WindowPlacementInput input{door, {}, Vec3{3330, -900, 1050}, inside, outside, {}, exteriorSources, {}};
        WindowMatchReport report;
        const auto placements = PlaceWindows(input, report, {}, {}, details);
        for (size_t index = 0; index < inside.size(); ++index)
        {
            const auto& target = outside[index];
            const auto& placement = placements[index];
            Require(placement.exterior == static_cast<int>(index) &&
                        placement.method == WindowPlacementMethod::Registration,
                    "the shared layout missed a measured exterior opening");
            const ExpectedPlacement expected{index, static_cast<int>(index), target.center, target.normal,
                                             .01f, .01f, .5f};
            Mat4 rendered{};
            CheckReviewedPose(expected, inside[index], placement, expected.exterior, rendered);
        }
        const auto& clipped = placements.front();
        const auto portal = FacadeWindowPortal(clipped);
        const float clearance = ExteriorGlazingClearance(clipped, portal, inside.front().normal, first.frontDepth);
        const auto plane = WindowExteriorClipPlane(portal, inside.front().center, inside.front().normal, clearance);
        for (const float depth : {13.f, 24.f})
        {
            const Vec3 point = first.center + Vec3{depth * first.normal.x, depth * first.normal.y, 0};
            const float planeDistance = WindowDot({plane[0], plane[1], plane[2]}, Transform(portal, point)) + plane[3];
            Require((planeDistance > 0) == (depth > 13), "the portal clipped scenery or kept the glazing trim");
        }
    }
}

// Decline a whole-layout correction when two measured facades provide equally good matches.
void CheckRepeatedMeasuredLayouts()
{
    const auto& capture = rotatedInnCapture;
    const auto inside = ReadPanes(capture.inside, capture.meshes, false);
    auto outside = ReadPanes(capture.outside, capture.meshes, false);
    const auto original = outside.surfaces;
    for (auto pane : original)
    {
        pane.center = pane.center + Vec3{1024, 768, 0};
        outside.surfaces.push_back(pane);
        outside.sources.push_back({3});
    }
    const WindowPlacementInput input{capture.doorPortal, capture.hostVolume, capture.entrance,
                                     inside.surfaces, outside.surfaces, inside.sources, outside.sources, {}};
    WindowMatchReport report;
    const auto placements = PlaceWindows(input, report, {});
    Require(std::none_of(placements.begin(), placements.end(),
                         [](const WindowPlacement& placement)
                         { return placement.method == WindowPlacementMethod::Registration; }),
            "registration arbitrarily chose between repeated layouts");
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

// Replay the main room, overlapping wall entrance, and remote upper-room doorway.
void CheckSplitInnEntrances()
{
    constexpr size_t main = 0, upper = 1, secondary = 2;
    const auto host = splitInnDoors[main].host;
    for (const auto entry : {main, secondary, upper})
    {
        const auto& door = splitInnDoors[entry];
        const auto facade = BindBuildingFacade(door, splitInnShells, splitInnDoors);
        Require(facade.anchor.exterior == splitInnDoors[entry == upper ? upper : main].exterior,
                "an incompatible doorway supplied the room's reference frame");
        Require(facade.owners == std::vector<std::uint32_t>{host},
                "an adjacent city wall connected independent outdoor shells to the inn");
        std::vector<CapturedPane> interiorPanes, exteriorPanes;
        std::vector<size_t> interiorIndices;
        for (size_t index = 0; index < std::size(splitInnInside); ++index)
        {
            const auto& pane = splitInnInside[index];
            if (facade.interiorHeight.Contains(pane.center.z))
            {
                interiorIndices.push_back(index);
                interiorPanes.push_back(pane);
            }
        }
        for (const auto& pane : splitInnOutside)
        {
            if (std::find(facade.owners.begin(), facade.owners.end(), pane.owner) != facade.owners.end())
            {
                exteriorPanes.push_back(pane);
            }
        }
        Require(interiorPanes.size() == (entry == upper ? 6 : 31),
                "openings from a detached room entered the same correspondence problem");
        const auto inside = ReadPanes(interiorPanes, splitInnMeshes, false);
        const auto outside = ReadPanes(exteriorPanes, splitInnMeshes, false);
        const auto& anchor = facade.anchor;
        const auto portal = ExteriorToInterior(anchor.inside, anchor.insideYaw, anchor.outside, anchor.outsideYaw);
        const WindowPlacementInput input{portal, facade.volume, anchor.outside, inside.surfaces, outside.surfaces,
                                         inside.sources, outside.sources, {}};
        WindowMatchReport report;
        const auto placements = PlaceWindows(input, report, {});
        using Pairs = std::span<const std::pair<size_t, size_t>>;
        const auto labels = entry == upper ? Pairs(splitInnUpperPairs) : Pairs(splitInnMainPairs);
        for (const auto& [interiorIndex, exteriorIndex] : labels)
        {
            const auto found = std::find(interiorIndices.begin(), interiorIndices.end(), interiorIndex);
            Require(found != interiorIndices.end(), "a reviewed window was assigned to the wrong interior room");
            const auto index = static_cast<size_t>(found - interiorIndices.begin());
            const auto& target = outside.surfaces[exteriorIndex];
            const auto label = ExpectedPlacement{index, static_cast<int>(exteriorIndex), target.center,
                                                 target.normal, .12f, .12f, .5f};
            Mat4 rendered{};
            CheckReviewedPose(label, inside.surfaces[index], placements[index], label.exterior, rendered);
            Require(placements[index].exterior == label.exterior,
                    "the window points at a different opening on the facade");
        }
    }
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

// Replay the two street-facing openings against the actual mounted window geometry.
void CheckStreetWingMountedWindows()
{
    const std::array<std::string, 2> surroundings{"exterior replica a", "exterior replica b"};
    for (const bool reverse : {false, true})
    {
        const auto inside = ReadPanes(streetWingInterior, streetWingMeshes, reverse);
        auto outside = ReadPanes(streetWingExterior, streetWingMeshes, reverse);
        for (auto& source : outside.sources)
        {
            source.attached = source.model == "mounted arch";
        }
        const WindowPlacementInput input{streetWingPortal, streetWingVolume, streetWingEntrance,
                                         inside.surfaces, outside.surfaces, inside.sources, outside.sources,
                                         {}, streetWingVolume, 14, surroundings};
        WindowMatchReport report;
        const auto placement = PlaceWindows(input, report, {});
        Require(report.interiorOpenings.size() == 2 && report.exteriorOpenings.size() == 5,
                "replica buildings competed for placement or separately mounted window bays merged");
        for (size_t piece = 0; piece < std::size(streetWingInterior); ++piece)
        {
            const auto& view = placement[ReplayIndex(piece, std::size(streetWingInterior), reverse)];
            if (piece >= 4)
            {
                Require(!view.valid, "a copy of an exterior building received a window render");
                continue;
            }
            Require(view.valid && view.matched && view.registeredFacade &&
                        outside.sources[view.exterior].owner == 11 + piece / 2,
                    "the pane did not register to its measured street-facing bay");
            Mat4 inverse{};
            Require(Inverse(FacadeWindowPortal(view), inverse) &&
                        WindowDot(WindowUnit(TransformDirection(inverse, {0, -1, 0})), streetWingFacing) > .999f,
                    "the rendered portal does not look out through the exterior opening");
        }
    }
}

// Keep the view at the measured glass and the railing visible beyond the window trim.
void CheckBalconyViews()
{
    for (const bool reverse : {false, true})
    {
        const auto inside = ReadPanes(balconyInterior, streetWingMeshes, reverse);
        auto outside = ReadPanes(balconyExterior, streetWingMeshes, reverse);
        for (auto& source : outside.sources)
        {
            source.attached = true;
        }
        std::vector<FacadeTriangle> walls;
        const float railingDepth = reverse ? 180.f : 350.f;
        for (const auto& pane : balconyExterior)
        {
            AddWallSection(walls, pane.center, pane.normal, -80, 80, -110, 110, 12);
            AddWallSection(walls, pane.center, pane.normal, -100, 100, -130, -15, railingDepth);
        }
        const std::array meshes{std::span<const FacadeTriangle>(walls)};
        const WindowPlacementInput input{streetWingPortal, streetWingVolume, streetWingEntrance,
                                         inside.surfaces, outside.surfaces, inside.sources, outside.sources,
                                         {}, streetWingVolume, 14};
        WindowMatchReport report;
        const auto placements = PlaceWindows(input, report, meshes);
        for (size_t piece = 0; piece < inside.surfaces.size(); ++piece)
        {
            const auto& view = placements[piece];
            const auto& pane = inside.surfaces[piece];
            Require(view.valid && view.matched && outside.sources[view.exterior].owner == inside.sources[piece].owner + 10,
                    "the balcony window lost its measured bay");
            const auto& glass = outside.surfaces[view.exterior];
            const auto portal = FacadeWindowPortal(view);
            Mat4 inverse{};
            Require(Inverse(portal, inverse) &&
                        std::abs(WindowDot(Transform(inverse, pane.center) - glass.center, glass.normal)) < 1.f,
                    "the balcony railing displaced the portal from the glass");
            const float clearance = ExteriorGlazingClearance(view, portal, pane.normal, glass.frontDepth);
            const auto clip = WindowExteriorClipPlane(portal, pane.center, pane.normal, clearance);
            const auto distance = [&](float depth)
            {
                const auto point = glass.center + Vec3{glass.normal.x * depth, glass.normal.y * depth, -45};
                return WindowDot({clip[0], clip[1], clip[2]}, Transform(portal, point)) + clip[3];
            };
            Require(distance(12) < 0 && distance(30) > 0 && distance(railingDepth) > 0,
                    "the trim remained visible or the balcony was clipped away");
        }
    }
}

// Rotate just the interior and verify that ordering depends on the doors in their own frames.
void CheckPairedDoorOrientation()
{
    auto doors = std::to_array(hallDoors);
    for (auto& door : doors)
    {
        door.inside = {-door.inside.y, door.inside.x, door.inside.z};
        door.insideYaw -= .5f * std::numbers::pi_v<float>;
    }
    const FacadeShell shells[]{{doors.front().host, {}, 0, hallVolume}};
    const auto facade = BindBuildingFacade(doors.front(), shells, doors);
    const auto& anchor = facade.anchor;
    const auto portal = ExteriorToInterior(anchor.inside, anchor.insideYaw, anchor.outside, anchor.outsideYaw);
    const auto exterior = doors[1].outside - doors[0].outside;
    const auto interior = doors[1].inside - doors[0].inside;
    Require(WindowDot(WindowUnit(TransformDirection(portal, exterior)), WindowUnit(interior)) > .97f,
            "rotating the interior reversed the door pair");
    std::swap(doors[0].inside, doors[1].inside);
    Require(!ReversesDoorPair(doors[0], doors[1], hallVolume),
            "a consistent pair received a second half turn");
}

// Check both ends of a hall where the paired load doors face across the passage.
void CheckPairedDoorHall()
{
    const CapturedMesh meshes[]{{"", ""}};
    const auto inside = ReadPanes(hallInterior, meshes, false);
    const auto outside = ReadPanes(hallExterior, meshes, false);
    const FacadeShell shells[]{{hallDoors[0].host, {}, 0, hallVolume}};
    std::vector<FacadeTriangle> walls;
    AddWallSection(walls, {hallDoors[0].outside.x, cityFront, hallDoors[0].outside.z},
                   {0, -1, 0}, -1800, 1800, -200, 1600, 0);
    const std::array facadeWalls{std::span<const FacadeTriangle>(walls)};
    for (const auto& entry : hallDoors)
    {
        const auto facade = BindBuildingFacade(entry, shells, hallDoors);
        const auto& anchor = facade.anchor;
        const auto portal = ExteriorToInterior(anchor.inside, anchor.insideYaw, anchor.outside, anchor.outsideYaw);
        WindowMatchReport report;
        const WindowPlacementInput input{portal, facade.volume, anchor.outside, inside.surfaces, outside.surfaces,
                                         inside.sources, outside.sources, {}, facade.entranceVolume, anchor.host};
        const auto placements = PlaceWindows(input, report, facadeWalls, {}, {}, facadeWalls);
        Require(std::ranges::all_of(placements, &WindowPlacement::valid), "a hall pane lost its view");
        const auto check = [&](size_t index, float facing)
        {
            const auto& view = placements[index];
            Mat4 inverse{};
            Require(view.valid && Inverse(FacadeWindowPortal(view), inverse), "missing hall window");
            const auto& pane = inside.surfaces[index];
            const auto center = Transform(inverse, pane.center);
            const auto inward = WindowUnit(TransformDirection(inverse, pane.normal));
            Require(inward.y * facing < -.98f, "a hall window faces the wrong side of the building");
            const auto rendered = FacadeWindowPortal(view);
            const auto clearance = ExteriorGlazingClearance(view, rendered, pane.normal, 0);
            const auto clip = WindowExteriorClipPlane(rendered, pane.center, pane.normal, clearance);
            const float edge = facing > 0 ? hallRear : cityFront;
            const auto distance = [&](float depth)
            {
                const auto point = Transform(rendered, {center.x, edge + facing * depth, center.z});
                return WindowDot({clip[0], clip[1], clip[2]}, point) + clip[3];
            };
            Require(distance(0) < 0 && distance(200) > 0, "a hall facade blocks the view or clips the scenery");
            if (std::abs(pane.center.z - anchor.inside.z) < pane.height)
            {
                Require(std::abs(center.z - anchor.outside.z) < pane.height,
                        "basement glazing raised a throne window above the entrance storey");
            }
        };
        for (auto index : thronePanes)
        {
            check(index, 1);
        }
        for (auto index : cityPanes)
        {
            check(index, -1);
        }
    }
}

// An exact half-turn copy of an asymmetric row must not reverse the doorway orientation.
void CheckOpposingLayout()
{
    const std::array<WindowSurface, 3> inside{{
        {{-160, 0, 100}, {0, -1, 0}, 36, 76},
        {{-40, 0, 100}, {0, -1, 0}, 58, 76},
        {{170, 0, 100}, {0, -1, 0}, 80, 76},
    }};
    auto outside = inside;
    for (auto& glass : outside)
    {
        glass.center.x *= -1;
        glass.center.y = -500;
    }
    WindowMatchReport report;
    const auto result = PlaceWindows({Mat4::Identity(), {}, Vec3{}, inside, outside}, report, {});
    for (const auto& view : result)
    {
        Require(view.valid && !view.matched && TransformDirection(view.portal, {0, 1, 0}).y > 0,
                "an opposite facade overrode the door orientation");
    }
}

// Traverse differently oriented rooms without compounding the outdoor scale or yaw correction.
void CheckLinkedRoomViews()
{
    constexpr float scale = 1.6f, correction = .17f;
    BuildingFacade building;
    building.anchor = {1, 2, 3, 4, 5, {600, -250, 25}, {100, 50, 0}, .4f, -.3f};
    building.owners = {5, 6};
    building.interiorHeight.high = 100;
    const std::array<Door, 2> crossings{{
        {7, 8, 9, 0, 0, {30, 80, 90}, {-300, 10, 0}, .8f, -.2f},
        {10, 11, 12, 0, 0, {-100, 50, 180}, {0, 0, 10}, -.9f, .5f},
    }};
    const auto portalFor = [&](const Door& door)
    {
        return ExteriorToInterior(door.inside, door.insideYaw, door.outside, door.outsideYaw,
                                  correction, scale);
    };
    auto expected = portalFor(building.anchor);
    for (const auto& crossing : crossings)
    {
        expected = ExteriorToInterior(crossing.inside, crossing.insideYaw, crossing.outside,
                                      crossing.outsideYaw) * expected;
        building = ContinueBuildingFacade(building, crossing, scale, correction);
        Require(building.anchor.cell == crossing.cell && building.anchor.host == 5 &&
                    building.owners.size() == 2 && building.interiorHeight.Contains(500),
                "an interior transition lost the building or inherited another room's height filter");
        const auto portal = portalFor(building.anchor);
        for (const Vec3 point : {Vec3{600, -250, 25}, Vec3{820, -50, 350}})
        {
            Require(Distance2(Transform(expected, point), Transform(portal, point)) < .001f,
                    "the room changed the scale, elevation or relative orientation of the exterior");
        }
        const std::array<WindowSurface, 1> outside{{{{620, -210, 170}, {1, 0, 0}, 40, 60}}};
        const auto inward = WindowUnit(TransformDirection(expected, {-1, 0, 0}));
        const std::array<WindowSurface, 1> inside{{
            {Transform(expected, outside.front().center), inward, 40 * scale, 60 * scale}}};
        WindowMatchReport report;
        const auto result = PlaceWindows({portal, {}, building.anchor.outside, inside, outside}, report, {});
        Mat4 inverse{};
        Require(result.front().valid && Inverse(FacadeWindowPortal(result.front()), inverse) &&
                    Distance2(Transform(inverse, inside.front().center), outside.front().center) < .001f &&
                    WindowUnit(TransformDirection(inverse, inward)).x < -.999f,
                "a linked room failed to render its outward-facing opening");
    }
}

// Verify the renderer clips separate back-facing glazing and angled trim but keeps distant scenery.
void CheckLayeredAperture()
{
    const std::array<WindowSurface, 1> inside{{{{0, 0, 80}, {0, -1, 0}, 60, 80}}};
    std::array<WindowSurface, 2> outside{{
        {{0, 0, 80}, {0, 1, 0}, 60, 80},
        {{20, 32, 80}, {0, -1, 0}, 25, 50},
    }};
    outside.back().frontDepth = 7;
    std::vector<FacadeTriangle> trim;
    AddWallSection(trim, {10, 45, 80}, {.8f, .6f, 0}, -5, 5, -12, 12, 0);
    const std::array details{std::span<const FacadeTriangle>(trim)};
    for (const bool angled : {false, true})
    {
        WindowMatchReport report;
        const auto result = PlaceWindows({Mat4::Identity(), {}, Vec3{}, inside, outside}, report,
                                         {}, {}, angled ? FacadeMeshes(details) : FacadeMeshes{});
        const auto& view = result.front();
        Require(view.valid && view.exterior == 0, "a reverse layer displaced the measured window");
        const auto portal = FacadeWindowPortal(view);
        const float clearance = ExteriorGlazingClearance(view, portal, inside.front().normal, 0);
        Require(clearance > (angled ? 49.f : 39.f) && clearance < 60,
                "the clip plane retained a back face or erased outdoor scenery");
    }
}

// A rejected back face must leave a usable outward view at the shell boundary.
void CheckRejectedWallRecovery()
{
    HostVolume host{Mat4::Identity(), true};
    host.worldToBox.m[0][0] = host.worldToBox.m[1][1] = host.worldToBox.m[2][2] = .005f;
    const std::array<WindowSurface, 1> inside{{{{0, 25, 0}, {0, -1, 0}, 50, 70}}};
    std::vector<FacadeTriangle> walls;
    AddWallSection(walls, {0, 199, 0}, {0, -1, 0}, -150, 150, -150, 150, 0);
    const std::array meshes{std::span<const FacadeTriangle>(walls)};
    WindowMatchReport report;
    const auto result = PlaceWindows({Mat4::Identity(), host, {}, inside, {}}, report, meshes);
    Mat4 inverse{};
    Require(result.front().valid && result.front().estimated &&
                Inverse(FacadeWindowPortal(result.front()), inverse) &&
                Transform(inverse, inside.front().center).y >= 199.99f &&
                TransformDirection(inverse, {0, 1, 0}).y > 0,
            "a rejected back face left the window unplaced or facing the building");
}
} // namespace

// Run the reviewed placement captures.
int main()
{
    return test::Run({{"Balcony railing stays outside mounted windows", CheckBalconyViews},
                      {"Hall windows preserve paired door order", CheckPairedDoorHall},
                      {"Door separation survives independent rotation", CheckPairedDoorOrientation},
                      {"Linked rooms preserve door-relative views", CheckLinkedRoomViews},
                      {"Opposite facade cannot reverse the view", CheckOpposingLayout},
                      {"Layered exterior aperture clearance", CheckLayeredAperture},
                      {"Rejected wall fallback", CheckRejectedWallRecovery},
                      {"Jorrvaskr reviewed windows", [] { CheckCapture(jorrvaskrCapture); }},
                      {"Blue Palace reviewed windows", [] { CheckCapture(bluePalaceCapture); }},
                      {"Candlehearth reviewed windows", [] { CheckCapture(candlehearthCapture); }},
                      {"Chapel placement is shared by all exterior doors", CheckChapelEntrances},
                      {"Cathedral reviewed missing counterparts", [] { CheckCapture(cathedralCapture); }},
                      {"Cathedral doorway repair retains reviewed connected-shell windows",
                       [] { CheckCapture(recapturedCathedralCapture); }},
                      {"Cathedral completion requires independent unambiguous evidence", CheckCathedralCompletionEvidence},
                      {"Dense room keeps all in-view glass while the camera turns", CheckDenseRoomVisibility},
                      {"Independent and remote doors keep separate facades", CheckUnrelatedFacadeEntrances},
                      {"Inn doorways use the appropriate room and facade", CheckSplitInnEntrances},
                      {"Inn downstairs views stay on the doorway level", CheckInnDoorwayLevel},
                      {"Street shop ground floor uses its reviewed walls and glazing", CheckStreetShopDoorwayLevel},
                      {"Mistveil reviewed stacked lights", [] { CheckCapture(keepFacadeCapture); }},
                      {"Mistveil attached exterior windows", CheckKeepAttachedWindows},
                      {"Inn measured glazing rows stay aligned", CheckInnWindowRows},
                      {"Rotated inn matches every measured opening", [] { CheckCapture(rotatedInnCapture); }},
                      {"A scaled corner registers across different storeys and doorway poses", CheckOffsetCornerLayout},
                      {"Repeated exterior layouts do not force a registration", CheckRepeatedMeasuredLayouts},
                      {"College curved windows and wall obstructions", CheckCollegeFacades},
                      {"Street-wing mounted windows use the measured bays", CheckStreetWingMountedWindows}});
}
