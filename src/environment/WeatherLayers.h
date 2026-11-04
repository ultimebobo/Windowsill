#pragma once
#include "scene/SceneTypes.h"
#include <optional>
#include <string_view>

namespace ws
{
struct CloudLayerRecord
{
    std::string texture;
    std::array<float, 4> alpha{};
    std::array<Float4, 4> color{};
    float speedX{}, speedY{};
};
struct PrecipitationRecord
{
    std::string texture;
    unsigned type{}, boxSize{}, atlasColumns{}, atlasRows{}, seed{}, beginFade{}, endFade{};
    float density{}, sizeX{}, sizeY{}, gravity{}, rotationSpeed{}, rotationRange{}, offsetMin{}, offsetMax{};
};
class CloudSource
{
  public:
    virtual ~CloudSource() = default;
    // Enabled cloud layers in record order; an unknown weather returns an empty list.
    virtual std::vector<CloudLayerRecord> ReadClouds(std::uint32_t weather) const = 0;
};
class PrecipitationSource
{
  public:
    virtual ~PrecipitationSource() = default;
    // Missing or incomplete weather-particle records return no value.
    virtual std::optional<PrecipitationRecord> ReadPrecipitation(std::uint32_t weather) const = 0;
};
class WeatherTextureSource
{
  public:
    virtual ~WeatherTextureSource() = default;
    // A missing texture returns empty. Samplers validate dimensions before rendering.
    virtual ComPtr<ID3D11ShaderResourceView> Load(std::string_view path) const = 0;
};
void SampleCloudLayers(Frame& frame, const CloudSource& records, const WeatherTextureSource& textures);
void SampleWeatherParticles(Frame& frame, const PrecipitationSource& records,
                            const WeatherTextureSource& textures);
} // namespace ws
