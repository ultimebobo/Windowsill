// Parse authored aperture profiles and sample their glass coverage in UV space.
#pragma once
#include "core/AssetPath.h"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <istream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace ws
{
using TextureDigest = std::array<std::uint8_t, 32>;

// Decode the SHA-256 of the source DDS as stored in an aperture profile.
inline TextureDigest ReadTextureDigest(const std::string& value)
{
    TextureDigest digest{};
    if (value.size() != digest.size() * 2)
    {
        throw std::runtime_error("Invalid aperture DiffuseSHA256");
    }
    for (size_t i = 0; i < digest.size(); ++i)
    {
        const char* start = value.data() + i * 2;
        const auto [end, error] = std::from_chars(start, start + 2, digest[i], 16);
        if (error != std::errc{} || end != start + 2)
        {
            throw std::runtime_error("Invalid aperture DiffuseSHA256");
        }
    }
    return digest;
}

struct UVPoint
{
    float x{}, y{};
};
struct ApertureProfile
{
    std::string texture, model, shape;
    std::optional<TextureDigest> diffuseDigest;
    std::uint32_t diffuseBytes{};
    unsigned size{1024};
    bool glassOnly{};
    std::vector<std::vector<UVPoint>> polygons;
    unsigned maskWidth{}, maskHeight{};
    std::vector<std::uint8_t> mask;
    bool maskHasGlass{};
    // Test whether a UV point is inside an authored polygon.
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
    // Sample authored glass coverage at a UV coordinate.
    bool Contains(float u, float v) const
    {
        if (!mask.empty())
        {
            return u >= 0 && u < 1 && v >= 0 && v < 1 &&
                   mask[static_cast<size_t>(v * maskHeight) * maskWidth +
                        static_cast<unsigned>(u * maskWidth)] != 0;
        }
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
    // Require verified diffuse contents and any authored model or shape restriction.
    bool Matches(const std::optional<TextureDigest>& digest, const std::string& modelName,
                 const std::string& shapeName) const
    {
        return digest && diffuseDigest == digest && (model.empty() || model == NormalizeAssetPath(modelName)) &&
               (shape.empty() || shape == NormalizeAssetPath(shapeName));
    }
    // Convert the authored coverage to a square mask for rendering.
    std::vector<std::uint8_t> Rasterize(unsigned resolution = 1024) const
    {
        if (resolution < 16 || resolution > 2048)
        {
            throw std::runtime_error("Invalid aperture resolution");
        }
        if (maskWidth == resolution && maskHeight == resolution)
        {
            return mask;
        }
        std::vector<std::uint8_t> pixels(static_cast<size_t>(resolution) * resolution);
        if (!mask.empty())
        {
            // Two subpixel samples per axis. Compute indices once, outside the pixel loop.
            auto samples = [resolution](unsigned edge)
            {
                std::vector<unsigned> indices(2 * resolution);
                for (unsigned i = 0; i < indices.size(); ++i)
                {
                    indices[i] = (2 * i + 1) * edge / (4 * resolution);
                }
                return indices;
            };
            const auto columns = samples(maskWidth), rows = samples(maskHeight);
            for (unsigned y = 0; y < resolution; ++y)
            {
                const auto* upper = mask.data() + static_cast<size_t>(rows[2 * y]) * maskWidth;
                const auto* lower = mask.data() + static_cast<size_t>(rows[2 * y + 1]) * maskWidth;
                for (unsigned x = 0; x < resolution; ++x)
                {
                    const auto left = columns[2 * x], right = columns[2 * x + 1];
                    pixels[static_cast<size_t>(y) * resolution + x] =
                        (upper[left] + upper[right] + lower[left] + lower[right]) / 4;
                }
            }
            return pixels;
        }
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
// Load bounded aperture profiles, preserving legacy masks for manual migration.
inline std::vector<ApertureProfile> ReadApertures(std::istream& input)
{
    std::vector<ApertureProfile> result;
    std::string line;
    unsigned lines = 0;
    size_t maskBytes = 0;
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
        if (++lines > 100000 || line.size() > 16384)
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
        if (key == "DiffuseSHA256")
        {
            p.diffuseDigest = ReadTextureDigest(value);
        }
        else if (key == "DiffuseBytes")
        {
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), p.diffuseBytes);
            if (error != std::errc{} || end != value.data() + value.size() || p.diffuseBytes == 0)
            {
                throw std::runtime_error("Invalid aperture DiffuseBytes");
            }
        }
        else if (key == "Model")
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
        else if (key == "MaskSize")
        {
            std::istringstream numbers(value);
            unsigned width, height;
            char comma, extra;
            if (!p.mask.empty() || !(numbers >> width >> comma >> height) || comma != ',' ||
                numbers >> extra || width == 0 || width > 8192 || height == 0 || height > 8192)
            {
                throw std::runtime_error("Invalid aperture MaskSize");
            }
            const size_t bytes = static_cast<size_t>(width) * height;
            maskBytes += bytes;
            if (maskBytes > 128 * 1024 * 1024)
            {
                throw std::runtime_error("Aperture mask memory limit exceeded");
            }
            p.maskWidth = width;
            p.maskHeight = height;
            p.mask.resize(bytes);
        }
        else if (key == "MaskRow")
        {
            std::istringstream numbers(value);
            unsigned y;
            if (!(numbers >> y) || y >= p.maskHeight)
            {
                throw std::runtime_error("Invalid aperture MaskRow");
            }
            auto row = p.mask.begin() + static_cast<size_t>(y) * p.maskWidth;
            do
            {
                unsigned left, right;
                char comma;
                if (!(numbers >> left >> comma >> right) || comma != ',' || left >= right ||
                    right > p.maskWidth)
                {
                    throw std::runtime_error("Invalid aperture mask run");
                }
                std::fill(row + left, row + right, 255);
                p.maskHasGlass = true;
                numbers >> std::ws;
            } while (!numbers.eof());
        }
        else
        {
            throw std::runtime_error("Unknown aperture key: " + key);
        }
    }
    for (const auto& p : result)
    {
        if (!p.mask.empty() && (p.glassOnly || !p.polygons.empty()))
        {
            throw std::runtime_error("Pixel masks cannot be combined with polygons or GlassOnly");
        }
        if (!p.glassOnly && p.polygons.empty() && p.mask.empty())
        {
            throw std::runtime_error("Aperture profile has no glass regions");
        }
    }
    return result;
}
} // namespace ws
