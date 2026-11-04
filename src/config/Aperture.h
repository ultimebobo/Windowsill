#pragma once
#include "core/AssetPath.h"
#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <istream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace ws
{
struct UVPoint
{
    float x{}, y{};
};
struct ApertureProfile
{
    std::string texture, model, shape;
    unsigned size{1024};
    bool glassOnly{};
    std::vector<std::vector<UVPoint>> polygons;
    static bool InsidePolygon(const std::vector<UVPoint>& poly, float u, float v)
    {
        bool inside = false;
        for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
        {
            const auto a = poly[i], b = poly[j];
            if ((a.y > v) != (b.y > v) && u < (b.x - a.x) * (v - a.y) / (b.y - a.y) + a.x)
            {
                inside = !inside;
            }
        }
        return inside;
    }
    bool Contains(float u, float v) const
    {
        if (glassOnly)
        {
            return true;
        }
        for (const auto& poly : polygons)
        {
            if (InsidePolygon(poly, u, v))
            {
                return true;
            }
        }
        return false;
    }
    bool Matches(const std::string& t, const std::string& m, const std::string& s) const
    {
        return texture == NormalizeAssetPath(t) && (model.empty() || model == NormalizeAssetPath(m)) &&
               (shape.empty() || shape == NormalizeAssetPath(s));
    }
    std::vector<std::uint8_t> Rasterize(unsigned resolution = 1024) const
    {
        if (resolution < 16 || resolution > 2048)
        {
            throw std::runtime_error("Invalid aperture resolution");
        }
        std::vector<std::uint8_t> pixels(static_cast<size_t>(resolution) * resolution);
        if (glassOnly)
        {
            std::fill(pixels.begin(), pixels.end(), 255);
            return pixels;
        }
        for (const auto& poly : polygons)
        {
            float minX = 1, minY = 1, maxX = 0, maxY = 0;
            for (const auto p : poly)
            {
                minX = std::min(minX, p.x);
                minY = std::min(minY, p.y);
                maxX = std::max(maxX, p.x);
                maxY = std::max(maxY, p.y);
            }
            const unsigned left = static_cast<unsigned>(minX * resolution),
                           top = static_cast<unsigned>(minY * resolution);
            const unsigned right = std::min(resolution, static_cast<unsigned>(std::ceil(maxX * resolution))),
                           bottom = std::min(resolution, static_cast<unsigned>(std::ceil(maxY * resolution)));
            for (unsigned y = top; y < bottom; ++y)
            {
                for (unsigned x = left; x < right; ++x)
                {
                    auto& coverage = pixels[static_cast<size_t>(y) * resolution + x];
                    for (unsigned sy = 0; sy < 2; ++sy)
                    {
                        for (unsigned sx = 0; sx < 2; ++sx)
                        {
                            if (InsidePolygon(poly, (x + (sx + 0.5f) * 0.5f) / resolution,
                                              (y + (sy + 0.5f) * 0.5f) / resolution))
                            {
                                coverage |= 1u << (sy * 2 + sx);
                            }
                        }
                    }
                }
            }
        }
        for (auto& coverage : pixels)
        {
            coverage = static_cast<std::uint8_t>(std::popcount(coverage) * 255 / 4);
        }
        return pixels;
    }
};
inline std::vector<ApertureProfile> ReadApertures(std::istream& input)
{
    std::vector<ApertureProfile> result;
    std::string line;
    unsigned lines = 0;
    auto trim = [](std::string s)
    {
        auto first = s.find_first_not_of(" \t\r");
        if (first == s.npos)
        {
            return std::string{};
        }
        return s.substr(first, s.find_last_not_of(" \t\r") - first + 1);
    };
    while (std::getline(input, line))
    {
        if (lines == 0 && line.starts_with("\xEF\xBB\xBF"))
        {
            line.erase(0, 3);
        }
        if (++lines > 10000 || line.size() > 16384)
        {
            throw std::runtime_error("Aperture profile limit exceeded");
        }
        line = trim(line.substr(0, line.find(';')));
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        if (line.front() == '[' && line.back() == ']')
        {
            if (result.size() >= 128)
            {
                throw std::runtime_error("Too many aperture profiles");
            }
            ApertureProfile p;
            p.texture = NormalizeAssetPath(trim(line.substr(1, line.size() - 2)));
            if (p.texture.empty() || p.texture.find("..") != std::string::npos)
            {
                throw std::runtime_error("Invalid aperture texture path");
            }
            result.push_back(std::move(p));
            continue;
        }
        const auto equal = line.find('=');
        if (result.empty() || equal == line.npos)
        {
            throw std::runtime_error("Expected aperture section/key");
        }
        auto key = trim(line.substr(0, equal)), value = trim(line.substr(equal + 1));
        auto& p = result.back();
        if (key == "Model")
        {
            p.model = NormalizeAssetPath(value);
        }
        else if (key == "Shape")
        {
            p.shape = NormalizeAssetPath(value);
        }
        else if (key == "Size")
        {
            if (!p.polygons.empty())
            {
                throw std::runtime_error("Size must precede aperture polygons");
            }
            std::istringstream number(value);
            unsigned n;
            char extra;
            if (!(number >> n) || number >> extra || n < 16 || n > 8192)
            {
                throw std::runtime_error("Invalid aperture Size");
            }
            p.size = n;
        }
        else if (key == "GlassOnly")
        {
            if (value != "0" && value != "1")
            {
                throw std::runtime_error("Invalid GlassOnly value");
            }
            p.glassOnly = value == "1";
        }
        else if (key == "Polygon")
        {
            if (p.polygons.size() >= 512)
            {
                throw std::runtime_error("Too many aperture polygons");
            }
            std::replace(value.begin(), value.end(), ',', ' ');
            std::istringstream numbers(value);
            std::vector<UVPoint> poly;
            float x, y;
            while (numbers >> x)
            {
                if (!(numbers >> y) || !std::isfinite(x) || !std::isfinite(y) || x < 0 || y < 0 ||
                    x > p.size || y > p.size || poly.size() >= 64)
                {
                    throw std::runtime_error("Invalid aperture vertex");
                }
                poly.push_back({x / p.size, y / p.size});
            }
            if (!numbers.eof() || poly.size() < 3)
            {
                throw std::runtime_error("Invalid aperture polygon");
            }
            p.polygons.push_back(std::move(poly));
        }
        else
        {
            throw std::runtime_error("Unknown aperture key: " + key);
        }
    }
    for (const auto& p : result)
    {
        if (!p.glassOnly && p.polygons.empty())
        {
            throw std::runtime_error("Aperture profile has no glass regions");
        }
    }
    return result;
}
} // namespace ws
