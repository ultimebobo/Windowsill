// Retain supported exterior and glass geometry, materials, and controller data.
#include "geometry/GeometryCapture.h"
#include "geometry/VertexLayout.h"
#include "geometry/TerrainLOD.h"
#include "geometry/SceneryProbe.h"
#include "geometry/TreeInstance.h"
#include "geometry/PaneCaptureCache.h"
#include "environment/EnvironmentSampling.h"
#include "scene/SceneTraversal.h"
#include "geometry/GeometryPolicy.h"
#include "geometry/SurfacePolicy.h"
#include "geometry/MotionCapture.h"
#include "rendering/RetainedTexture.h"
#include <RE/N/NiInterpController.h>
#include <RE/N/NiBillboardNode.h>
#include <RE/B/BSDismemberSkinInstance.h>
#include <RE/B/BSLightingShaderMaterialGlowmap.h>
#include <RE/B/BSLightingShaderMaterialMultiLayerParallax.h>

namespace ws
{
namespace
{
// Borrow a host view only while reading the live material on the game thread.
ID3D11ShaderResourceView* SourceTextureView(RE::NiSourceTexture* texture)
{
    return texture && texture->rendererTexture
               ? reinterpret_cast<ID3D11ShaderResourceView*>(texture->rendererTexture->resourceView)
               : nullptr;
}
// Retain a canonical independent view and give its consumer ownership of the cache lease.
ComPtr<ID3D11ShaderResourceView> TextureView(RE::NiSourceTexture* texture, TextureLease& lease,
                                             RetainedTextureCache* textures,
                                             D3D11_SRV_DIMENSION dimension = D3D11_SRV_DIMENSION_TEXTURE2D)
{
    auto* source = SourceTextureView(texture);
    if (textures)
    {
        lease = textures->Acquire(source, dimension);
        return lease ? lease->view : ComPtr<ID3D11ShaderResourceView>{};
    }
    return RetainTextureView(source, dimension);
}
// Keep the source owner and shared lease until the last retained draw releases the texture.
ComPtr<ID3D11ShaderResourceView> TextureView(RE::NiSourceTexture* texture, Draw& draw,
                                             RetainedTextureCache* textures,
                                             D3D11_SRV_DIMENSION dimension = D3D11_SRV_DIMENSION_TEXTURE2D)
{
    TextureLease lease;
    auto view = TextureView(texture, lease, textures, dimension);
    if (view)
    {
        if (lease && std::find(draw.textureLeases.begin(), draw.textureLeases.end(), lease) ==
                         draw.textureLeases.end())
        {
            draw.textureLeases.push_back(std::move(lease));
        }
        if (std::none_of(draw.textureOwners.begin(), draw.textureOwners.end(),
                         [texture](const auto& owner) { return owner.get() == texture; }))
        {
            draw.textureOwners.emplace_back(texture);
        }
    }
    return view;
}
// Reconstruct the camera-facing node chain for a draw with a stationary parent.
void CaptureBillboards(RE::BSGeometry* geometry, Draw& draw)
{
    std::vector<RE::NiAVObject*> chain;
    for (RE::NiAVObject* node = geometry; node && chain.size() < 80; node = node->parent)
    {
        chain.push_back(node);
    }
    std::reverse(chain.begin(), chain.end());
    auto first = std::find_if(chain.begin(), chain.end(), [](auto* node)
                              { return netimmerse_cast<RE::NiBillboardNode*>(node) != nullptr; });
    if (first == chain.end())
    {
        return;
    }
    // Unsupported/nested modes retain their captured pose as a whole.
    for (auto i = first; i != chain.end(); ++i)
    {
        if (auto* billboard = netimmerse_cast<RE::NiBillboardNode*>(*i))
        {
            if (!SupportedBillboard(static_cast<unsigned>(billboard->GetMode())))
            {
                return;
            }
        }
    }
    const auto parent = (*first)->parent ? ToMatrix((*first)->parent->world) : Mat4::Identity();
    draw.billboards.push_back({parent});
    float scale = std::sqrt(Distance2(TransformDirection(parent, {1, 0, 0}), {}));
    float radius = 0;
    for (auto i = first; i != chain.end(); ++i)
    {
        auto* billboard = netimmerse_cast<RE::NiBillboardNode*>(*i);
        draw.billboards.push_back(
            {ToMatrix((*i)->local), billboard ? static_cast<unsigned>(billboard->GetMode()) : ~0u});
        if (i != first)
        {
            radius += scale * std::sqrt(Distance2(ToVector((*i)->local.translate), {}));
        }
        scale *= std::abs((*i)->local.scale);
    }
    Mat4 inverse{};
    if (!Inverse(draw.world, inverse))
    {
        draw.billboards.clear();
        return;
    }
    radius += scale * std::sqrt(Distance2(Transform(inverse, draw.center), {})) + draw.radius;
    draw.center = Transform(parent, ToVector((*first)->local.translate));
    draw.radius = radius;
}
// Sample active float interpolators without changing their live state.
IncrementalTask SampleEffectAnimation(std::vector<EffectCurve>& curves,
                                      RE::NiPointer<RE::BSShaderProperty> property,
                                      std::optional<double> origin)
{
    if (!property)
    {
        co_return;
    }
    unsigned visited = 0;
    for (RE::NiPointer<RE::NiTimeController> controller{property->GetControllers()};
         controller && visited++ < 32;
         controller = RE::NiPointer<RE::NiTimeController>{controller->GetNext()})
    {
        co_await IncrementalTask::Pause{};
        if (!controller->flags.any(RE::NiTimeController::Flag::kActive) ||
            controller->flags.any(RE::NiTimeController::Flag::kManagerControlled) ||
            std::strcmp(controller->GetRTTI()->GetName(), "BSEffectShaderPropertyFloatController") != 0)
        {
            continue;
        }
        auto* interpController = netimmerse_cast<RE::NiInterpController*>(controller.get());
        if (!interpController)
        {
            continue;
        }
        // The engine exposes the controlled variable as its numeric controller ID.
        // Avoid private controller layouts, pointer offsets and source mutations.
        const char* id = interpController->GetCtlrID();
        if (!id || id[0] < '0' || id[0] > '9' || id[1])
        {
            continue;
        }
        const unsigned variable = id[0] - '0';
        if (variable != 0 && variable < 5)
        {
            continue;
        }
        auto* source = netimmerse_cast<RE::NiFloatInterpolator*>(interpController->GetInterpolator());
        if (!source)
        {
            continue;
        }
        if (!std::isfinite(controller->loKeyTime) || !std::isfinite(controller->hiKeyTime) ||
            controller->hiKeyTime <= controller->loKeyTime ||
            controller->hiKeyTime - controller->loKeyTime > 3600 || !std::isfinite(controller->frequency) ||
            !std::isfinite(controller->scaledTime))
        {
            continue;
        }
        profiling::Scope cloning(profiling::Phase::EffectClone);
        RE::NiPointer<RE::NiObject> copy{source->Clone()};
        cloning.Finish();
        auto* sampler = netimmerse_cast<RE::NiFloatInterpolator*>(copy.get());
        if (!sampler || sampler == source)
        {
            continue;
        }
        EffectCurve curve;
        curve.variable = variable;
        curve.begin = controller->loKeyTime;
        curve.end = controller->hiKeyTime;
        curve.cycle = (static_cast<unsigned>(controller->flags.underlying()) >> 1) & 3;
        if (curve.cycle > 2)
        {
            continue;
        }
        curve.frequency = controller->frequency;
        if (controller->flags.any(RE::NiTimeController::Flag::kPlayBackwards))
        {
            curve.frequency = -curve.frequency;
        }
        curve.phase = std::clamp(controller->scaledTime, curve.begin, curve.end);
        if (curve.cycle == 1 && std::isfinite(controller->weightedLastTime))
        {
            const float duration = curve.end - curve.begin;
            const float phase =
                std::fmod(std::fmod(controller->weightedLastTime - curve.begin, 2 * duration) + 2 * duration,
                          2 * duration);
            if (phase > duration)
            {
                curve.phase = curve.end + (curve.end - curve.phase);
            }
        }
        if (origin)
        {
            curve.phase -= static_cast<float>((AnimationTime() - *origin) * curve.frequency);
        }
        for (unsigned i = 0; i <= 256; ++i)
        {
            co_await IncrementalTask::Pause{};
            float value{};
            bool sampled = false;
            {
                profiling::Scope sampling(profiling::Phase::EffectSample);
                sampled = sampler->Update5(std::lerp(curve.begin, curve.end, i / 256.f), nullptr, value);
            }
            if (!sampled || !std::isfinite(value))
            {
                curve.samples.clear();
                break;
            }
            curve.samples.push_back(value);
        }
        if (!curve.samples.empty())
        {
            curves.push_back(std::move(curve));
        }
    }
    co_return;
}

// Complete effect capture synchronously for callers that do not supply a staged animation.
std::vector<EffectCurve> CaptureEffectAnimation(RE::BSShaderProperty* property)
{
    std::vector<EffectCurve> curves;
    auto task = SampleEffectAnimation(curves, RE::NiPointer<RE::BSShaderProperty>{property}, {});
    while (task.Resume())
    {
    }
    return curves;
}

// Copy stable inputs from the outdoor water shader, including authored ripple textures.
bool CaptureWater(RE::BSShaderProperty& property, Draw& draw, const RE::TESWaterForm* type,
                  RetainedTextureCache* textures)
{
    using Flag = RE::BSWaterShaderProperty::WaterFlag;
    const auto& flags = static_cast<RE::BSWaterShaderProperty&>(property).waterFlags;
    if (flags.any(Flag::kDisplacement, Flag::kUnderwater))
    {
        return false;
    }
    const auto& source = static_cast<const RE::BSWaterShaderMaterial&>(*property.material);
    auto water = std::make_shared<WaterSurface>();
    auto& material = water->material;
    const auto color = [](const auto& value, float extra)
    {
        return Float4{SafeFloat(value.red, .1f, 0, 1), SafeFloat(value.green, .2f, 0, 1),
                      SafeFloat(value.blue, .25f, 0, 1), extra};
    };
    material.deep = color(source.deepWaterColor, 1);
    material.shallow = color(source.shallowWaterColor, SafeFloat(source.aboveWaterFogDistFar, 192, 1, 1e6f));
    const bool reflect = flags.any(Flag::kUseReflections, Flag::kUseCubemapReflections, Flag::kLODWater);
    material.reflection =
        color(source.reflectionColor, reflect ? SafeFloat(source.reflectionAmount, .65f, 0, 1) : 0);
    material.lighting = {SafeFloat(source.fresnelAmount, .04f, 0, 1),
                         SafeFloat(source.sunSpecularPower, 128, 1, 1024),
                         type ? SafeFloat(type->data.sunSpecularMagnitude, 1, 0, 4) : 1.f,
                         flags.any(Flag::kVertexAlphaDepth) ? 1.f : 0.f};
    material.useVertexUV = flags.any(Flag::kVertexUV) && draw.hasUV;
    const RE::NiPoint2 scroll[]{source.normalScroll1, source.normalScroll2, source.normalScroll3};
    RE::NiSourceTexture* normals[]{source.normalTexture1.get(), source.normalTexture2.get(),
                                   source.normalTexture3.get()};
    for (unsigned i = 0; i < material.layers.size(); ++i)
    {
        water->normals[i] = TextureView(normals[i], draw, textures);
        const float wavelength = SafeFloat(source.uvScaleA[i], 256, 1, 32768);
        const float strength = SafeFloat(source.amplitudeA[i], .2f, 0, 2);
        auto velocity = WaterFallbackVelocity(i);
        if (type)
        {
            // The material stores the current offsets. The water record defines their speed and bearing.
            const float speed = SafeFloat(type->data.noiseWindSpeedA[i], 0, -16, 16);
            const float direction = SafeFloat(type->data.noiseWindDirectionA[i], 0, -360, 360);
            velocity = WaterScrollVelocity(direction, speed);
        }
        material.phases[i] = {SafeFloat(scroll[i].x, 0, -1e6f, 1e6f), SafeFloat(scroll[i].y, 0, -1e6f, 1e6f)};
        material.layers[i] = {WaterLayerFrequency(wavelength, material.useVertexUV), strength, velocity[0],
                              velocity[1]};
    }
    if (flags.any(Flag::kUseCubemapReflections))
    {
        draw.environment = TextureView(source.staticReflectionTexture.get(), draw, textures,
                                       D3D11_SRV_DIMENSION_TEXTURECUBE);
    }
    draw.distant = flags.any(Flag::kLODWater);
    draw.water = std::move(water);
    return true;
}

// Retain the engine's shared projected coating and its property-specific coverage controls.
void CaptureProjectedMaterial(const RE::BSLightingShaderProperty& lighting, Draw& draw, bool wind,
                              RetainedTextureCache* textures)
{
    using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
    using MaterialFeature = RE::BSShaderMaterial::Feature;
    const auto feature = static_cast<MaterialFeature>(draw.materialFeature);
    auto coating = std::make_shared<ProjectedSurface>();
    const auto& authored = lighting.projectedUVParams;
    coating->parameters = ProjectedCoverage({authored.red, authored.green, authored.blue, authored.alpha});
    const auto& color = lighting.projectedUVColor;
    coating->color = {color.red, color.green, color.blue, color.alpha};
    auto* graphics = RE::BSGraphics::State::GetSingleton();
    if (graphics)
    {
        RE::NiSourceTexture* sources[]{
            graphics->defaultTextureProjNoiseMap.get(), graphics->defaultTextureProjDiffuseMap.get(),
            graphics->defaultTextureProjNormalMap.get(), graphics->defaultTextureProjNormalDetailMap.get()};
        for (unsigned index = 0; index < coating->textures.size(); ++index)
        {
            coating->textures[index] = TextureView(sources[index], draw, textures);
        }
    }
    coating->tiling = CaptureProjectedTiling(RE::INIPrefSettingCollection::GetSingleton(),
                                            coating->textures[1] != nullptr,
                                            IsSRGBTexture(coating->textures[1].Get()));
    const bool hdObject =
        lighting.flags.any(Flag::kHDLODObjects) || feature == MaterialFeature::kLODObjectsHD;
    coating->flags = {wind || hdObject ? 1.f : 0.f, hdObject ? 1.f : 0.f, coating->textures[2] ? 1.f : 0.f,
                      coating->textures[3] ? 1.f : 0.f};
    draw.projectedSurface = std::move(coating);
}

// Select the typed material adapter and copy textures and render state.
bool CaptureMaterial(RE::BSGeometry* geometry, Draw& draw, GeometryUse use, SelectionStats* selection,
                     const RE::TESWaterForm* waterType = nullptr,
                     const std::vector<EffectCurve>* animation = nullptr,
                     RetainedTextureCache* textures = nullptr)
{
    profiling::Scope materialTiming(profiling::Phase::MaterialCapture);
    auto& data = geometry->GetGeometryRuntimeData();
    auto* property = data.shaderProperty.get();
    if (!property)
    {
        return {};
    }
    if (use == GeometryUse::Exterior && netimmerse_cast<RE::BSDistantTreeShaderProperty*>(property))
    {
        auto* atlas = property->GetBaseTexture();
        if (!atlas)
        {
            atlas = netimmerse_cast<RE::NiSourceTexture*>(RE::BGSDistantTreeBlock::GetAtlasTexture().get());
        }
        draw.diffuse = TextureView(atlas, draw, textures);
        if (!draw.diffuse)
        {
            return false;
        }
        draw.texture = atlas && !atlas->name.empty() ? Lowercase(atlas->name.c_str()) : "";
        draw.diffuseSRGB = IsSRGBTexture(draw.diffuse.Get());
        draw.shape = geometry->name.empty() ? "" : Lowercase(geometry->name.c_str());
        draw.distant = true;
        draw.surface = {.5f, 4, 1, 0};
        draw.detail.w = 1;
        draw.clampMode = 0;
        draw.shaderFlags = property->flags.underlying();
        return true;
    }
    if (!property->material)
    {
        return false;
    }
    if (property->GetMaterialType() == RE::BSShaderMaterial::Type::kWater)
    {
        return use == GeometryUse::Exterior &&
               property->material->GetType() == RE::BSShaderMaterial::Type::kWater &&
               CaptureWater(*property, draw, waterType, textures);
    }
    using Flag = RE::BSShaderProperty::EShaderPropertyFlag;
    if (UnsupportedRefraction(property->flags.any(Flag::kRefraction),
                              property->flags.any(Flag::kTempRefraction)))
    {
        if (selection)
        {
            ++selection->refraction;
        }
        return {};
    }
    auto* lighting = geometry->lightingShaderProp_cast();
    const bool isEffect = property->GetMaterialType() == RE::BSShaderMaterial::Type::kEffect;
    if (UnsupportedEffectFades(isEffect, property->flags.any(Flag::kFalloff),
                               property->flags.any(Flag::kSoftEffect)))
    {
        if (selection)
        {
            ++selection->effectFades;
        }
        return {};
    }
    if (!lighting && !isEffect)
    {
        return {};
    }
    auto* lightingMaterial =
        lighting ? static_cast<RE::BSLightingShaderMaterialBase*>(property->material) : nullptr;
    auto* effect = isEffect ? static_cast<RE::BSEffectShaderMaterial*>(property->material) : nullptr;
    auto* material = property->material;
    auto* diffuse = lightingMaterial ? lightingMaterial->diffuseTexture.get() : effect->sourceTexture.get();
    using MaterialFeature = RE::BSShaderMaterial::Feature;
    const auto feature = material->GetFeature();
    draw.materialFeature = static_cast<std::int32_t>(feature);
    draw.shaderFlags = property->flags.underlying();
    draw.diffuseRenderTarget = lightingMaterial ? lightingMaterial->diffuseRenderTargetSourceIndex : -1;
    if (selection && draw.diffuseRenderTarget >= 0)
    {
        ++selection->renderTargetMaterials;
    }
    const bool layeredLand =
        feature == MaterialFeature::kMultiTexLand || feature == MaterialFeature::kMultiTexLandLODBlend;
    if (lightingMaterial && layeredLand)
    {
        const auto& land = *static_cast<RE::BSLightingShaderMaterialLandscape*>(lightingMaterial);
        draw.landscapeLayers = std::make_shared<LandscapeSurface>(CaptureLandscapeLayers(
            land, [&](RE::NiSourceTexture* texture) { return TextureView(texture, draw, textures); }));
        const auto first =
            std::find_if(draw.landscapeLayers->diffuse.begin(), draw.landscapeLayers->diffuse.end(),
                         [](const auto& texture) { return texture != nullptr; });
        if (first != draw.landscapeLayers->diffuse.end())
        {
            draw.diffuse = *first;
        }
    }
    else
    {
        // The exterior shader samples the tile's own diffuse. Parent/noise/normal
        // slots have different domains and must never substitute for a missing tile.
        draw.diffuse = TextureView(diffuse, draw, textures);
    }
    if (!draw.diffuse)
    {
        if (selection)
        {
            ++selection->missingDiffuse;
        }
        return {};
    }
    if (lightingMaterial)
    {
        auto* normal = lightingMaterial->normalTexture.get();
        draw.normal = layeredLand ? ComPtr<ID3D11ShaderResourceView>{}
                                  : TextureView(normal, draw.normalLease, textures);
        if (draw.normal)
        {
            draw.normalOwner = RE::NiPointer<RE::NiSourceTexture>{normal};
        }
        using MaterialFeature = RE::BSShaderMaterial::Feature;
        const auto feature = lightingMaterial->GetFeature();
        if (feature == MaterialFeature::kGlowMap)
        {
            draw.apertureGlow = TextureView(
                static_cast<RE::BSLightingShaderMaterialGlowmap*>(lightingMaterial)->glowTexture.get(), draw,
                textures);
        }
        else if (feature == MaterialFeature::kEnvironmentMap)
        {
            draw.apertureEnvironmentMask = TextureView(
                static_cast<RE::BSLightingShaderMaterialEnvmap*>(lightingMaterial)->envMaskTexture.get(),
                draw, textures);
        }
        else if (feature == MaterialFeature::kMultilayerParallax)
        {
            draw.apertureEnvironmentMask =
                TextureView(static_cast<RE::BSLightingShaderMaterialMultiLayerParallax*>(lightingMaterial)
                                ->envMaskTexture.get(),
                            draw, textures);
        }
    }
    if (use == GeometryUse::InteriorGlass && lightingMaterial &&
        lightingMaterial->GetFeature() == RE::BSShaderMaterial::Feature::kEnvironmentMap)
    {
        draw.environment =
            TextureView(static_cast<RE::BSLightingShaderMaterialEnvmap*>(lightingMaterial)->envTexture.get(),
                        draw, textures, D3D11_SRV_DIMENSION_TEXTURECUBE);
    }
    draw.uvTransform = MaterialUVTransform(
        *material, RE::BSShaderManager::State::GetSingleton().textureTransformCurrentBuffer);
    if (!std::isfinite(draw.uvTransform.x) || !std::isfinite(draw.uvTransform.y) ||
        !std::isfinite(draw.uvTransform.z) || !std::isfinite(draw.uvTransform.w))
    {
        return {};
    }
    draw.clampMode = lightingMaterial ? std::clamp(lightingMaterial->textureClampMode, 0, 3)
                                      : (static_cast<unsigned>(effect->effectClampMode.get()) & 3);
    draw.surface.z =
        SafeFloat(lightingMaterial ? lightingMaterial->materialAlpha : effect->baseColor.alpha, 1, 0, 1);
    if (effect)
    {
        if (property->flags.any(Flag::kGrayscaleToPaletteColor, Flag::kGrayscaleToPaletteAlpha))
        {
            draw.palette = TextureView(effect->greyscaleTexture.get(), draw, textures);
        }
        draw.effect = {1, property->flags.any(Flag::kGrayscaleToPaletteColor) && draw.palette ? 1.f : 0.f,
                       property->flags.any(Flag::kGrayscaleToPaletteAlpha) && draw.palette ? 1.f : 0.f,
                       SafeFloat(effect->baseColorScale, 1, 0, 100)};
        draw.tint = {SafeFloat(effect->baseColor.red, 1, 0, 100),
                     SafeFloat(effect->baseColor.green, 1, 0, 100),
                     SafeFloat(effect->baseColor.blue, 1, 0, 100), 1};
        draw.animation = animation ? *animation : CaptureEffectAnimation(property);
        if (selection)
        {
            ++selection->effects;
        }
    }
    draw.alphaBlend = data.alphaProperty && data.alphaProperty->GetAlphaBlending();
    draw.decal = property->flags.any(Flag::kDecal, Flag::kDynamicDecal);
    if (draw.alphaBlend)
    {
        draw.sourceBlend = (data.alphaProperty->alphaFlags >> 1) & 15;
        draw.destinationBlend = (data.alphaProperty->alphaFlags >> 5) & 15;
    }
    if (data.alphaProperty && data.alphaProperty->GetAlphaTesting())
    {
        draw.surface = {data.alphaProperty->alphaThreshold / 255.0f,
                        static_cast<float>((data.alphaProperty->alphaFlags >> 10) & 7), draw.surface.z, 0};
    }
    draw.texture = effect ? NormalizeAssetPath(effect->sourceTexturePath.c_str()) : TextureName(geometry);
    draw.shape = geometry->name.empty() ? "" : Lowercase(geometry->name.c_str());
    const bool landLOD = property->flags.any(Flag::kLODLandscape) || feature == MaterialFeature::kLODLand ||
                         feature == MaterialFeature::kLODLandNoise;
    draw.landscape = landLOD || feature == MaterialFeature::kMultiTexLand ||
                     feature == MaterialFeature::kMultiTexLandLODBlend;
    if (landLOD)
    {
        const auto& range = RE::BSShaderManager::State::GetSingleton().loadedRange;
        draw.terrainLODRange = CaptureTerrainLODRange({range.red, range.green, range.blue, range.alpha});
    }
    draw.detail.x = property->flags.any(Flag::kModelSpaceNormals) || landLOD ? 1.f : 0.f;
    draw.detail.y = landLOD ? 1.f : 0.f;
    if (lightingMaterial && feature == MaterialFeature::kLODLandNoise)
    {
        draw.terrainNoise =
            TextureView(static_cast<RE::BSLightingShaderMaterialLODLandscape*>(lightingMaterial)
                            ->landscapeNoiseTexture.get(),
                        draw, textures);
        draw.detail.z = draw.terrainNoise ? 1.f : 0.f;
    }
    const bool objectLOD = property->flags.any(Flag::kLODObjects, Flag::kHDLODObjects) ||
                           feature == MaterialFeature::kLODObjectsHD;
    draw.distant = landLOD || objectLOD;
    draw.objectLODProxy = IsObjectLODProxy(objectLOD, draw.landscape, draw.texture);
    const bool wind = property->flags.any(Flag::kTreeAnim) || feature == MaterialFeature::kTreeAnim;
    draw.detail.w = IgnoreVertexOpacity(lighting != nullptr, wind, objectLOD || draw.landscape) ? 1.f : 0.f;
    if (lighting && property->flags.any(Flag::kProjectedUV) && feature != MaterialFeature::kHairTint &&
        feature != MaterialFeature::kMultiIndexTriShapeSnow)
    {
        CaptureProjectedMaterial(*lighting, draw, wind, textures);
    }
    draw.cullExteriorBackFaces = CullSceneryBackFaces(lighting != nullptr, wind, draw.surface.x >= 0,
                                                      property->flags.any(Flag::kTwoSided), draw.landscape);
    D3D11_SHADER_RESOURCE_VIEW_DESC textureView{};
    draw.diffuse->GetDesc(&textureView);
    draw.diffuseSRGB = textureView.Format == DXGI_FORMAT_BC1_UNORM_SRGB ||
                       textureView.Format == DXGI_FORMAT_BC2_UNORM_SRGB ||
                       textureView.Format == DXGI_FORMAT_BC3_UNORM_SRGB ||
                       textureView.Format == DXGI_FORMAT_BC7_UNORM_SRGB ||
                       textureView.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ||
                       textureView.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    return true;
}

// Preserve the visible submesh or LOD index ranges from the source draw.
bool CaptureIndexRanges(RE::BSGeometry* geometry, RE::BSTriShape* triangles, Draw& draw,
                        SelectionStats* selection)
{
    const auto type = geometry->GetType().get();
    if (UsesSegmentedIndices(type))
    {
        auto& segments = static_cast<RE::BSSubIndexTriShape*>(triangles)->GetSubIndexedTrishapeRuntimeData();
        if (!segments.segmentData || !segments.numSegments || segments.numSegments > 65536)
        {
            return {};
        }
        auto ranges =
            VisibleSegments(std::span<const RE::SegmentData>(segments.segmentData, segments.numSegments),
                            draw.count, segments.nonSegmented, segments.unk170);
        if (!ranges)
        {
            return {};
        }
        if (selection)
        {
            ++selection->segmented;
            selection->segmentCaches += !segments.unk170;
            selection->dirtySegments += segments.unk170;
            unsigned visible = 0;
            for (const auto& range : *ranges)
            {
                visible += range.count;
            }
            selection->hiddenTriangles += (draw.count - visible) / 3;
        }
        if (ranges->empty())
        {
            return {};
        }
        draw.ranges = std::move(*ranges);
    }
    else if (type == RE::BSGeometry::Type::kMeshLODTriShape)
    {
        auto& lod = static_cast<RE::BSMeshLODTriShape*>(triangles)->GetMeshLODTriShapeRuntimeData();
        const auto range = MeshLODRange(lod.lodTriangleCounts, geometry->GetLODMode(), draw.count);
        if (!range)
        {
            return {};
        }
        if (selection)
        {
            ++selection->meshLOD;
            selection->hiddenTriangles += (draw.count - range->count) / 3;
        }
        if (!range->count)
        {
            return {};
        }
        draw.ranges.push_back(*range);
    }
    else
    {
        draw.ranges.push_back({0, draw.count});
    }
    return true;
}
// Build an exact comparison key from the inputs consumed by rigid pane capture.
std::string PaneFingerprint(RE::BSGeometry& geometry, RE::FormID owner, const std::string& model,
                            std::vector<ComPtr<ID3D11ShaderResourceView>>& sourceViews)
{
    auto* triangles = geometry.AsTriShape();
    const auto& data = geometry.GetGeometryRuntimeData();
    auto* buffers = data.rendererData;
    auto* property = geometry.lightingShaderProp_cast();
    if (!triangles || !buffers || !buffers->vertexBuffer || !buffers->indexBuffer || data.skinInstance ||
        !property || !property->material || geometry.HasAnimation())
    {
        return {};
    }
    // Animated ancestors and shader controllers are recaptured rather than cached.
    unsigned depth = 0;
    for (auto* parent = geometry.parent; parent; parent = parent->parent)
    {
        if (++depth > 80 || parent->HasAnimation())
        {
            return {};
        }
    }
    if (property->GetControllers())
    {
        return {};
    }
    std::string key;
    const auto append = [&](const auto& value)
    { key.append(reinterpret_cast<const char*>(&value), sizeof(value)); };
    Draw layout;
    layout.vertices = reinterpret_cast<ID3D11Buffer*>(buffers->vertexBuffer);
    layout.indices = reinterpret_cast<ID3D11Buffer*>(buffers->indexBuffer);
    const auto& info = triangles->GetTrishapeRuntimeData();
    if (!CaptureVertexLayout(info.vertexCount, info.triangleCount * 3, buffers->vertexDesc, layout) ||
        !CaptureIndexRanges(&geometry, triangles, layout, nullptr))
    {
        return {};
    }
    append(owner);
    append(geometry.GetType().get());
    append(buffers->vertexBuffer);
    append(buffers->indexBuffer);
    append(layout.descriptor);
    append(layout.count);
    append(layout.ranges.size());
    for (const auto& range : layout.ranges)
    {
        append(range.first);
        append(range.count);
    }
    const auto world = ToMatrix(geometry.world);
    append(world);
    append(geometry.worldBound.center);
    append(geometry.worldBound.radius);
    append(property->flags.underlying());
    const auto& material = *static_cast<const RE::BSLightingShaderMaterialBase*>(property->material);
    const auto feature = material.GetFeature();
    append(feature);
    const auto uv = MaterialUVTransform(
        material, RE::BSShaderManager::State::GetSingleton().textureTransformCurrentBuffer);
    append(uv);
    append(material.textureClampMode);
    append(material.materialAlpha);
    append(data.alphaProperty ? data.alphaProperty->alphaFlags : 0);
    append(data.alphaProperty ? data.alphaProperty->alphaThreshold : 0);
    const auto texture = [&](RE::NiSourceTexture* source)
    {
        auto* view = source && source->rendererTexture
                         ? reinterpret_cast<ID3D11ShaderResourceView*>(source->rendererTexture->resourceView)
                         : nullptr;
        append(view);
        if (source && !source->name.empty())
        {
            key.append(source->name.c_str());
        }
        key.push_back('\0');
        if (view)
        {
            sourceViews.emplace_back(view);
        }
    };
    texture(material.diffuseTexture.get());
    texture(material.normalTexture.get());
    using Feature = RE::BSShaderMaterial::Feature;
    if (feature == Feature::kGlowMap)
    {
        texture(static_cast<const RE::BSLightingShaderMaterialGlowmap&>(material).glowTexture.get());
    }
    if (feature == Feature::kEnvironmentMap)
    {
        const auto& environment = static_cast<const RE::BSLightingShaderMaterialEnvmap&>(material);
        texture(environment.envMaskTexture.get());
        texture(environment.envTexture.get());
    }
    if (feature == Feature::kMultilayerParallax)
    {
        texture(static_cast<const RE::BSLightingShaderMaterialMultiLayerParallax&>(material)
                    .envMaskTexture.get());
    }
    key.append(model);
    key.push_back('\0');
    key.append(TextureName(&geometry));
    key.push_back('\0');
    key.append(geometry.name.empty() ? "" : geometry.name.c_str());
    return key;
}
} // namespace

// Freeze the engine's compact instance stream and expand tree billboards into ordinary rigid draws.
std::vector<Draw> CaptureDistantTrees(RE::BSGeometry& geometry, SelectionStats* selection,
                                      RetainedTextureCache* textures)
{
    std::vector<Draw> result;
    if (selection)
    {
        ++selection->treeCaptureStages[0];
    }
    auto* property = geometry.GetGeometryRuntimeData().shaderProperty.get();
    auto* buffers = geometry.GetGeometryRuntimeData().rendererData;
    auto* triangles = geometry.AsTriShape();
    if (!property || !netimmerse_cast<RE::BSDistantTreeShaderProperty*>(property) || !buffers || !triangles ||
        !buffers->vertexBuffer || !buffers->indexBuffer)
    {
        return result;
    }
    const auto& instances =
        static_cast<RE::BSMultiStreamInstanceTriShape&>(geometry).GetMultiStreamTrishapeRuntimeData();
    if (selection)
    {
        ++selection->treeCaptureStages[1];
    }
    const auto& mesh = triangles->GetTrishapeRuntimeData();
    Draw base;
    base.vertices = reinterpret_cast<ID3D11Buffer*>(buffers->vertexBuffer);
    base.indices = reinterpret_cast<ID3D11Buffer*>(buffers->indexBuffer);
    const unsigned triangleCount = instances.meshTriCount ? instances.meshTriCount : mesh.triangleCount;
    if (!CaptureVertexLayout(mesh.vertexCount, triangleCount * 3, buffers->vertexDesc, base))
    {
        return result;
    }
    if (selection)
    {
        ++selection->treeCaptureStages[2];
    }
    if (!CaptureMaterial(&geometry, base, GeometryUse::Exterior, selection, nullptr, nullptr, textures))
    {
        return result;
    }
    if (selection)
    {
        ++selection->treeCaptureStages[3];
    }
    base.ranges = {{0, base.count}};
    base.geometryType = static_cast<unsigned>(geometry.GetType().get());
    base.center = ToVector(geometry.worldBound.center);
    base.radius = geometry.worldBound.radius;
    const auto world = ToMatrix(geometry.world);
    auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
    if (!renderer)
    {
        return result;
    }
    struct RendererLock
    {
        RE::BSGraphics::Renderer& renderer;
        // Serialize readback with native immediate-context commands.
        explicit RendererLock(RE::BSGraphics::Renderer& renderer) : renderer(renderer)
        {
            renderer.Lock();
        }
        // Release the engine lock after success or a failed resource allocation.
        ~RendererLock()
        {
            renderer.Unlock();
        }
    } lock(*renderer);
    auto* context = reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context);
    if (!context)
    {
        return result;
    }
    ComPtr<ID3D11Device> device;
    context->GetDevice(&device);
    D3D11_BUFFER_DESC prototypeDescriptor{};
    base.vertices->GetDesc(&prototypeDescriptor);
    prototypeDescriptor.BindFlags = prototypeDescriptor.MiscFlags = prototypeDescriptor.StructureByteStride =
        0;
    prototypeDescriptor.Usage = D3D11_USAGE_STAGING;
    prototypeDescriptor.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> prototypeCopy;
    if (FAILED(device->CreateBuffer(&prototypeDescriptor, nullptr, &prototypeCopy)))
    {
        return result;
    }
    context->CopyResource(prototypeCopy.Get(), base.vertices.Get());
    D3D11_MAPPED_SUBRESOURCE prototypeData{};
    if (FAILED(context->Map(prototypeCopy.Get(), 0, D3D11_MAP_READ, 0, &prototypeData)))
    {
        return result;
    }
    const auto prototype = MeasureTreePrototype(
        {static_cast<const std::byte*>(prototypeData.pData), prototypeDescriptor.ByteWidth}, base.stride,
        base.vertexCount);
    context->Unmap(prototypeCopy.Get(), 0);
    if (!prototype)
    {
        return result;
    }
    for (const auto* group : instances.instanceGroups)
    {
        if (!group || !group->vertexBuffer || !group->vertexBuffer->buffer || !group->instanceCount ||
            group->instanceCount > 65536)
        {
            continue;
        }
        auto* source = reinterpret_cast<ID3D11Buffer*>(group->vertexBuffer->buffer);
        D3D11_BUFFER_DESC descriptor{};
        source->GetDesc(&descriptor);
        if (group->instanceCount > descriptor.ByteWidth / (8 * sizeof(std::uint16_t)))
        {
            continue;
        }
        descriptor.BindFlags = descriptor.MiscFlags = descriptor.StructureByteStride = 0;
        descriptor.Usage = D3D11_USAGE_STAGING;
        descriptor.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;
        if (FAILED(device->CreateBuffer(&descriptor, nullptr, &staging)))
        {
            continue;
        }
        context->CopyResource(staging.Get(), source);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
        {
            continue;
        }
        const auto* packed = static_cast<const std::uint16_t*>(mapped.pData);
        if (selection)
        {
            ++selection->treeCaptureStages[4];
        }
        for (unsigned index = 0; index < group->instanceCount; ++index)
        {
            if (const auto transform =
                    TreeInstanceTransform(std::span<const std::uint16_t, 8>{packed + index * 8, 8}))
            {
                auto draw = base;
                draw.world = world * *transform;
                draw.center = Transform(draw.world, prototype->center);
                const float scale =
                    std::max(std::sqrt(Distance2(TransformDirection(draw.world, {1, 0, 0}), {})),
                             std::sqrt(Distance2(TransformDirection(draw.world, {0, 0, 1}), {})));
                draw.radius = prototype->radius * scale;
                result.push_back(std::move(draw));
                if (selection)
                {
                    ++selection->treeCaptureStages[5];
                }
            }
        }
        context->Unmap(staging.Get(), 0);
    }
    return result;
}

// Share the staged effect sampler with exterior capture without retaining any live target in a draw.
IncrementalTask CaptureEffectAnimationIncrementally(std::vector<EffectCurve>& curves,
                                                    RE::NiPointer<RE::BSShaderProperty> property,
                                                    double animationOrigin)
{
    return SampleEffectAnimation(curves, std::move(property), animationOrigin);
}
// Adapt live engine geometry to the exact input identity consumed by the pane cache.
PaneCaptureInputs ReadPaneCaptureInputs(RE::BSGeometry* geometry, RE::FormID owner, const std::string& model)
{
    PaneCaptureInputs result;
    if (geometry)
    {
        result.fingerprint = PaneFingerprint(*geometry, owner, model, result.sourceViews);
        if (!result.fingerprint.empty())
        {
            result.geometry = RE::NiPointer<RE::BSGeometry>{geometry};
        }
    }
    return result;
}
// Capture a rigid triangle draw with optional exterior transform playback.
std::optional<Draw> CaptureGeometry(RE::BSGeometry* geometry, RE::FormID owner, GeometryUse use,
                                    SelectionStats* selection, MotionCapture* motion,
                                    const RE::TESWaterForm* waterType,
                                    const std::vector<EffectCurve>* animation, RetainedTextureCache* textures)
{
    profiling::Scope geometryTiming(profiling::Phase::GeometryCapture);
    using VertexAttribute = RE::BSGraphics::Vertex;
    auto& data = geometry->GetGeometryRuntimeData();
    auto* triangles = geometry->AsTriShape();
    auto* buffers = data.rendererData;
    if (!triangles || !buffers || !buffers->vertexBuffer || !buffers->indexBuffer || data.skinInstance)
    {
        return {};
    }
    // Dynamic and instanced formats require the game's animation/instancing pipeline.
    if (RequiresSeparateGeometryPipeline(geometry->GetType().get()))
    {
        const auto type = static_cast<unsigned>(geometry->GetType().get());
        if (selection && type < selection->unsupportedGeometry.size())
        {
            ++selection->unsupportedGeometry[type];
        }
        return {};
    }
    auto descriptor = buffers->vertexDesc;
    if (!descriptor.HasFlag(VertexAttribute::VF_VERTEX) || descriptor.HasFlag(VertexAttribute::VF_SKINNED) ||
        descriptor.HasFlag(VertexAttribute::VF_INSTANCEDATA))
    {
        return {};
    }
    Draw draw;
    draw.geometryType = static_cast<unsigned>(geometry->GetType().get());
    draw.vertices = reinterpret_cast<ID3D11Buffer*>(buffers->vertexBuffer);
    draw.indices = reinterpret_cast<ID3D11Buffer*>(buffers->indexBuffer);
    const auto& info = triangles->GetTrishapeRuntimeData();
    if (!CaptureVertexLayout(info.vertexCount, info.triangleCount * 3, descriptor, draw) ||
        !CaptureMaterial(geometry, draw, use, selection, waterType, animation, textures) ||
        !CaptureIndexRanges(geometry, triangles, draw, selection))
    {
        return {};
    }
    draw.world = ToMatrix(geometry->world);
    draw.center = ToVector(geometry->worldBound.center);
    draw.radius = geometry->worldBound.radius;
    ExpandTerrainLODBounds(draw.world, draw.terrainLODRange, draw.center, draw.radius);
    draw.owner = owner;
    if (use == GeometryUse::Exterior && selection && selection->captureProbes && DiagnoseScenery(draw))
    {
        if (auto* renderer = RE::BSGraphics::Renderer::GetSingleton())
        {
            renderer->Lock();
            auto* context = reinterpret_cast<ID3D11DeviceContext*>(renderer->GetRuntimeData().context);
            if (context)
            {
                CaptureSceneryProbe(*context, draw, selection->probeBytes);
            }
            renderer->Unlock();
        }
    }
    if (!draw.water && !(motion && motion->CaptureRigid(*geometry, draw)))
    {
        CaptureBillboards(geometry, draw);
    }
    profiling::Count(profiling::Phase::GeometryDrawsCaptured);
    return draw;
}

// Capture all supported skin partitions as a unit so missing data cannot remove individual limbs.
std::vector<Draw> CaptureSkinnedGeometry(RE::BSGeometry& geometry, RE::FormID owner, MotionCapture& motion,
                                         SelectionStats* selection, const std::vector<EffectCurve>* animation,
                                         RetainedTextureCache* textures)
{
    profiling::Scope skinTiming(profiling::Phase::SkinnedGeometry);
    const auto& data = geometry.GetGeometryRuntimeData();
    auto* skin = data.skinInstance.get();
    auto* partitions = skin ? skin->skinPartition.get() : nullptr;
    if (!partitions || !geometry.AsTriShape() || RequiresSeparateGeometryPipeline(geometry.GetType().get()) ||
        !partitions->numPartitions || partitions->numPartitions > 64 ||
        partitions->numPartitions > partitions->partitions.size())
    {
        return {};
    }
    const auto* dismember = netimmerse_cast<RE::BSDismemberSkinInstance*>(skin);
    const auto* visibility = dismember ? &dismember->GetRuntimeData() : nullptr;
    if (visibility && (!visibility->partitions ||
                       visibility->numPartitions != static_cast<std::int32_t>(partitions->numPartitions)))
    {
        return {};
    }
    Draw material;
    if (!CaptureMaterial(&geometry, material, GeometryUse::Exterior, selection, nullptr, animation,
                         textures) ||
        material.water)
    {
        return {};
    }
    material.world = ToMatrix(geometry.world);
    material.center = ToVector(geometry.worldBound.center);
    material.radius = geometry.worldBound.radius;
    material.owner = owner;
    std::vector<Draw> draws;
    draws.reserve(partitions->numPartitions);
    using Vertex = RE::BSGraphics::Vertex;
    for (unsigned index = 0; index < partitions->numPartitions; ++index)
    {
        if (visibility && !visibility->partitions[index].visible)
        {
            continue;
        }
        const auto& partition = partitions->partitions[index];
        auto* buffers = partition.buffData;
        if (!buffers || !buffers->vertexBuffer || !buffers->indexBuffer || !partition.bones ||
            partition.strips || !buffers->vertexDesc.HasFlag(Vertex::VF_VERTEX) ||
            !buffers->vertexDesc.HasFlag(Vertex::VF_SKINNED))
        {
            return {};
        }
        auto draw = material;
        draw.vertices = reinterpret_cast<ID3D11Buffer*>(buffers->vertexBuffer);
        draw.indices = reinterpret_cast<ID3D11Buffer*>(buffers->indexBuffer);
        draw.skinOffset = buffers->vertexDesc.GetAttributeOffset(Vertex::VA_SKINNING);
        if (!CaptureVertexLayout(partition.vertices, partition.triangles * 3, buffers->vertexDesc, draw) ||
            draw.skinOffset < 12 || draw.skinOffset + 12 > draw.stride ||
            !motion.CaptureSkin(*skin, {partition.bones, partition.numBones}, draw))
        {
            return {};
        }
        draw.ranges.push_back({0, draw.count});
        draws.push_back(std::move(draw));
    }
    const bool hasAnimation =
        std::any_of(draws.begin(), draws.end(),
                    [](const Draw& draw)
                    {
                        return std::any_of(draw.motion->nodes.begin(), draw.motion->nodes.end(),
                                           [](const MotionNode& node) { return node.track != nullptr; });
                    });
    if (!hasAnimation)
    {
        return {};
    }
    return draws;
}
} // namespace ws
