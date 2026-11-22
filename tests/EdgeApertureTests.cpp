// Verify source-edge completion on shaded seeds, unsupported shapes, and protected material structure.
#include "TestSupport.h"
#include "windows/EdgeAperture.h"
#include "windows/ApertureContour.h"
#include <cmath>

namespace
{
// Recover translated, elongated panes from eroded and irregular lighting seeds at several sizes.
void CheckShadedPaneEdges()
{
    for (unsigned scale : {1u, 2u})
    {
        const unsigned width = 192 * scale, height = 128 * scale;
        for (bool transpose : {false, true})
        {
            const unsigned imageWidth = transpose ? height : width, imageHeight = transpose ? width : height;
            std::vector<std::uint8_t> mask(imageWidth * imageHeight), expected(mask.size());
            std::vector<ws::ApertureFeature> features(mask.size());
            for (unsigned y = 0; y < height; ++y)
            {
                for (unsigned x = 0; x < width; ++x)
                {
                    const unsigned index = transpose ? x * imageWidth + y : y * imageWidth + x;
                    const bool pane =
                        x >= 24 * scale && x < 168 * scale && y >= 20 * scale && y < 108 * scale;
                    const unsigned distance = pane ? std::min({x - 24 * scale, 168 * scale - x - 1,
                                                               y - 20 * scale, 108 * scale - y - 1})
                                                   : 0;
                    const auto light = std::uint8_t(pane ? 72 + std::min(90u, distance * 3) : 16);
                    features[index] = {light, light, light, 0};
                    expected[index] = pane ? 255 : 0;
                    mask[index] = pane && distance >= 5 * scale + (x * 7 + y * 11) % 3 ? 255 : 0;
                }
            }
            test::Require(ws::CompleteEdgeBoundedApertures(mask, features, imageWidth, imageHeight),
                          "Shaded material edges were not completed");
            test::Require(mask == expected, "Filling detected edges did not recover the exact pane");
        }
    }
}

// Reject a stronger reverse-facing transition on the outside of a dark frame.
void CheckBrightSurround()
{
    constexpr unsigned width = 128, height = 96;
    std::vector<std::uint8_t> mask(width * height), expected(mask.size());
    std::vector<ws::ApertureFeature> features(mask.size());
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const bool pane = x >= 28 && x < 100 && y >= 24 && y < 72;
            const bool frame = x >= 24 && x < 104 && y >= 20 && y < 76;
            const std::uint8_t light = pane ? 64 : frame ? 4 : 180;
            features[y * width + x] = {light, light, light, 0};
            mask[y * width + x] = expected[y * width + x] = pane ? 255 : 0;
        }
    }
    ws::CompleteEdgeBoundedApertures(mask, features, width, height);
    test::Require(mask == expected, "The far side of an opaque frame became an aperture boundary");
}

// Physical frame relief can enclose glass whose shaded edge is as dark as the surrounding matte.
void CheckDarkReliefEnclosure()
{
    constexpr unsigned width = 160, height = 128;
    std::vector<std::uint8_t> mask(width * height), expected(mask.size());
    std::vector<ws::ApertureFeature> features(mask.size());
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const bool pane = x >= 24 && x < 136 && y >= 20 && y < 108;
            const bool frame = x >= 20 && x < 140 && y >= 16 && y < 112;
            const unsigned distance = pane ? std::min({x - 24, 135 - x, y - 20, 107 - y}) : 0;
            const std::uint8_t light = pane ? std::uint8_t(8 + std::min(120u, distance * 6)) : 8;
            features[y * width + x] = {light, light, light, std::uint8_t(frame && !pane ? 120 : 0)};
            expected[y * width + x] = pane ? 255 : 0;
            mask[y * width + x] = pane && distance >= 6 + (x + y) % 3 ? 255 : 0;
        }
    }
    // A short dark relief-free grain mark touches the eroded seed margin.
    for (unsigned y = 44; y < 50; ++y)
    {
        for (unsigned x = 30; x < 36; ++x)
        {
            mask[y * width + x] = 0;
            features[y * width + x].relief = 128;
        }
    }
    test::Require(ws::CompleteEdgeBoundedApertures(mask, features, width, height) && mask == expected,
                  "A physically enclosed dark glass margin remained opaque");
}

// Keep arches and diagonal shapes when the source has no four-sided straight enclosure.
void CheckUnsupportedContours()
{
    constexpr unsigned width = 128, height = 128;
    for (bool diagonal : {false, true})
    {
        std::vector<std::uint8_t> mask(width * height);
        std::vector<ws::ApertureFeature> features(mask.size());
        for (int y = 0; y < height; ++y)
        {
            for (int x = 0; x < width; ++x)
            {
                const int dx = x - 64, dy = y - 64;
                const bool pane = diagonal ? std::abs(dx) + std::abs(dy) < 48 : dx * dx + dy * dy < 48 * 48;
                const std::uint8_t light = pane ? 140 : 16;
                features[y * width + x] = {light, light, light, 0};
                mask[y * width + x] = pane ? 255 : 0;
            }
        }
        const auto original = mask;
        test::Require(!ws::CompleteEdgeBoundedApertures(mask, features, width, height) && mask == original,
                      "Unsupported curved or diagonal glass was forced into a rectangle");
    }
}

// Preserve opaque artwork and one-texel leading inside a completed rectangular enclosure.
void CheckInteriorStructure()
{
    constexpr unsigned width = 160, height = 128;
    std::vector<std::uint8_t> mask(width * height);
    std::vector<ws::ApertureFeature> features(mask.size());
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const bool pane = x >= 16 && x < 144 && y >= 16 && y < 112;
            const bool insert = (x >= 64 && x < 80 && y >= 52 && y < 72) || x == 40;
            const std::uint8_t light = pane && !insert ? 140 : 16;
            features[y * width + x] = {light, light, light, 0};
            mask[y * width + x] = pane && !insert && x >= 20 && x < 140 && y >= 20 && y < 108 ? 255 : 0;
        }
    }
    ws::CompleteEdgeBoundedApertures(mask, features, width, height);
    test::Require(mask[60 * width + 70] == 0 && mask[60 * width + 40] == 0,
                  "Edge filling erased an opaque insert or thin divider");
    test::Require(mask[60 * width + 100] == 255, "Edge filling closed supported glass");
}

// Uninformative source pixels and malformed buffers cannot invent new boundaries.
void CheckMissingEvidence()
{
    constexpr unsigned width = 64, height = 64;
    std::vector<std::uint8_t> mask(width * height);
    for (unsigned y = 12; y < 52; ++y)
    {
        std::fill(mask.begin() + y * width + 12, mask.begin() + y * width + 52, 255);
    }
    const auto original = mask;
    std::vector<ws::ApertureFeature> features(mask.size(), {96, 96, 96, 0});
    test::Require(!ws::CompleteEdgeBoundedApertures(mask, features, width, height) && mask == original,
                  "Uniform source material invented an enclosure");
    features.pop_back();
    test::Require(!ws::CompleteEdgeBoundedApertures(mask, features, width, height) && mask == original,
                  "Invalid feature dimensions changed the mask");
}

// Replace repeated contour grain with sustained lines while retaining holes and separate touching panes.
void CheckClosedContourFilling()
{
    constexpr unsigned width = 256, height = 192;
    std::vector<std::uint8_t> mask(width * height);
    std::vector<ws::ApertureFeature> features(mask.size(), {100, 100, 100, 0});
    for (unsigned y = 20; y < 172; ++y)
    {
        const int wobble = y % 4 < 2 ? -1 : 1;
        for (int x = 24 + wobble; x < 180 + wobble; ++x)
        {
            const bool hole = x >= 80 && x < 104 && y >= 70 && y < 100;
            mask[y * width + x] = hole ? 0 : 255;
        }
    }
    // An image-edge pane and diagonal contact exercise tracing and even-odd rasterization.
    for (unsigned y = 0; y < 12; ++y)
    {
        std::fill(mask.begin() + y * width, mask.begin() + y * width + 12, 255);
    }
    for (unsigned y = 12; y < 18; ++y)
    {
        std::fill(mask.begin() + y * width + 12, mask.begin() + y * width + 18, 255);
    }
    const auto original = mask;
    test::Require(ws::FitApertureContours(mask, width, height, features),
                  "Noisy closed contours were not fitted");
    unsigned changes = 0, edgeErrors = 0;
    for (unsigned pixel = 0; pixel < mask.size(); ++pixel)
    {
        changes += mask[pixel] != original[pixel];
    }
    for (unsigned y = 28; y < 164; ++y)
    {
        edgeErrors += mask[y * width + 23] != 0 || mask[y * width + 25] != 255;
        edgeErrors += mask[y * width + 178] != 255 || mask[y * width + 181] != 0;
    }
    test::Require(changes > 100 && changes < 1000 && edgeErrors == 0,
                  "Contour fitting failed to remove grain within a bounded displacement");
    test::Require(mask[80 * width + 90] == 0 && mask[3 * width + 3] == 255 && mask[14 * width + 14] == 255 &&
                      mask[12 * width + 11] == 0,
                  "Filling contour winding lost holes, border panes, or diagonal separation");
}

// Exact rasterized straight lines and curved leading need no geometric reinterpretation.
void CheckCleanContourIdentity()
{
    constexpr unsigned width = 192, height = 128;
    std::vector<std::uint8_t> mask(width * height);
    std::vector<ws::ApertureFeature> features(mask.size(), {100, 100, 100, 0});
    for (unsigned y = 12; y < 116; ++y)
    {
        for (unsigned x = 12; x < 180; ++x)
        {
            mask[y * width + x] = std::abs(int(x) - int(70 + y / 6)) > 2 ? 255 : 0;
        }
    }
    const auto original = mask;
    ws::FitApertureContours(mask, width, height, features);
    test::Require(mask == original, "A clean straight or sloping contour changed during line fitting");
    for (unsigned y = 0; y < height; ++y)
    {
        for (unsigned x = 0; x < width; ++x)
        {
            const float radius = std::hypot(float(x) - 96, float(y) - 64);
            mask[y * width + x] = radius < 50 && std::abs(radius - 22) > 0.6f ? 255 : 0;
        }
    }
    const auto curved = mask;
    ws::FitApertureContours(mask, width, height, features);
    test::Require(mask == curved, "Line fitting changed a curved pane or its thin enclosing leading");
}
} // namespace

// Run independent geometric and material-evidence regressions without a graphics device.
int main()
{
    return test::Run({{"shaded pane edges", CheckShadedPaneEdges},
                      {"bright surroundings", CheckBrightSurround},
                      {"dark relief enclosure", CheckDarkReliefEnclosure},
                      {"unsupported contours", CheckUnsupportedContours},
                      {"interior structure", CheckInteriorStructure},
                      {"missing evidence", CheckMissingEvidence},
                      {"closed contour filling", CheckClosedContourFilling},
                      {"clean contour identity", CheckCleanContourIdentity}});
}
