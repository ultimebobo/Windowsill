// Retain supported exterior and glass geometry, materials, and controller data.
#include "geometry/GeometryCapture.h"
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
// Retain a two-dimensional texture or cube through its existing shader view.
ComPtr<ID3D11ShaderResourceView> TextureView(RE::NiSourceTexture* texture,
                                             D3D11_SRV_DIMENSION dimension = D3D11_SRV_DIMENSION_TEXTURE2D)
{
    if (texture && texture->rendererTexture && texture->rendererTexture->resourceView)
    {
        return RetainTextureView(
            reinterpret_cast<ID3D11ShaderResourceView*>(texture->rendererTexture->resourceView), dimension);
    }
    return {};
}
// Retain both the shader view and its texture owner for the snapshot lifetime.
ComPtr<ID3D11ShaderResourceView> TextureView(RE::NiSourceTexture* texture, Draw& draw,
                                             D3D11_SRV_DIMENSION dimension = D3D11_SRV_DIMENSION_TEXTURE2D)
{
    auto view = TextureView(texture, dimension);
    if (view && std::none_of(draw.textureOwners.begin(), draw.textureOwners.end(),
                             [texture](const auto& owner) { return owner.get() == texture; }))
    {
        draw.textureOwners.emplace_back(texture);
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
std::vector<EffectCurve> CaptureEffectAnimation(RE::BSShaderProperty* property)
{
    std::vector<EffectCurve> curves;
    unsigned visited = 0;
    for (auto* controller = property->GetControllers(); controller && visited++ < 32;
         controller = controller->GetNext())
    {
        if (!controller->flags.any(RE::NiTimeController::Flag::kActive) ||
            controller->flags.any(RE::NiTimeController::Flag::kManagerControlled) ||
            std::strcmp(controller->GetRTTI()->GetName(), "BSEffectShaderPropertyFloatController") != 0)
        {
            continue;
        }
        auto* interpController = netimmerse_cast<RE::NiInterpController*>(controller);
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
        RE::NiPointer<RE::NiObject> copy{source->Clone()};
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
        for (unsigned i = 0; i <= 256; ++i)
        {
            float value{};
            if (!sampler->Update5(std::lerp(curve.begin, curve.end, i / 256.f), nullptr, value) ||
                !std::isfinite(value))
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
    return curves;
}

// Copy stable inputs from the outdoor water shader, including authored ripple textures.
bool CaptureWater(RE::BSShaderProperty& property, Draw& draw, const RE::TESWaterForm* type)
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
        water->normals[i] = TextureView(normals[i], draw);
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
        draw.environment =
            TextureView(source.staticReflectionTexture.get(), draw, D3D11_SRV_DIMENSION_TEXTURECUBE);
    }
    draw.distant = flags.any(Flag::kLODWater);
    draw.water = std::move(water);
    return true;
}

// Select the typed material adapter and copy textures and render state.
bool CaptureMaterial(RE::BSGeometry* geometry, Draw& draw, GeometryUse use, SelectionStats* selection,
                     const RE::TESWaterForm* waterType = nullptr)
{
    auto& data = geometry->GetGeometryRuntimeData();
    auto* property = data.shaderProperty.get();
    if (!property || !property->material)
    {
        return {};
    }
    if (property->GetMaterialType() == RE::BSShaderMaterial::Type::kWater)
    {
        return use == GeometryUse::Exterior &&
               property->material->GetType() == RE::BSShaderMaterial::Type::kWater &&
               CaptureWater(*property, draw, waterType);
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
    // Use typed diffuse slots. GetTextures also enumerates normal/noise maps,
    // which must never become a colored surface when a diffuse layer is absent.
    if (!diffuse && lightingMaterial)
    {
        const auto feature = lightingMaterial->GetFeature();
        using MaterialFeature = RE::BSShaderMaterial::Feature;
        if (feature == MaterialFeature::kMultiTexLand || feature == MaterialFeature::kMultiTexLandLODBlend)
        {
            auto* land = static_cast<RE::BSLightingShaderMaterialLandscape*>(lightingMaterial);
            for (const auto& texture : land->landscapeDiffuseTexture)
            {
                if (TextureView(texture.get()))
                {
                    diffuse = texture.get();
                    break;
                }
            }
        }
        else if (feature == MaterialFeature::kLODLandNoise)
        {
            diffuse = static_cast<RE::BSLightingShaderMaterialLODLandscape*>(lightingMaterial)
                          ->parentDiffuseTexture.get();
        }
    }
    if (!diffuse || !diffuse->rendererTexture || !diffuse->rendererTexture->resourceView)
    {
        return {};
    }
    draw.diffuse = TextureView(diffuse, draw);
    if (!draw.diffuse)
    {
        return {};
    }
    if (lightingMaterial)
    {
        draw.normal = TextureView(lightingMaterial->normalTexture.get());
        if (draw.normal)
        {
            draw.normalOwner = lightingMaterial->normalTexture;
        }
        using MaterialFeature = RE::BSShaderMaterial::Feature;
        const auto feature = lightingMaterial->GetFeature();
        if (feature == MaterialFeature::kGlowMap)
        {
            draw.apertureGlow = TextureView(
                static_cast<RE::BSLightingShaderMaterialGlowmap*>(lightingMaterial)->glowTexture.get(), draw);
        }
        else if (feature == MaterialFeature::kEnvironmentMap)
        {
            draw.apertureEnvironmentMask = TextureView(
                static_cast<RE::BSLightingShaderMaterialEnvmap*>(lightingMaterial)->envMaskTexture.get(),
                draw);
        }
        else if (feature == MaterialFeature::kMultilayerParallax)
        {
            draw.apertureEnvironmentMask =
                TextureView(static_cast<RE::BSLightingShaderMaterialMultiLayerParallax*>(lightingMaterial)
                                ->envMaskTexture.get(),
                            draw);
        }
    }
    if (use == GeometryUse::InteriorGlass && lightingMaterial &&
        lightingMaterial->GetFeature() == RE::BSShaderMaterial::Feature::kEnvironmentMap)
    {
        draw.environment =
            TextureView(static_cast<RE::BSLightingShaderMaterialEnvmap*>(lightingMaterial)->envTexture.get(),
                        draw, D3D11_SRV_DIMENSION_TEXTURECUBE);
    }
    draw.uvTransform = {material->texCoordScale[0].x, material->texCoordScale[0].y,
                        material->texCoordOffset[0].x, material->texCoordOffset[0].y};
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
            draw.palette = TextureView(effect->greyscaleTexture.get(), draw);
        }
        draw.effect = {1, property->flags.any(Flag::kGrayscaleToPaletteColor) && draw.palette ? 1.f : 0.f,
                       property->flags.any(Flag::kGrayscaleToPaletteAlpha) && draw.palette ? 1.f : 0.f,
                       SafeFloat(effect->baseColorScale, 1, 0, 100)};
        draw.tint = {SafeFloat(effect->baseColor.red, 1, 0, 100),
                     SafeFloat(effect->baseColor.green, 1, 0, 100),
                     SafeFloat(effect->baseColor.blue, 1, 0, 100), 1};
        draw.animation = CaptureEffectAnimation(property);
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
    using MaterialFeature = RE::BSShaderMaterial::Feature;
    const auto feature = material->GetFeature();
    const bool landLOD = property->flags.any(Flag::kLODLandscape) || feature == MaterialFeature::kLODLand ||
                         feature == MaterialFeature::kLODLandNoise;
    draw.landscape = landLOD || feature == MaterialFeature::kMultiTexLand ||
                     feature == MaterialFeature::kMultiTexLandLODBlend;
    draw.detail.x = property->flags.any(Flag::kModelSpaceNormals) || landLOD ? 1.f : 0.f;
    draw.detail.y = landLOD ? 1.f : 0.f;
    if (lightingMaterial && feature == MaterialFeature::kLODLandNoise)
    {
        draw.terrainNoise =
            TextureView(static_cast<RE::BSLightingShaderMaterialLODLandscape*>(lightingMaterial)
                            ->landscapeNoiseTexture.get(),
                        draw);
        draw.detail.z = draw.terrainNoise ? 1.f : 0.f;
    }
    const bool objectLOD = property->flags.any(Flag::kLODObjects, Flag::kHDLODObjects) ||
                           feature == MaterialFeature::kLODObjectsHD;
    draw.distant = landLOD || objectLOD;
    draw.objectLODProxy = IsObjectLODProxy(objectLOD, draw.landscape, draw.texture);
    const bool wind = property->flags.any(Flag::kTreeAnim) || feature == MaterialFeature::kTreeAnim;
    draw.detail.w = IgnoreVertexOpacity(lighting != nullptr, wind, objectLOD) ? 1.f : 0.f;
    draw.cullExteriorBackFaces =
        CullThinSurfaceBackFaces(lighting != nullptr, wind, draw.surface.x >= 0,
                                 property->flags.any(Flag::kTwoSided));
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

// Validate the vertex and index allocation against the captured mesh descriptor.
bool CaptureVertexLayout(unsigned vertices, unsigned indices, const RE::BSGraphics::VertexDesc& descriptor,
                         Draw& draw)
{
    using VertexAttribute = RE::BSGraphics::Vertex;
    std::memcpy(&draw.descriptor, &descriptor, sizeof(descriptor));
    draw.stride = static_cast<unsigned>((draw.descriptor & 15) * 4);
    draw.uvOffset = descriptor.GetAttributeOffset(VertexAttribute::VA_TEXCOORD0);
    draw.hasUV = descriptor.HasFlag(VertexAttribute::VF_UV);
    draw.hasColor = descriptor.HasFlag(VertexAttribute::VF_COLORS);
    draw.colorOffset = descriptor.GetAttributeOffset(VertexAttribute::VA_COLOR);
    draw.hasVertexNormal = descriptor.HasFlag(VertexAttribute::VF_NORMAL);
    draw.normalOffset = descriptor.GetAttributeOffset(VertexAttribute::VA_NORMAL);
    draw.surface.w = draw.hasVertexNormal ? 1.0f : 0.0f;
    // SSE's BSVertexDataSSE stores float3 positions even when the FO4 full-precision flag is absent.
    draw.fullPrecision = true;
    draw.count = indices;
    if (!draw.count || draw.stride < 12 || draw.stride > 256 ||
        (draw.hasUV && draw.uvOffset + 4 > draw.stride) ||
        (draw.hasColor && draw.colorOffset + 4 > draw.stride) ||
        (draw.hasVertexNormal && draw.normalOffset + 4 > draw.stride))
    {
        return {};
    }
    D3D11_BUFFER_DESC vertexBuffer{}, indexBuffer{};
    draw.vertices->GetDesc(&vertexBuffer);
    draw.indices->GetDesc(&indexBuffer);
    if (draw.count > indexBuffer.ByteWidth / 2 || vertices > vertexBuffer.ByteWidth / draw.stride)
    {
        return {};
    }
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
                            draw.count, segments.nonSegmented);
        if (!ranges)
        {
            return {};
        }
        if (selection)
        {
            ++selection->segmented;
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
} // namespace

// Capture a rigid triangle draw with optional exterior transform playback.
std::optional<Draw> CaptureGeometry(RE::BSGeometry* geometry, RE::FormID owner, GeometryUse use,
                                    SelectionStats* selection, MotionCapture* motion,
                                    const RE::TESWaterForm* waterType)
{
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
        return {};
    }
    auto descriptor = buffers->vertexDesc;
    if (!descriptor.HasFlag(VertexAttribute::VF_VERTEX) || descriptor.HasFlag(VertexAttribute::VF_SKINNED) ||
        descriptor.HasFlag(VertexAttribute::VF_INSTANCEDATA))
    {
        return {};
    }
    Draw draw;
    draw.vertices = reinterpret_cast<ID3D11Buffer*>(buffers->vertexBuffer);
    draw.indices = reinterpret_cast<ID3D11Buffer*>(buffers->indexBuffer);
    const auto& info = triangles->GetTrishapeRuntimeData();
    if (!CaptureVertexLayout(info.vertexCount, info.triangleCount * 3, descriptor, draw) ||
        !CaptureMaterial(geometry, draw, use, selection, waterType) ||
        !CaptureIndexRanges(geometry, triangles, draw, selection))
    {
        return {};
    }
    draw.world = ToMatrix(geometry->world);
    draw.center = ToVector(geometry->worldBound.center);
    draw.radius = geometry->worldBound.radius;
    draw.owner = owner;
    if (!draw.water && !(motion && motion->CaptureRigid(*geometry, draw)))
    {
        CaptureBillboards(geometry, draw);
    }
    return draw;
}

// Capture all supported skin partitions as a unit so missing data cannot remove individual limbs.
std::vector<Draw> CaptureSkinnedGeometry(RE::BSGeometry& geometry, RE::FormID owner, MotionCapture& motion,
                                         SelectionStats* selection)
{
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
    if (!CaptureMaterial(&geometry, material, GeometryUse::Exterior, selection) || material.water)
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
