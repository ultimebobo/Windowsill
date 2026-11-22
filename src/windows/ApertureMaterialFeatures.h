// Describe local material appearance and frame relief for a shared, texture-independent glass classifier.
#pragma once
#include "ApertureHeight.h"
#include <string_view>

namespace ws
{
inline constexpr unsigned apertureDescriptorCount = 72;
inline constexpr unsigned apertureDescriptorVersion = 1;
using ApertureDescriptor = std::array<std::uint8_t, apertureDescriptorCount>;
inline constexpr std::array<unsigned, 3> apertureDescriptorRadii{1, 4, 128};

namespace aperture_descriptors
{
inline constexpr unsigned channels = 12;
using Statistics = std::array<float, channels>;

// Quantize bounded evidence identically during offline fitting and runtime classification.
inline std::uint8_t Byte(double value)
{
    return static_cast<std::uint8_t>(std::clamp(std::lround(value * 255), 0l, 255l));
}

// Average one image axis in linear time with clipped texture-border support.
inline std::vector<Statistics> Average(const std::vector<Statistics>& input, unsigned width, unsigned height,
                                       unsigned radius, bool vertical)
{
    std::vector<Statistics> output(input.size());
    const unsigned lines = vertical ? width : height, length = vertical ? height : width;
    const unsigned step = vertical ? width : 1;
    for (unsigned line = 0; line < lines; ++line)
    {
        const unsigned start = vertical ? line : line * width;
        std::array<double, channels> sum{};
        unsigned low = 0, high = 0;
        for (unsigned position = 0; position < length; ++position)
        {
            const unsigned first = position > radius ? position - radius : 0;
            const unsigned last = std::min(length, position + radius + 1);
            while (high < last)
            {
                const auto& values = input[start + high++ * step];
                for (unsigned channel = 0; channel < channels; ++channel)
                {
                    sum[channel] += values[channel];
                }
            }
            while (low < first)
            {
                const auto& values = input[start + low++ * step];
                for (unsigned channel = 0; channel < channels; ++channel)
                {
                    sum[channel] -= values[channel];
                }
            }
            auto& mean = output[start + position * step];
            for (unsigned channel = 0; channel < channels; ++channel)
            {
                mean[channel] = float(sum[channel] / (last - first));
            }
        }
    }
    return output;
}

} // namespace aperture_descriptors

// Measure source material, local contrast, relative relief, and broad context without any input identities.
inline std::vector<ApertureDescriptor>
MakeApertureMaterialFeatures(const std::vector<ApertureFeature>& features,
                             const std::vector<std::uint8_t>& previous, unsigned width, unsigned height,
                             unsigned sourceFlags)
{
    using namespace aperture_descriptors;
    const std::size_t count = std::size_t(width) * height;
    if (!width || !height || count > 1048576 || features.size() != count || previous.size() != count)
    {
        return {};
    }
    const bool hasNormal = sourceFlags & 1;
    std::vector<unsigned> normalHistogram(65536), colorHistogram(32768);
    for (const auto& feature : features)
    {
        ++normalHistogram[feature.rawNormalX * 256 + feature.rawNormalY];
        ++colorHistogram[(feature.red / 8) * 1024 + (feature.green / 8) * 32 + feature.blue / 8];
    }
    const unsigned normalMode =
        unsigned(std::max_element(normalHistogram.begin(), normalHistogram.end()) - normalHistogram.begin());
    const unsigned colorMode =
        unsigned(std::max_element(colorHistogram.begin(), colorHistogram.end()) - colorHistogram.begin());
    const double biasX = (normalMode / 256) / 127.5 - 1, biasY = (normalMode % 256) / 127.5 - 1;
    const double matte[3]{((colorMode / 1024) * 8 + 4) / 255.0, (((colorMode / 32) % 32) * 8 + 4) / 255.0,
                          ((colorMode % 32) * 8 + 4) / 255.0};
    double convention = 0;
    for (unsigned y = 1; y + 1 < height; ++y)
    {
        for (unsigned x = 1; x + 1 < width; ++x)
        {
            const unsigned pixel = y * width + x;
            convention += (double(features[pixel + width].normalX) - features[pixel - width].normalX) *
                          (double(features[pixel + 1].normalY) - features[pixel - 1].normalY);
        }
    }
    const double ySign = convention < 0 ? -1 : 1;
    const auto relativeHeight =
        hasNormal ? ReconstructApertureHeight(features, width, height) : std::vector<float>(count);
    std::vector<ApertureDescriptor> descriptors(count);
    std::vector<Statistics> input(count);
    for (unsigned pixel = 0; pixel < count; ++pixel)
    {
        const auto& feature = features[pixel];
        auto& descriptor = descriptors[pixel];
        const double red = feature.red / 255.0, green = feature.green / 255.0, blue = feature.blue / 255.0;
        const double light = red * .2126 + green * .7152 + blue * .0722;
        const double nx = hasNormal ? feature.rawNormalX / 127.5 - 1 - biasX : 0;
        const double ny = hasNormal ? (feature.rawNormalY / 127.5 - 1 - biasY) * ySign : 0;
        const double normalSquare = nx * nx + ny * ny;
        const double pigment = std::max({red, green, blue, .01});
        const double matteDistance =
            std::sqrt((red - matte[0]) * (red - matte[0]) + (green - matte[1]) * (green - matte[1]) +
                      (blue - matte[2]) * (blue - matte[2])) /
            std::sqrt(3.0);
        descriptor = {feature.red,
                      feature.green,
                      feature.blue,
                      std::uint8_t((feature.relief & 127) * 2),
                      feature.normalVariance,
                      feature.hint,
                      feature.glow,
                      feature.environment,
                      feature.material,
                      feature.colorVariance,
                      feature.diffuseAlpha,
                      feature.normalAlpha,
                      Byte(std::sqrt(normalSquare)),
                      std::uint8_t(previous[pixel] >= 128 ? 255 : 0),
                      std::uint8_t(hasNormal ? 255 : 0),
                      std::uint8_t(sourceFlags & 4 ? 255 : 0),
                      std::uint8_t(sourceFlags & 2 ? 255 : 0),
                      std::uint8_t(sourceFlags & 8 ? 255 : 0),
                      Byte(red / pigment),
                      Byte(green / pigment),
                      Byte(blue / pigment),
                      Byte(matteDistance),
                      Byte((relativeHeight[pixel] + 16) / 32),
                      feature.diffuseAlpha,
                      feature.normalAlpha,
                      std::uint8_t(feature.relief & 128 ? 255 : 0),
                      Byte(light),
                      Byte(std::sqrt(std::max(0.0, 1 - normalSquare)))};
        descriptor[67] = Byte(.5 + float(nx) * .5);
        descriptor[68] = Byte(.5 + float(ny) * .5);
        input[pixel] = {float(red),
                        float(green),
                        float(blue),
                        float(light * light),
                        float(nx),
                        float(ny),
                        float(normalSquare),
                        feature.hint / 255.f,
                        feature.glow / 255.f,
                        previous[pixel] >= 128 ? 1.f : 0.f,
                        feature.normalAlpha / 255.f,
                        feature.diffuseAlpha / 255.f};
    }

    std::array<double, 2> alphaSum{}, alphaFlux{};
    double curvatureSum = 0;
    for (unsigned scale = 0; scale < apertureDescriptorRadii.size(); ++scale)
    {
        const auto horizontal = Average(input, width, height, apertureDescriptorRadii[scale], false);
        const auto means = Average(horizontal, width, height, apertureDescriptorRadii[scale], true);
        for (unsigned y = 0; y < height; ++y)
        {
            for (unsigned x = 0; x < width; ++x)
            {
                const unsigned pixel = y * width + x;
                const auto& mean = means[pixel];
                const double light = mean[0] * .2126 + mean[1] * .7152 + mean[2] * .0722;
                const double deviation = std::sqrt(std::max(0.0, mean[3] - light * light));
                const double normalSquare = mean[4] * mean[4] + mean[5] * mean[5];
                const unsigned left = y * width + (x ? x - 1 : x),
                               right = y * width + std::min(x + 1, width - 1);
                const unsigned top = (y ? y - 1 : y) * width + x,
                               bottom = std::min(y + 1, height - 1) * width + x;
                const double curvature =
                    (means[right][4] - means[left][4] + means[bottom][5] - means[top][5]) * .5;
                const double center =
                    input[pixel][0] * .2126 + input[pixel][1] * .7152 + input[pixel][2] * .0722;
                auto* values = descriptors[pixel].data() + 28 + scale * 13;
                values[0] = Byte(mean[0]);
                values[1] = Byte(mean[1]);
                values[2] = Byte(mean[2]);
                values[3] = Byte(deviation * 4);
                values[4] = Byte(std::sqrt(normalSquare));
                values[5] = Byte(std::sqrt(std::max(0.0, mean[6] - normalSquare)) / std::sqrt(2.0));
                values[6] = Byte(mean[7]);
                values[7] = Byte(mean[8]);
                values[8] = Byte(mean[9]);
                values[9] = Byte(mean[10]);
                values[10] = Byte(.5 + curvature * 4);
                values[11] = Byte(.5 + (center - light) / (deviation + .03) * .125);
                values[12] = Byte(mean[11]);
                if (!scale)
                {
                    curvatureSum += curvature;
                    const double diffuse = features[pixel].diffuseAlpha / 255.0,
                                 normal = features[pixel].normalAlpha / 255.0;
                    alphaSum[0] += diffuse;
                    alphaSum[1] += normal;
                    alphaFlux[0] -= diffuse * curvature;
                    alphaFlux[1] -= normal * curvature;
                }
            }
        }
    }
    for (unsigned channel = 0; channel < 2; ++channel)
    {
        const double alignment = alphaFlux[channel] + alphaSum[channel] / count * curvatureSum;
        if (alignment < 0)
        {
            for (auto& descriptor : descriptors)
            {
                descriptor[23 + channel] = 255 - descriptor[23 + channel];
            }
        }
    }
    return descriptors;
}
} // namespace ws
