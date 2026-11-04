#pragma once
#include "windows/FacadeMapping.h"
#include <iomanip>
#include <locale>
#include <ostream>
#include <string>

namespace ws
{
struct MappingSource
{
    std::uint32_t owner{};
    std::string model, shape, texture;
};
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
// Complete numeric inputs plus the hierarchy and assignments. This is small,
// engine-independent and replayable; it contains no mesh or texture pixels.
inline void WriteMappingSnapshot(std::ostream& out, std::uint32_t cell, std::uint32_t host, const Mat4& door,
                                 const HostVolume& volume, std::optional<Vec3> entrance,
                                 std::span<const WindowSurface> inside,
                                 std::span<const WindowSurface> outside,
                                 std::span<const MappingSource> insideSources,
                                 std::span<const MappingSource> outsideSources,
                                 std::span<const WindowPlacement> placements, const WindowMatchReport& report)
{
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<float>::max_digits10);
    out << "{\"schema\":1,\"algorithm\":\"shape-context-rows-v1\",\"cell\":" << cell << ",\"host\":" << host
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
            }
            out << '}';
        }
        out << ']';
    };
    surfaces("interior", inside, insideSources);
    surfaces("exterior", outside, outsideSources);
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
            << ",\"interiorRow\":" << p.interiorRow << ",\"exteriorRow\":" << p.exteriorRow
            << ",\"interiorFloor\":" << p.interiorFloor << ",\"exteriorFloor\":" << p.exteriorFloor
            << ",\"cost\":";
        MappingNumber(out, p.cost);
        out << ",\"portal\":";
        MappingMatrix(out, p.portal);
        out << '}';
    }
    out << "]}\n";
}
} // namespace ws
