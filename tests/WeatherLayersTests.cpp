#include "TestSupport.h"
#include "environment/WeatherLayers.h"
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace
{
using namespace ws;
using test::Require;
class WeatherRecords final : public CloudSource, public PrecipitationSource
{
  public:
    std::vector<CloudLayerRecord> incomingClouds, outgoingClouds;
    std::optional<PrecipitationRecord> incomingParticles, outgoingParticles;
    mutable unsigned outgoingCloudReads{};
    std::vector<CloudLayerRecord> ReadClouds(std::uint32_t weather) const override
    {
        if (weather == 1)
        {
            return incomingClouds;
        }
        if (weather == 2)
        {
            ++outgoingCloudReads;
            return outgoingClouds;
        }
        return {};
    }
    std::optional<PrecipitationRecord> ReadPrecipitation(std::uint32_t weather) const override
    {
        if (weather == 1)
        {
            return incomingParticles;
        }
        if (weather == 2)
        {
            return outgoingParticles;
        }
        return {};
    }
};
class Textures final : public WeatherTextureSource
{
  public:
    ComPtr<ID3D11ShaderResourceView> linear, srgb, cube;
    mutable std::vector<std::string> loads;
    explicit Textures(ID3D11Device& device)
    {
        linear = MakeView(device, DXGI_FORMAT_R8G8B8A8_UNORM, false);
        srgb = MakeView(device, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, false);
        cube = MakeView(device, DXGI_FORMAT_R8G8B8A8_UNORM, true);
    }
    ComPtr<ID3D11ShaderResourceView> Load(std::string_view path) const override
    {
        loads.emplace_back(path);
        if (path == "linear")
        {
            return linear;
        }
        if (path == "srgb")
        {
            return srgb;
        }
        if (path == "cube")
        {
            return cube;
        }
        return {};
    }

  private:
    static ComPtr<ID3D11ShaderResourceView> MakeView(ID3D11Device& device, DXGI_FORMAT format, bool cube)
    {
        D3D11_TEXTURE2D_DESC descriptor{};
        descriptor.Width = descriptor.Height = 4;
        descriptor.MipLevels = descriptor.SampleDesc.Count = 1;
        descriptor.ArraySize = cube ? 6 : 1;
        descriptor.Format = format;
        descriptor.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        descriptor.MiscFlags = cube ? D3D11_RESOURCE_MISC_TEXTURECUBE : 0;
        ComPtr<ID3D11Texture2D> texture;
        Require(SUCCEEDED(device.CreateTexture2D(&descriptor, nullptr, &texture)),
                "texture fixture creation failed");
        ComPtr<ID3D11ShaderResourceView> view;
        Require(SUCCEEDED(device.CreateShaderResourceView(texture.Get(), nullptr, &view)),
                "texture view fixture creation failed");
        return view;
    }
};
Frame TransitionFrame()
{
    Frame frame;
    frame.environment.current = 1;
    frame.environment.previous = 2;
    frame.environment.weatherBlend = 0.25f;
    frame.environment.timeWeights = {0, 1, 0, 0};
    frame.environment.precipitationWind = {10, 20, 30, 0};
    return frame;
}
CloudLayerRecord Cloud(std::string texture)
{
    CloudLayerRecord record;
    record.texture = std::move(texture);
    record.alpha = {1, 0.5f, 0, 0};
    record.color.fill({0.25f, 0.5f, 0.75f, 0});
    record.speedX = 0.001f;
    record.speedY = -0.002f;
    return record;
}
PrecipitationRecord Particles(std::string texture)
{
    PrecipitationRecord record;
    record.texture = std::move(texture);
    record.type = 1;
    record.boxSize = 100;
    record.density = 1;
    record.sizeX = 5;
    record.sizeY = 10;
    record.gravity = 100;
    record.rotationSpeed = 90;
    record.rotationRange = 180;
    record.atlasColumns = 4;
    record.atlasRows = 2;
    record.offsetMin = 20;
    record.offsetMax = 40;
    record.seed = 42;
    record.endFade = 255;
    return record;
}
void CheckCloudSelection(Textures& textures)
{
    WeatherRecords records;
    auto transparent = Cloud("linear");
    transparent.alpha.fill(0);
    records.incomingClouds = {transparent, Cloud("missing"), Cloud("srgb"), Cloud("linear"), Cloud("unused")};
    records.outgoingClouds = {Cloud("linear")};
    auto frame = TransitionFrame();
    SampleCloudLayers(frame, records, textures);
    Require(frame.clouds[0].texture == textures.srgb && frame.clouds[1].texture == textures.linear &&
                frame.clouds[2].texture == textures.linear && !frame.clouds[3].texture,
            "cloud selection did not preserve two slots per weather and source order");
    Require(frame.clouds[0].params.x == 0.125f && frame.clouds[2].params.x == 0.375f,
            "cloud alpha did not combine time-of-day and weather weights");
    Require(frame.clouds[0].params.w == 2 && frame.clouds[1].params.w == 1 && frame.clouds[0].color.y == 0.5f,
            "cloud texture color space or authored color was lost");
    Require(frame.clouds[0].params.y == 0.001f && frame.clouds[0].params.z == -0.002f,
            "cloud motion was lost");
    Require(std::find(textures.loads.begin(), textures.loads.end(), "unused") == textures.loads.end(),
            "cloud sampling loaded beyond its slot budget");
    records.outgoingCloudReads = 0;
    auto unchanged = TransitionFrame();
    unchanged.environment.previous = unchanged.environment.current;
    SampleCloudLayers(unchanged, records, textures);
    Require(records.outgoingCloudReads == 0 && unchanged.clouds[0].params.x == 0.5f,
            "identical weather was duplicated or faded");
    records.incomingClouds = {Cloud("cube"), Cloud("srgb"), Cloud("linear")};
    auto wrongDimension = TransitionFrame();
    SampleCloudLayers(wrongDimension, records, textures);
    Require(!wrongDimension.clouds[0].texture && wrongDimension.clouds[1].texture == textures.srgb,
            "non-2D cloud texture was accepted or changed the existing slot reservation");
}
void CheckParticleSettings(Textures& textures)
{
    WeatherRecords records;
    records.incomingParticles = Particles("srgb");
    records.outgoingParticles = Particles("linear");
    auto frame = TransitionFrame();
    SampleWeatherParticles(frame, records, textures);
    const auto& incoming = frame.particles[0];
    const auto& outgoing = frame.particles[1];
    Require(incoming.count == 1 && incoming.shape.x == 5 && incoming.shape.y == 10 &&
                incoming.shape.z == 0.25f && outgoing.shape.z == 0.75f,
            "particle density, authored size or weather fade changed");
    Require(incoming.motion.x == 10 && incoming.motion.y == 20 && incoming.motion.z == -70,
            "particles did not combine captured wind and record gravity");
    Require(std::abs(incoming.motion.w - std::numbers::pi_v<float> / 2) < 0.00001f &&
                std::abs(incoming.atlas.w - std::numbers::pi_v<float>) < 0.00001f,
            "particle rotation was not converted from degrees");
    Require(incoming.atlas.x == 4 && incoming.atlas.y == 2 && incoming.atlas.z == 1 && outgoing.atlas.z == 0,
            "particle atlas dimensions or color-space flags changed");
    Require(incoming.volume.x == 100 && incoming.volume.y == 20 && incoming.volume.z == 40 &&
                incoming.volume.w == 42,
            "particle volume or deterministic seed changed");
    records.incomingParticles->boxSize = 32768;
    records.incomingParticles->density = 1000;
    records.incomingParticles->atlasRows = 0;
    records.incomingParticles->atlasColumns = 100;
    auto bounded = TransitionFrame();
    SampleWeatherParticles(bounded, records, textures);
    Require(bounded.particles[0].count == 8192 && bounded.particles[0].atlas.x == 64 &&
                bounded.particles[0].atlas.y == 1,
            "particle budgets or atlas bounds were exceeded");
}
void CheckParticleFallbacks(Textures& textures)
{
    WeatherRecords records;
    const auto checkRejected = [&](std::optional<PrecipitationRecord> record)
    {
        records.incomingParticles = std::move(record);
        auto frame = TransitionFrame();
        frame.environment.previous = 0;
        SampleWeatherParticles(frame, records, textures);
        Require(!frame.particles[0].texture && frame.particles[0].count == 0,
                "invalid particle inputs produced a renderable layer");
    };
    checkRejected({});
    auto invalid = Particles("srgb");
    invalid.type = 2;
    checkRejected(invalid);
    invalid = Particles("srgb");
    invalid.density = std::numeric_limits<float>::quiet_NaN();
    checkRejected(invalid);
    invalid = Particles("srgb");
    invalid.sizeX = 0;
    checkRejected(invalid);
    checkRejected(Particles("missing"));
    checkRejected(Particles("cube"));
    records.incomingParticles = Particles("srgb");
    records.incomingParticles->beginFade = 255;
    auto hidden = TransitionFrame();
    SampleWeatherParticles(hidden, records, textures);
    Require(!hidden.particles[0].texture, "particle fade threshold was ignored");
}
} // namespace
int main()
{
    try
    {
        ComPtr<ID3D11Device> device;
        Require(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                                            D3D11_SDK_VERSION, &device, nullptr, nullptr)),
                "WARP device creation failed");
        Textures textures(*device.Get());
        return test::Run({
            {"cloud selection", [&] { CheckCloudSelection(textures); }},
            {"particle settings", [&] { CheckParticleSettings(textures); }},
            {"particle fallbacks", [&] { CheckParticleFallbacks(textures); }},
        });
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
