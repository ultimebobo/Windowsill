#include "environment/EngineWeatherLayers.h"
#include "environment/EngineColors.h"
#include "core/ProcessLifetime.h"
#include "rendering/RetainedTexture.h"

namespace ws
{
namespace
{
class EngineWeatherLayers final : public CloudSource, public PrecipitationSource
{
  public:
    std::vector<CloudLayerRecord> ReadClouds(std::uint32_t id) const override
    {
        auto* weather = RE::TESForm::LookupByID<RE::TESWeather>(id);
        if (!weather)
        {
            return {};
        }
        std::vector<CloudLayerRecord> layers;
        for (unsigned index = 0; index < 32; ++index)
        {
            if (weather->cloudLayerDisabledBits & (1u << index))
            {
                continue;
            }
            const auto& path = weather->cloudTextures[index].textureName;
            if (path.empty())
            {
                continue;
            }
            CloudLayerRecord layer;
            layer.texture = path.c_str();
            for (unsigned time = 0; time < layer.alpha.size(); ++time)
            {
                layer.alpha[time] = weather->cloudAlpha[index][time];
                layer.color[time] = AuthoredColor(weather->cloudColorData[index][time]);
            }
            layer.speedX = weather->cloudLayerSpeedX[index] / 127.0f * 0.002f;
            layer.speedY = weather->cloudLayerSpeedY[index] / 127.0f * 0.002f;
            layers.push_back(std::move(layer));
        }
        return layers;
    }
    std::optional<PrecipitationRecord> ReadPrecipitation(std::uint32_t id) const override
    {
        auto* weather = RE::TESForm::LookupByID<RE::TESWeather>(id);
        auto* data = weather ? weather->precipitationData : nullptr;
        using Setting = RE::BGSShaderParticleGeometryData::DataID;
        if (!data || data->GetRuntimeData().data.size() < static_cast<unsigned>(Setting::kTotal))
        {
            return {};
        }
        const auto get = [&](Setting setting) { return data->GetSettingValue(setting); };
        PrecipitationRecord record;
        record.texture = data->GetRuntimeData().particleTexture.textureName.c_str();
        record.type = get(Setting::kParticleType).i;
        record.boxSize = get(Setting::kBoxSize).i;
        record.density = get(Setting::kParticleDensity).f;
        record.sizeX = get(Setting::kParticleSizeX).f;
        record.sizeY = get(Setting::kParticleSizeY).f;
        record.gravity = get(Setting::kGravityVelocity).f;
        record.rotationSpeed = get(Setting::kRotationVelocity).f;
        record.rotationRange = get(Setting::kStartRotationRange).f;
        record.atlasColumns = get(Setting::kNumSubtexturesX).i;
        record.atlasRows = get(Setting::kNumSubtexturesY).i;
        record.offsetMin = get(Setting::kCenterOffsetMin).f;
        record.offsetMax = get(Setting::kCenterOffsetMax).f;
        record.seed = data->GetFormID() % 65536;
        record.beginFade = static_cast<std::uint8_t>(weather->data.precipitationBeginFadeIn);
        record.endFade = static_cast<std::uint8_t>(weather->data.precipitationEndFadeOut);
        return record;
    }
};
class EngineWeatherTextures final : public WeatherTextureSource
{
  public:
    ComPtr<ID3D11ShaderResourceView> Load(std::string_view path) const override
    {
        RE::NiPointer<RE::NiTexture> texture;
        const std::string terminated(path);
        RE::BSShaderManager::GetTexture(terminated.c_str(), true, texture, false);
        auto* source = texture ? netimmerse_cast<RE::NiSourceTexture*>(texture.get()) : nullptr;
        if (!source || !source->rendererTexture || !source->rendererTexture->resourceView)
        {
            return {};
        }
        return RetainTextureView(
            reinterpret_cast<ID3D11ShaderResourceView*>(source->rendererTexture->resourceView));
    }
};
} // namespace
const CloudSource& GameCloudSource()
{
    return ProcessLifetime<EngineWeatherLayers>();
}
const PrecipitationSource& GamePrecipitationSource()
{
    return ProcessLifetime<EngineWeatherLayers>();
}
const WeatherTextureSource& GameWeatherTextures()
{
    return ProcessLifetime<EngineWeatherTextures>();
}
} // namespace ws
