#include "environment/WeatherLayers.h"
#include <numbers>

namespace ws
{
namespace
{
constexpr unsigned cloudsPerWeather = 2;
constexpr unsigned maximumParticles = 8192;
constexpr float radiansPerDegree = std::numbers::pi_v<float> / 180;

bool DescribeTexture(ID3D11ShaderResourceView& texture, bool& srgb)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    texture.GetDesc(&view);
    srgb = view.Format == DXGI_FORMAT_BC1_UNORM_SRGB || view.Format == DXGI_FORMAT_BC2_UNORM_SRGB ||
           view.Format == DXGI_FORMAT_BC3_UNORM_SRGB || view.Format == DXGI_FORMAT_BC7_UNORM_SRGB ||
           view.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    return view.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D;
}
float CloudWeatherWeight(const Environment& environment, bool outgoing)
{
    if (outgoing)
    {
        return 1 - environment.weatherBlend;
    }
    const bool distinctWeather = environment.previous && environment.previous != environment.current;
    return distinctWeather ? environment.weatherBlend : 1;
}
std::optional<Frame::WeatherParticles> PrepareParticles(const PrecipitationRecord& record,
                                                        const Environment& environment, float weight)
{
    if (weight <= 0 || record.type > 1)
    {
        return {};
    }
    const float box = static_cast<float>(std::clamp(record.boxSize, 1u, 32768u));
    const float density = SafeFloat(record.density, 0, 0, 1000);
    const unsigned count =
        static_cast<unsigned>(std::clamp(density * box * box * box / 1e6f, 0.f, float(maximumParticles)));
    const float sizeX = SafeFloat(record.sizeX, 0, 0, 200);
    const float sizeY = SafeFloat(record.sizeY, 0, 0, 200);
    if (!count || !sizeX || !sizeY || record.texture.empty())
    {
        return {};
    }

    Frame::WeatherParticles layer;
    layer.shape = {sizeX, sizeY, weight, static_cast<float>(record.type)};
    layer.motion = {environment.precipitationWind.x, environment.precipitationWind.y,
                    environment.precipitationWind.z - SafeFloat(record.gravity, 100, -10000, 10000),
                    SafeFloat(record.rotationSpeed, 0, -10000, 10000) * radiansPerDegree};
    layer.atlas = {static_cast<float>(std::clamp(record.atlasColumns, 1u, 64u)),
                   static_cast<float>(std::clamp(record.atlasRows, 1u, 64u)), 0,
                   SafeFloat(record.rotationRange, 0, 0, 360) * radiansPerDegree};
    layer.volume = {box, SafeFloat(record.offsetMin, 0, 0, 10000), SafeFloat(record.offsetMax, 0, 0, 10000),
                    static_cast<float>(record.seed)};
    layer.count = count;
    return layer;
}
} // namespace
void SampleCloudLayers(Frame& frame, const CloudSource& records, const WeatherTextureSource& textures)
{
    const auto& environment = frame.environment;
    for (unsigned source = 0; source < 2; ++source)
    {
        const bool outgoing = source == 1;
        if (outgoing && environment.previous == environment.current)
        {
            continue;
        }
        const auto weather = outgoing ? environment.previous : environment.current;
        if (!weather)
        {
            continue;
        }
        const float weatherWeight = CloudWeatherWeight(environment, outgoing);
        unsigned slot = source * cloudsPerWeather;
        for (const auto& record : records.ReadClouds(weather))
        {
            if (slot >= (source + 1) * cloudsPerWeather)
            {
                break;
            }
            if (record.texture.empty())
            {
                continue;
            }
            std::array<float, 4> alpha;
            for (unsigned time = 0; time < alpha.size(); ++time)
            {
                alpha[time] = SafeFloat(record.alpha[time], 0, 0, 1);
            }
            const float opacity = Weighted(alpha, environment.timeWeights) * weatherWeight;
            if (opacity < 0.001f)
            {
                continue;
            }
            auto texture = textures.Load(record.texture);
            if (!texture)
            {
                continue;
            }
            auto& layer = frame.clouds[slot++];
            layer.texture = std::move(texture);
            bool srgb{};
            if (!DescribeTexture(*layer.texture.Get(), srgb))
            {
                layer.texture.Reset();
                continue;
            }
            layer.params = {opacity, record.speedX, record.speedY, srgb ? 2.f : 1.f};
            layer.color = Weighted(record.color, environment.timeWeights);
        }
    }
}
void SampleWeatherParticles(Frame& frame, const PrecipitationSource& records,
                            const WeatherTextureSource& textures)
{
    const auto& environment = frame.environment;
    const bool transitioning =
        environment.previous && environment.previous != environment.current && environment.weatherBlend < 1;
    for (unsigned slot = 0; slot < frame.particles.size(); ++slot)
    {
        const bool outgoing = slot == 1;
        if (outgoing && !transitioning)
        {
            continue;
        }
        const auto weather = outgoing ? environment.previous : environment.current;
        if (!weather)
        {
            continue;
        }
        const auto record = records.ReadPrecipitation(weather);
        if (!record)
        {
            continue;
        }
        const float weight = transitioning
                                 ? ParticleWeatherWeight(environment.weatherBlend, outgoing,
                                                         outgoing ? record->endFade : record->beginFade)
                                 : 1;
        auto prepared = PrepareParticles(*record, environment, weight);
        if (!prepared)
        {
            continue;
        }
        auto texture = textures.Load(record->texture);
        if (!texture)
        {
            continue;
        }
        auto& layer = frame.particles[slot];
        layer.texture = std::move(texture);
        bool srgb{};
        if (!DescribeTexture(*layer.texture.Get(), srgb))
        {
            layer.texture.Reset();
            continue;
        }
        prepared->texture = std::move(layer.texture);
        prepared->atlas.z = srgb ? 1.f : 0.f;
        layer = std::move(*prepared);
    }
}
} // namespace ws
