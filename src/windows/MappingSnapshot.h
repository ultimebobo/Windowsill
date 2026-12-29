// Serialize the numeric evidence, physical openings and output of window matching.
#pragma once
#include "windows/FacadeMapping.h"
#include <iomanip>
#include <locale>
#include <ostream>
#include <string>

namespace ws
{
struct MappingShell
{
    std::uint32_t owner{};
    HostVolume volume;
    Vec3 center{};
    float radius{};
};
struct MappingEntrance
{
    std::uint32_t exterior{}, host{}, cell{};
    Vec3 position{};
    float yaw{};
};
// Write the physical opening membership independently of the chosen correspondence.
inline void WriteMappingOpenings(std::ostream& out, const std::vector<WindowOpening>& openings)
{
    out << '[';
    for (size_t i = 0; i < openings.size(); ++i)
    {
        if (i)
        {
            out << ',';
        }
        out << '[';
        const auto& pieces = openings[i].pieces;
        for (size_t j = 0; j < pieces.size(); ++j)
        {
            if (j)
            {
                out << ',';
            }
            out << pieces[j];
        }
        out << ']';
    }
    out << ']';
}
// Escape strings for the JSON snapshot.
inline void MappingString(std::ostream& out, const std::string& value)
{
    constexpr char hex[] = "0123456789abcdef";
    out << '"';
    for (const unsigned char c : value)
    {
        if (c == '"' || c == '\\')
        {
            out << '\\' << c;
        }
        else if (c < 32)
        {
            out << "\\u00" << hex[c >> 4] << hex[c & 15];
        }
        else
        {
            out << c;
        }
    }
    out << '"';
}
// Represent unavailable numeric data as null.
inline void MappingNumber(std::ostream& out, float value)
{
    if (std::isfinite(value))
    {
        out << value;
    }
    else
    {
        out << "null";
    }
}
// Write a position or direction in Skyrim coordinates.
inline void MappingVector(std::ostream& out, Vec3 value)
{
    out << '[';
    MappingNumber(out, value.x);
    out << ',';
    MappingNumber(out, value.y);
    out << ',';
    MappingNumber(out, value.z);
    out << ']';
}
// Write the engine-independent row-major transform.
inline void MappingMatrix(std::ostream& out, const Mat4& value)
{
    out << '[';
    for (unsigned row = 0; row < 4; ++row)
    {
        for (unsigned col = 0; col < 4; ++col)
        {
            if (row || col)
            {
                out << ',';
            }
            MappingNumber(out, value.m[row][col]);
        }
    }
    out << ']';
}
// Identify the geometry used to construct the portal.
inline const char* MappingPlacementMethod(WindowPlacementMethod method)
{
    switch (method)
    {
    case WindowPlacementMethod::Curve:
        return "curve";
    case WindowPlacementMethod::Neighborhood:
        return "neighborhood";
    case WindowPlacementMethod::Projection:
        return "projection";
    case WindowPlacementMethod::Stack:
        return "stack";
    case WindowPlacementMethod::Corner:
        return "corner";
    case WindowPlacementMethod::Entrance:
        return "entrance";
    case WindowPlacementMethod::Overlay:
        return "overlay";
    case WindowPlacementMethod::Registration:
        return "registration";
    default:
        return "row";
    }
}
// Complete numeric inputs plus the hierarchy and assignments. This is small,
// engine-independent and replayable; it contains no mesh or texture pixels.
inline void WriteMappingSnapshot(
    std::ostream& out, std::uint32_t cell, std::uint32_t host, const Mat4& door, const HostVolume& volume,
    std::optional<Vec3> entrance, std::span<const WindowSurface> inside,
    std::span<const WindowSurface> outside, std::span<const MappingSource> insideSources,
    std::span<const MappingSource> outsideSources, std::span<const WindowPlacement> placements,
    const WindowMatchReport& report, std::span<const std::uint32_t> owners = {},
    std::span<const MappingShell> shells = {}, std::span<const MappingEntrance> entrances = {})
{
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<float>::max_digits10);
    out << "{\"schema\":1,\"algorithm\":\"coherent-facades-v13\",\"cell\":" << cell << ",\"host\":" << host
        << ",\"doorPortal\":";
    MappingMatrix(out, door);
    out << ",\"hostVolume\":{\"valid\":" << (volume.valid ? "true" : "false") << ",\"worldToBox\":";
    MappingMatrix(out, volume.worldToBox);
    out << "},\"entrance\":";
    if (entrance)
    {
        MappingVector(out, *entrance);
    }
    else
    {
        out << "null";
    }
    out << ",\"buildingSelection\":{\"owners\":[";
    for (size_t i = 0; i < owners.size(); ++i)
    {
        if (i)
        {
            out << ',';
        }
        out << owners[i];
    }
    out << "],\"shells\":[";
    for (size_t i = 0; i < shells.size(); ++i)
    {
        if (i)
        {
            out << ',';
        }
        out << "{\"owner\":" << shells[i].owner
            << ",\"valid\":" << (shells[i].volume.valid ? "true" : "false") << ",\"worldToBox\":";
        MappingMatrix(out, shells[i].volume.worldToBox);
        out << ",\"center\":";
        MappingVector(out, shells[i].center);
        out << ",\"radius\":";
        MappingNumber(out, shells[i].radius);
        out << '}';
    }
    out << "],\"entrances\":[";
    for (size_t i = 0; i < entrances.size(); ++i)
    {
        if (i)
        {
            out << ',';
        }
        const auto& e = entrances[i];
        out << "{\"exterior\":" << e.exterior << ",\"host\":" << e.host << ",\"cell\":" << e.cell
            << ",\"position\":";
        MappingVector(out, e.position);
        out << ",\"yaw\":";
        MappingNumber(out, e.yaw);
        out << '}';
    }
    out << "]},\"entranceFit\":";
    if (report.entranceFit)
    {
        const auto& fit = *report.entranceFit;
        out << "{\"interiorRow\":" << fit.interiorRow << ",\"exteriorRow\":" << fit.exteriorRow
            << ",\"scale\":";
        MappingNumber(out, fit.scale);
        out << ",\"layoutExteriorRow\":" << fit.layoutExteriorRow << ",\"layoutScale\":";
        MappingNumber(out, fit.layoutScale);
        out << ",\"openings\":[";
        for (size_t i = 0; i < fit.openings.size(); ++i)
        {
            if (i)
            {
                out << ',';
            }
            out << fit.openings[i];
        }
        out << "]}";
    }
    else
    {
        out << "null";
    }
    const auto surfaces =
        [&](const char* name, std::span<const WindowSurface> values, std::span<const MappingSource> sources)
    {
        out << ",\"" << name << "\":[";
        for (size_t i = 0; i < values.size(); ++i)
        {
            if (i)
            {
                out << ',';
            }
            const auto& s = values[i];
            out << "{\"center\":";
            MappingVector(out, s.center);
            out << ",\"normal\":";
            MappingVector(out, s.normal);
            out << ",\"width\":";
            MappingNumber(out, s.width);
            out << ",\"height\":";
            MappingNumber(out, s.height);
            if (i < sources.size())
            {
                const auto& source = sources[i];
                out << ",\"owner\":" << source.owner << ",\"model\":";
                MappingString(out, source.model);
                out << ",\"shape\":";
                MappingString(out, source.shape);
                out << ",\"texture\":";
                MappingString(out, source.texture);
                if (source.attached)
                {
                    out << ",\"attached\":true";
                }
            }
            out << '}';
        }
        out << ']';
    };
    surfaces("interior", inside, insideSources);
    surfaces("exterior", outside, outsideSources);
    out << ",\"interiorOpenings\":";
    WriteMappingOpenings(out, report.interiorOpenings);
    out << ",\"exteriorOpenings\":";
    WriteMappingOpenings(out, report.exteriorOpenings);
    out << ",\"framedCircles\":[";
    for (size_t i = 0; i < report.framedCircles.size(); ++i)
    {
        if (i)
        {
            out << ',';
        }
        const auto& framed = report.framedCircles[i];
        out << "{\"center\":";
        MappingVector(out, framed.circle.center);
        out << ",\"radius\":";
        MappingNumber(out, framed.circle.radius);
        out << ",\"height\":";
        MappingNumber(out, framed.circle.height);
        out << ",\"openings\":[";
        for (size_t j = 0; j < framed.circle.openings.size(); ++j)
        {
            if (j)
            {
                out << ',';
            }
            out << framed.circle.openings[j];
        }
        out << ']';
        surfaces("surfaces", framed.surfaces, {});
        out << '}';
    }
    out << ']';
    const auto hierarchy = [&](const char* name, const std::vector<WindowLevel>& levels,
                               const std::vector<WindowRow>& rows, const std::vector<WindowOpening>& openings)
    {
        out << ",\"" << name << "\":{\"levels\":[";
        for (size_t i = 0; i < levels.size(); ++i)
        {
            if (i)
            {
                out << ',';
            }
            out << "{\"floor\":" << levels[i].floor << ",\"sill\":" << levels[i].sill
                << ",\"height\":" << levels[i].height << '}';
        }
        out << "],\"rows\":[";
        for (size_t i = 0; i < rows.size(); ++i)
        {
            if (i)
            {
                out << ',';
            }
            const auto& row = rows[i];
            out << "{\"floor\":" << row.floor << ",\"center\":";
            MappingVector(out, row.center);
            out << ",\"normal\":";
            MappingVector(out, row.normal);
            out << ",\"pieces\":[";
            bool first = true;
            for (const auto opening : row.openings)
            {
                for (const auto piece : openings[opening].pieces)
                {
                    if (!first)
                    {
                        out << ',';
                    }
                    first = false;
                    out << piece;
                }
            }
            out << "]}";
        }
        out << "]}";
    };
    hierarchy("interiorHierarchy", report.interiorLevels, report.interiorRows, report.interiorOpenings);
    hierarchy("exteriorHierarchy", report.exteriorLevels, report.exteriorRows, report.exteriorOpenings);
    out << ",\"placements\":[";
    for (size_t i = 0; i < placements.size(); ++i)
    {
        if (i)
        {
            out << ',';
        }
        const auto& p = placements[i];
        out << "{\"valid\":" << (p.valid ? "true" : "false")
            << ",\"matched\":" << (p.matched ? "true" : "false") << ",\"exterior\":" << p.exterior
            << ",\"estimated\":" << (p.estimated ? "true" : "false") << ",\"interiorRow\":" << p.interiorRow
            << ",\"exteriorRow\":" << p.exteriorRow << ",\"interiorFloor\":" << p.interiorFloor
            << ",\"exteriorFloor\":" << p.exteriorFloor << ",\"cost\":";
        MappingNumber(out, p.cost);
        out << ",\"method\":\"" << MappingPlacementMethod(p.method) << "\",\"portal\":";
        MappingMatrix(out, p.portal);
        out << ",\"facadeOffset\":";
        MappingVector(out, p.facadeOffset);
        out << ",\"facadeSupported\":" << (p.facadeSupported ? "true" : "false");
        out << '}';
    }
    out << "]}\n";
}
} // namespace ws
