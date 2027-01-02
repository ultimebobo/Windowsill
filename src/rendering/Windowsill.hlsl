// Define the shaders for exterior rendering, aperture masking, and glass composition.

cbuffer Params : register(b0)
{
    row_major float4x4 Model;
    row_major float4x4 ViewProjection;
    row_major float4x4 InverseViewProjection;
    row_major float4x4 SkyBasis;
    float4 Settings;
    float4 Viewport;
    float4 UVTransform;
    float4 Material;
    float4 Camera;
    float4 SkyUpper;
    float4 SkyLower;
    float4 FogColor;
    float4 FogParams;
    float4 Sunlight;
    float4 Ambient;
    float4 SunDirection;
    float4 Precipitation;
    float4 Glass;
    float4 Quality;
    float4 Reflection;
    float4 Surface;
    float4 CloudParams[4];
    float4 CloudColors[4];
    row_major float4x4 HostVolume;
    float4 HostClipping;
    float4 DirectionalAmbient[6];
    float4 ImageSpace;
    float4 ImageGrade;
    float4 ImageTint;
    float4 LightDirection;
    float4 SunDisk;
    float4 FogNear;
    float4 SkyMiddle;
    row_major float4x4 ShadowView;
    float4 Shadow;
    float4 Effect;
    float4 Tint;
    float4 Detail;
    row_major float4x4 PreviousShadowView;
    float ShadowBlend;
    float SceneOriginX;
    float2 ReservedSceneConstants;
    float4 ExteriorDepthParams;
    float4 ExteriorClipPlane;
    float4 DepthJitter;
    float4 ParticleShape;
    float4 ParticleMotion;
    float4 ParticleAtlas;
    float4 ParticleVolume;
    float4 ParticleVelocity;
    float4 ParticleCenter;
    float4 ApertureCenter;
    float4 ApertureRight;
    float4 WaterDeep;
    float4 WaterShallow;
    float4 WaterReflection;
    float4 WaterLighting;
    float4 WaterLayers[3];
    float4 StainedGlass;
    float4 LandscapeLayers;
    row_major float4x4 TerrainLODWorld;
    float4 TerrainLODRange;
    float4 ProjectedParameters;
    float4 ProjectedColor;
    float4 ProjectedTiling;
    float4 ProjectedFlags;
    int2 TerrainCoverageOrigin;
    uint TerrainCoverageActive;
    uint TerrainCoverageReserved;
    uint4 TerrainCoverageRows[8];
};

cbuffer SkinPalette : register(b1)
{
    row_major float4x4 Bones[80];
};

Texture2D<float4> Diffuse : register(t0);
Texture2D<float4> Exterior : register(t1);
Texture2D<float> GameDepth : register(t2);
Texture2D<float> ApertureMask : register(t3);
Texture2D<float4> NormalMap : register(t4);
TextureCube<float4> EnvironmentMap : register(t5);
Texture2D<float> ExteriorDepth : register(t6);
Texture2D<float4> EntryPlanes : register(t7);
Texture2D<float4> Cloud0 : register(t8);
Texture2D<float4> Cloud1 : register(t9);
Texture2D<float4> Cloud2 : register(t10);
Texture2D<float4> Cloud3 : register(t11);
Texture2D<float> SunShadow : register(t12);
Texture2D<float4> EffectPalette : register(t13);
Texture2D<float4> TerrainNoise : register(t14);
Texture2D<float> PreviousSunShadow : register(t15);
Texture2D<float4> WaterNormal0 : register(t16);
Texture2D<float4> WaterNormal1 : register(t17);
Texture2D<float4> WaterNormal2 : register(t18);
Texture2D<uint> StainedGlassMaterial : register(t19);
Texture2D<float4> LandscapeDiffuse[6] : register(t20);
Texture2D<float4> LandscapeNormal[6] : register(t26);
Texture2D<float4> ProjectedNoise : register(t32);
Texture2D<float4> ProjectedDiffuse : register(t33);
Texture2D<float4> ProjectedNormal : register(t34);
Texture2D<float4> ProjectedDetailNormal : register(t35);
SamplerState SurfaceSampler : register(s0);
SamplerState ScreenSampler : register(s1);
SamplerState SkySampler : register(s2);
SamplerState ApertureSampler : register(s3);
SamplerComparisonState ShadowSampler : register(s4);
SamplerState TerrainNoiseSampler : register(s5);
SamplerState TerrainLayerSampler : register(s6);
struct Input
{
    float4 pos : POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    float4 normal : NORMAL0;
    float4 landWeights1 : TEXCOORD2;
    float4 landWeights2 : TEXCOORD3;
};

struct Varying
{
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
    float3 world : TEXCOORD1;
    float3 normal : TEXCOORD2;
    float4 color : COLOR0;
    noperspective float gameDepth : TEXCOORD3;
    float facadeDistance : SV_ClipDistance;
    float4 landWeights1 : TEXCOORD4;
    float2 landWeights2 : TEXCOORD5;
};

// Convert authored sRGB colors to linear light.
float3 Linear(float3 c)
{
    c = max(c, 0);
    return lerp(c / 12.92, pow((c + 0.055) / 1.055, 2.4), step(0.04045, c));
}

// Convert linear light to authored sRGB colors.
float3 Encode(float3 c)
{
    c = max(c, 0);
    return lerp(c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055, step(0.0031308, c));
}

// Encode the composite for the target's color space.
float3 Display(float3 c)
{
    if (ExteriorDepthParams.w > 0)
    {
        // Leave highlight range intact for the game's exposure and tone mapping.
        return Quality.w > 0 ? max(c, 0) : Encode(c);
    }
    // Some weather and image-space presets expect a later exposure pass.
    // Reserve highlight range for their amplified values on the SDR target.
    if (ImageGrade.z > 1 || ImageSpace.x > 1 || ImageSpace.y > 0 ||
        ImageSpace.w > 1 || Settings.x > 1)
    {
        float3 encoded = Encode(c);
        float peak = max(encoded.r, max(encoded.g, encoded.b));
        const float knee = 0.75;
        if (peak > knee)
        {
            float over = peak - knee;
            encoded *= (knee + (1 - knee) * over / (1 - knee + over)) / peak;
        }
        return Quality.w > 0 ? Linear(encoded) : encoded;
    }
    return Quality.w > 0 ? max(c, 0) : Encode(c);
}

// Apply the outdoor weather and image-space grade.
float3 GradeExterior(float3 linearColor)
{
    float3 c = Encode(linearColor);
    float luminance = dot(c, float3(0.2126, 0.7152, 0.0722));
    // Skyrim's Reinhard coefficient, in authored space. White=1 is neutral.
    c *= (1 + luminance * ImageGrade.z) / (1 + luminance);
    luminance = dot(c, float3(0.2126, 0.7152, 0.0722));
    c = lerp(lerp(luminance.xxx, c, ImageSpace.z), luminance * ImageTint.rgb, ImageGrade.y) * ImageSpace.w;
    // A fixed outdoor pivot avoids adapting to the room or lifting black nights.
    c = pow(max(c, 0) / 0.18, max(ImageGrade.x, 0.01)) * 0.18;
    return Linear(c);
}

// Resolve the rendered depth region within a possibly larger texture.
uint2 ActiveDepthSize()
{
    uint width;
    uint height;
    GameDepth.GetDimensions(width, height);
    uint2 size = uint2(width - uint(SceneOriginX), height);
    if (all(DepthJitter.zw > 0))
    {
        size = min(size, uint2(DepthJitter.zw));
    }
    return size;
}

// Read a texel from the packed depth texture using eye-local sample coordinates.
float ReadEyeDepth(int2 pixel)
{
    return GameDepth.Load(int3(pixel + int2(int(SceneOriginX), 0), 0));
}

// Read room depth at the corresponding point in the rendered region.
float VisibleSurfaceDepth(float4 position)
{
    uint2 size = ActiveDepthSize();
    float2 eyePosition = position.xy - float2(SceneOriginX, 0);
    float2 uv = eyePosition * Viewport.xy + DepthJitter.xy;
    return ReadEyeDepth(min(uint2(saturate(uv) * size), size - 1));
}

// Keep projected-depth tolerance from admitting physically separate trim or neighboring panes.
float PaneDepthMatch(float2 position, float paneDepth, float roomDepth, float3 normal)
{
    if (abs(paneDepth - roomDepth) > Viewport.z)
    {
        return 0;
    }
    float2 clipXY = (position * Viewport.xy * 2 - 1) * float2(1, -1);
    float4 pane = mul(InverseViewProjection, float4(clipXY, paneDepth, 1));
    float4 room = mul(InverseViewProjection, float4(clipXY, roomDepth, 1));
    if (abs(pane.w) < 1e-8 || abs(room.w) < 1e-8)
    {
        return 0;
    }
    // A quarter game unit allows reconstruction/rasterization roundoff without
    // letting the allowance grow quadratically with camera distance. Measure
    // perpendicular to the actual triangle so oblique glass keeps the same cap.
    const float maximumPlaneSeparation = 0.25;
    float separation = abs(dot(normal, room.xyz / room.w - pane.xyz / pane.w));
    return separation <= maximumPlaneSeparation ? 1 : 0;
}

// Resolve how much of the pane is visible across nearby room-depth samples.
float PaneVisibility(float4 position, float2 slope, float3 normal, float2 offset)
{
    uint2 size = ActiveDepthSize();
    float2 uv = (position.xy + offset) * Viewport.xy + DepthJitter.xy;
    float2 location = uv * size - 0.5;
    int2 origin = int2(floor(location));
    float2 fraction = frac(location);
    float coverage = 0;
    // Filter visibility, never depth: interpolating a frame and a pane depth
    // invents a surface. Compare each texel against the pane plane separately,
    // then reconstruct fractional room-edge coverage at the stable fragment.
    [unroll]
    for (int y = 0; y < 2; ++y)
    {
        [unroll]
        for (int x = 0; x < 2; ++x)
        {
            int2 pixel = clamp(origin + int2(x, y), int2(0, 0), int2(size) - 1);
            float2 samplePosition = ((float2(pixel) + 0.5) / size - DepthJitter.xy) / Viewport.xy;
            float paneDepth = position.z + dot(slope, samplePosition - position.xy);
            float match = PaneDepthMatch(samplePosition, paneDepth, ReadEyeDepth(pixel), normal);
            float2 weight = lerp(1 - fraction, fraction, float2(x, y));
            coverage += match * weight.x * weight.y;
        }
    }
    return coverage;
}

// Check the outdoor quadrant against the detailed ground still in the snapshot.
bool HasRetainedTerrain(float2 outdoor)
{
    if (TerrainCoverageActive == 0)
    {
        return true;
    }
    int2 patch = int2(floor(outdoor / 2048.0)) - TerrainCoverageOrigin;
    if (any(patch < 0) || any(patch >= 32))
    {
        return false;
    }
    uint row = TerrainCoverageRows[patch.y / 4][patch.y % 4];
    return (row & (1u << patch.x)) != 0;
}

// Match the outdoor displacement where the retained detailed ground can cover it.
float3 TerrainLODPosition(float3 position)
{
    if (TerrainLODRange.z > 0 && TerrainLODRange.w > 0)
    {
        float3 outdoor = mul(TerrainLODWorld, float4(position, 1)).xyz;
        if (all(abs(outdoor.xy - TerrainLODRange.xy) < TerrainLODRange.zw) && HasRetainedTerrain(outdoor.xy))
        {
            position.z -= 230 + outdoor.z / 1e9;
        }
    }
    return position;
}

// Transform retained geometry and prepare its material interpolants.
Varying SurfaceVertex(Input input, float3 position, float3 normal)
{
    Varying o;
    position = TerrainLODPosition(position);
    float4 world = mul(Model, float4(position, 1));
    o.pos = mul(ViewProjection, world);
    o.world = world.xyz;
    o.gameDepth = o.pos.z / o.pos.w;
    o.facadeDistance = 0;
    if (ExteriorDepthParams.y > 0)
    {
        o.pos.z = ExteriorDepthParams.x;
        o.facadeDistance = dot(ExteriorClipPlane, world);
    }
    o.uv = (Viewport.w > 0 ? input.uv : float2(0.5, 0.5)) * UVTransform.xy + UVTransform.zw;
    o.color = Quality.y > 0 ? input.color : float4(1, 1, 1, 1);
    o.normal = Surface.w > 0 ? normalize(mul((float3x3)Model, normal)) : float3(0, 0, 0);
    o.landWeights1 = input.landWeights1;
    o.landWeights2 = input.landWeights2.xy;
    return o;
}

// Run the retained rigid geometry vertex path.
Varying VS(Input input)
{
    return SurfaceVertex(input, input.pos.xyz, input.normal.xyz * 2 - 1);
}

// Deform vertices with the currently sampled partition-local bone matrices.
Varying SkinnedVS(Input input, float4 weights : BLENDWEIGHT, uint4 indices : BLENDINDICES)
{
    float3 position = 0, normal = 0;
    const float3 vertexNormal = input.normal.xyz * 2 - 1;
    [unroll]
    for (uint i = 0; i < 4; ++i)
    {
        uint bone = min(indices[i], 79u);
        position += weights[i] * mul(Bones[bone], float4(input.pos.xyz, 1)).xyz;
        normal += weights[i] * mul((float3x3)Bones[bone], vertexNormal);
    }
    return SurfaceVertex(input, position, normal);
}

// Read a terrain blend weight without treating vertex colors as layer weights.
float LandscapeWeight(Varying input, uint index)
{
    if (((uint)LandscapeLayers.y & (1u << index)) == 0)
    {
        return 0;
    }
    return max(0, index < 4 ? input.landWeights1[index] : input.landWeights2[index - 4]);
}

// Blend all available authored terrain layers in their original slot order.
float4 LandscapeAlbedo(Varying input)
{
    float3 color = 0;
    float total = 0;
    [unroll] for (uint index = 0; index < 6; ++index)
    {
        float weight = LandscapeWeight(input, index);
        float3 sampled = LandscapeDiffuse[index].Sample(TerrainLayerSampler, input.uv).rgb;
        if (((uint)LandscapeLayers.z & (1u << index)) != 0)
        {
            sampled = Encode(sampled);
        }
        color += weight * sampled;
        total += weight;
    }
    float3 fallback = Diffuse.Sample(TerrainLayerSampler, input.uv).rgb;
    fallback = Material.w > 0 ? Encode(fallback) : fallback;
    return float4(total > 0.00001 ? color / max(total, 0.00001) : fallback, 1);
}

// Blend terrain normal directions with neutral normals for missing normal maps.
float2 LandscapeNormalXY(Varying input)
{
    float2 normal = 0;
    float total = 0;
    [unroll] for (uint index = 0; index < 6; ++index)
    {
        float weight = LandscapeWeight(input, index);
        float2 sampled = LandscapeNormal[index].Sample(TerrainLayerSampler, input.uv).rg * 2 - 1;
        normal += ((uint)LandscapeLayers.w & (1u << index)) != 0 ? weight * sampled : 0;
        total += weight;
    }
    return normal / max(total, 0.00001);
}

// Build the view-facing surface normal with optional normal mapping.
float3 SurfaceNormal(Varying input, float strength)
{
    float3 dx = ddx(input.world), dy = ddy(input.world);
    float3 n = Surface.w > 0 ? normalize(input.normal) : normalize(cross(dy, dx));
    float3 v = normalize(Camera.xyz - input.world);
    if (dot(n, v) < 0)
    {
        n = -n;
    }
    if ((Material.x > 0 || LandscapeLayers.x > 0) && strength > 0)
    {
        if (Detail.x > 0)
        {
            float3 sampled = NormalMap.Sample(SurfaceSampler, input.uv).rgb;
            if (Detail.y > 0)
            {
                sampled = sampled.xzy;
            }
            n = normalize(mul((float3x3)Model, sampled * 2 - 1));
            if (dot(n, v) < 0)
            {
                n = -n;
            }
            return n;
        }
        float2 ux = ddx(input.uv);
        float2 uy = ddy(input.uv);
        float3 t = cross(dy, n) * ux.x + cross(n, dx) * uy.x;
        float3 b = cross(dy, n) * ux.y + cross(n, dx) * uy.y;
        float invLength = rsqrt(max(max(dot(t, t), dot(b, b)), 1e-10));
        float2 xy = LandscapeLayers.x > 0 ? LandscapeNormalXY(input)
                                          : NormalMap.Sample(SurfaceSampler, input.uv).rg * 2 - 1;
        float3 mapped = normalize((t * xy.x + b * xy.y) * invLength + n * sqrt(saturate(1 - dot(xy, xy))));
        n = normalize(lerp(n, mapped, strength));
    }
    return n;
}

// Evaluate directional exterior ambient lighting for the surface normal.
float3 OutdoorAmbient(float3 normal)
{
    if (Shadow.w < 0.5)
    {
        return Ambient.rgb;
    }
    float3 n = normalize(mul((float3x3)SkyBasis, normal));
    float3 w = n * n;
    return DirectionalAmbient[n.x >= 0 ? 0 : 1].rgb * w.x + DirectionalAmbient[n.y >= 0 ? 2 : 3].rgb * w.y +
           DirectionalAmbient[n.z >= 0 ? 4 : 5].rgb * w.z;
}

// Filter a shadow map with receiver-plane depth correction.
float FilterSunShadow(Texture2D<float> map, float4x4 projection, float3 world, float facing)
{
    float4 p = mul(projection, float4(world, 1));
    float3 uvz = float3(p.xy * float2(0.5, -0.5) + 0.5, p.z);
    float3 normal = cross(ddx(world), ddy(world));
    normal *= rsqrt(max(dot(normal, normal), 1e-30));
    // Preserve illumination beyond the retained shadow volume.
    if (any(uvz < 0) || any(uvz > 1))
    {
        return 1;
    }
    float visibility = 0;
    float bias = Shadow.z * (1 + 2 * (1 - facing));
    // Solve the receiver plane in light space. A screen-space UV determinant
    // shrinks with resolution/distance and can cross a cutoff during camera
    // movement, abruptly disabling correction on otherwise unchanged walls.
    float3 axisU = projection[0].xyz * 0.5;
    float3 axisV = projection[1].xyz * -0.5;
    float lengthU = max(length(axisU), 1e-15);
    float lengthV = max(length(axisV), 1e-15);
    axisU /= lengthU;
    axisV /= lengthV;
    float determinant = dot(normal, cross(axisU, axisV));
    float2 slope = abs(determinant) > 1e-5 ? float2(dot(projection[2].xyz, cross(axisV, normal)) / lengthU,
                                                    dot(projection[2].xyz, cross(normal, axisU)) / lengthV) /
                                                 determinant
                                           : 0;
    bias += min(0.01, dot(abs(slope), float2(Shadow.y, Shadow.y)));
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float2 offset = float2(x, y) * Shadow.y;
            visibility +=
                map.SampleCmpLevelZero(ShadowSampler, uvz.xy + offset, uvz.z + dot(slope, offset) - bias);
        }
    }
    return visibility / 9;
}

// Blend visibility from the current and previous shadow maps.
float SunVisibility(float3 world, float facing)
{
    if (Shadow.x < 0.5)
    {
        return 1;
    }
    float current = FilterSunShadow(SunShadow, ShadowView, world, facing);
    if (ShadowBlend >= 1)
    {
        return current;
    }
    float previous = FilterSunShadow(PreviousSunShadow, PreviousShadowView, world, facing);
    return lerp(previous, current, ShadowBlend);
}

// Convert vertex alpha to opacity only for materials that use it that way.
float VertexOpacity(float vertexAlpha)
{
    return Detail.w > 0 ? 1 : vertexAlpha;
}

// Discard fragments that fail the material alpha test.
void AlphaTest(float alpha)
{
    if (Surface.x < 0)
    {
        return;
    }
    bool visible = true;
    switch ((int)Surface.y)
    {
    case 1:
        visible = alpha < Surface.x;
        break;
    case 2:
        visible = alpha == Surface.x;
        break;
    case 3:
        visible = alpha <= Surface.x;
        break;
    case 4:
        visible = alpha > Surface.x;
        break;
    case 5:
        visible = alpha != Surface.x;
        break;
    case 6:
        visible = alpha >= Surface.x;
        break;
    case 7:
        visible = false;
        break;
    }
    clip(visible ? 1 : -1);
}

// Apply proxy clipping and alpha testing to shadow casters.
void ShadowPS(Varying input)
{
    if (HostClipping.x > 0)
    {
        float3 host = abs(mul(HostVolume, float4(input.world, 1)).xyz);
        clip(max(host.x, max(host.y, host.z)) - 1);
    }
    AlphaTest(Diffuse.Sample(SurfaceSampler, input.uv).a * Surface.z * VertexOpacity(input.color.a));
}

// Project a point onto the horizontal and vertical axes of an estimated opening.
float2 AperturePosition(float3 world)
{
    float3 offset = world - ApertureCenter.xyz;
    return float2(dot(offset, ApertureRight.xyz), offset.z);
}

// Sample glass coverage at a material UV or at a point on an estimated opening.
float Aperture(float2 uv, float3 diffuse, float3 world)
{
    if (ApertureRight.w > 0)
    {
        return all(abs(AperturePosition(world)) <= float2(ApertureRight.w, ApertureCenter.w)) ? 1 : 0;
    }
    if (Material.z > 1.5)
    {
        return 1;
    }
    if (Material.z > 0.5)
    {
        return ApertureMask.SampleLevel(ApertureSampler, uv, 0);
    }
    return smoothstep(Glass.w, Glass.w + 0.12, dot(diffuse, float3(0.2126, 0.7152, 0.0722)));
}

// Reconstruct a smooth aperture contour when the mask is magnified.
float MagnifiedAperture(float2 uv, float2 maskSize)
{
    float2 texel = uv * maskSize - 0.5;
    float2 base = floor(texel);
    float2 fraction = texel - base;
    float2 inverse = 1 - fraction;
    // Pair the four cubic B-spline weights on each axis so bilinear filtering
    // reconstructs the soft contour with four fetches, including wrapped UVs.
    float2 lowerOuter = inverse * inverse * inverse / 6;
    float2 upperOuter = fraction * fraction * fraction / 6;
    float2 lowerWeight = lowerOuter + (4 + fraction * fraction * (3 * fraction - 6)) / 6;
    float2 upperWeight = 1 - lowerWeight;
    float2 lowerUV = (base + 0.5 - lowerOuter / lowerWeight) / maskSize;
    float2 upperUV = (base + 1.5 + upperOuter / upperWeight) / maskSize;
    float top = lerp(ApertureMask.SampleLevel(ApertureSampler, lowerUV, 0),
                     ApertureMask.SampleLevel(ApertureSampler, float2(upperUV.x, lowerUV.y), 0),
                     upperWeight.x);
    float bottom = lerp(ApertureMask.SampleLevel(ApertureSampler, float2(lowerUV.x, upperUV.y), 0),
                        ApertureMask.SampleLevel(ApertureSampler, upperUV, 0), upperWeight.x);
    // Remove faint filter tails so narrow trim and clear pane centers stay solid.
    const float tail = 3.0 / 32.0;
    float smoothCoverage = saturate((lerp(top, bottom, upperWeight.y) - tail) / (1 - 2 * tail));
    // Cubic averaging must not transmit through a resolved opaque lead texel
    // with glass on both sides. Broad boundaries retain their rounded contour.
    float2 texelSize = 1 / maskSize;
    float horizontal = min(ApertureMask.SampleLevel(ApertureSampler, uv - float2(texelSize.x, 0), 0),
                           ApertureMask.SampleLevel(ApertureSampler, uv + float2(texelSize.x, 0), 0));
    float vertical = min(ApertureMask.SampleLevel(ApertureSampler, uv - float2(0, texelSize.y), 0),
                         ApertureMask.SampleLevel(ApertureSampler, uv + float2(0, texelSize.y), 0));
    float localCoverage = ApertureMask.SampleLevel(ApertureSampler, uv, 0);
    return max(horizontal, vertical) > 0.5 ? min(smoothCoverage, localCoverage) : smoothCoverage;
}

// Filter aperture coverage at the projected display-pixel footprint.
float ApertureCoverage(float2 uv, float2 uvDx, float2 uvDy, float3 diffuse, float3 world)
{
    if (ApertureRight.w > 0)
    {
        float2 position = AperturePosition(world);
        float2 edge = float2(ApertureRight.w, ApertureCenter.w) - abs(position);
        float2 coverage = saturate(edge / max(fwidth(position), 0.0001) + 0.5);
        return coverage.x * coverage.y;
    }
    if (Material.z <= 0.5 || Material.z > 1.5)
    {
        return Aperture(uv, diffuse, world);
    }
    uint width, height;
    ApertureMask.GetDimensions(width, height);
    float2 maskSize = max(float2(width, height), 1);
    float footprint = max(length(uvDx * maskSize), length(uvDy * maskSize));
    float magnified = 0;
    if (footprint < 1)
    {
        magnified = MagnifiedAperture(uv, maskSize);
        if (footprint <= 0.5)
        {
            return magnified;
        }
    }
    // Sample the projected display pixel as the mask approaches native size
    // and beyond. Sampling mip zero keeps resolved panes and bars distinct.
    float2 first = (3 * uvDx + uvDy) * 0.125;
    float2 second = (uvDx - 3 * uvDy) * 0.125;
    float spatial = 0.25 * (ApertureMask.SampleLevel(ApertureSampler, uv + first, 0) +
                            ApertureMask.SampleLevel(ApertureSampler, uv - first, 0) +
                            ApertureMask.SampleLevel(ApertureSampler, uv + second, 0) +
                            ApertureMask.SampleLevel(ApertureSampler, uv - second, 0));
    return lerp(magnified, spatial, smoothstep(0.5, 1, footprint));
}

static const float apertureCutoff = 0.001;
// Mark the aperture for precipitation. Zero normal means no opening.
float4 EntryPS(Varying input) : SV_TARGET
{
    clip(ApertureRight.w > 0 ? 1 : Material.z - 0.5);
    clip(ApertureCoverage(input.uv, ddx(input.uv), ddy(input.uv), 0, input.world) - apertureCutoff);
    float3 n = normalize(cross(ddx(input.world), ddy(input.world)));
    return float4(n, -dot(n, input.world - Camera.xyz));
}

// Read the entry plane for a normalized screen coordinate.
float4 EntryAt(float2 uv)
{
    uint w;
    uint h;
    EntryPlanes.GetDimensions(w, h);
    if (any(uv < 0) || any(uv >= 1))
    {
        return 0;
    }
    return EntryPlanes.Load(int3(min(uint2(uv * float2(w, h)), uint2(w - 1, h - 1)), 0));
}

// Tile a projected material across all three exterior axes, independently of mesh UVs.
float4 ProjectedSample(Texture2D<float4> textureMap, float3 position, float3 weights, float frequency)
{
    float3 coordinates = position * frequency;
    return textureMap.Sample(TerrainLayerSampler, coordinates.yz) * weights.x +
           textureMap.Sample(TerrainLayerSampler, coordinates.xz) * weights.y +
           textureMap.Sample(TerrainLayerSampler, coordinates.xy) * weights.z;
}

// Combine the projected surface and detail normals before orienting a single projection plane.
float3 ProjectedPlaneNormal(float2 coordinates)
{
    float3 normal = ProjectedNormal.Sample(TerrainLayerSampler, coordinates * ProjectedTiling.x).xyz * 2 - 1;
    if (ProjectedFlags.w > 0)
    {
        float3 detail =
            ProjectedDetailNormal.Sample(TerrainLayerSampler, coordinates * ProjectedTiling.y).xyz * 2 - 1;
        normal = normalize(detail * float3(1, 1, normal.z) + float3(normal.xy, 0));
    }
    return normal;
}

// Blend the retained snow/coating material in outdoor coordinates before lighting the surface.
void ApplyProjectedSurface(Varying input, inout float3 authored, inout float3 normal)
{
    if (ProjectedParameters.y <= 0)
    {
        return;
    }
    float3 outdoorPosition = mul(SkyBasis, float4(input.world, 1)).xyz;
    float3 outdoorNormal = normalize(mul((float3x3)SkyBasis, normal));
    float3 weights = pow(abs(outdoorNormal), 4);
    weights /= max(dot(weights, 1), 1e-6);
    float noise = ProjectedSample(ProjectedNoise, outdoorPosition, weights, ProjectedParameters.z).r;
    float vertexAlpha = ProjectedFlags.x > 0 ? 1 : input.color.a;
    float coverage = outdoorNormal.z * vertexAlpha - ProjectedParameters.w - ProjectedParameters.x * noise;
    if (ProjectedFlags.y > 0)
    {
        coverage += (input.color.a - 0.5) * 2.5;
    }
    if (ProjectedTiling.z <= 0)
    {
        authored = coverage > 0 ? ProjectedColor.rgb : authored;
        return;
    }
    float weight = smoothstep(0, 1, 5 * (0.1 + coverage));
    float frequency = ProjectedParameters.z * ProjectedTiling.x;
    float3 coating = ProjectedSample(ProjectedDiffuse, outdoorPosition, weights, frequency).rgb;
    if (ProjectedTiling.w > 0)
    {
        coating = Encode(coating);
    }
    authored = lerp(authored, coating * ProjectedColor.rgb, weight);
    if (ProjectedFlags.z > 0)
    {
        float3 coordinates = outdoorPosition * ProjectedParameters.z;
        float3 planeX = ProjectedPlaneNormal(coordinates.yz);
        float3 planeY = ProjectedPlaneNormal(coordinates.xz);
        float3 planeZ = ProjectedPlaneNormal(coordinates.xy);
        // Orient each sampled normal before blending; averaging tangent normals first loses their axes.
        float3 perturbation = float3(0, planeX.xy) * weights.x + float3(planeY.x, 0, planeY.y) * weights.y +
                              float3(planeZ.xy, 0) * weights.z;
        perturbation -= outdoorNormal * dot(perturbation, outdoorNormal);
        float normalZ = dot(float3(planeX.z, planeY.z, planeZ.z), weights);
        float3 coatedNormal = normalize(outdoorNormal * max(normalZ, 0.01) + perturbation);
        float3 blended = normalize(lerp(outdoorNormal, coatedNormal, weight));
        // Model and TerrainLODWorld share local axes, so this maps back without a new portal constant.
        float3 localNormal = mul(blended, (float3x3)TerrainLODWorld);
        normal = normalize(mul((float3x3)Model, localNormal));
    }
}

// Shade retained scenery, with room depth reserved for standalone draws.
float4 ScenePS(Varying input) : SV_TARGET
{
    if (ExteriorDepthParams.z <= 0)
    {
        clip(input.gameDepth - VisibleSurfaceDepth(input.pos));
        if (HostClipping.x > 0)
        {
            float3 host = abs(mul(HostVolume, float4(input.world, 1)).xyz);
            clip(max(host.x, max(host.y, host.z)) - 1);
        }
    }
    float4 albedo = LandscapeLayers.x > 0 ? LandscapeAlbedo(input) : Diffuse.Sample(SurfaceSampler, input.uv);
    float opacity = albedo.a * Surface.z * VertexOpacity(input.color.a);
    AlphaTest(opacity);
    float alpha = saturate(opacity);
    if (Effect.x > 0)
    {
        float3 source = Material.w > 0 ? Encode(albedo.rgb) : albedo.rgb;
        float3 tint = Tint.rgb * input.color.rgb;
        float3 color = source * tint * Effect.w;
        if (Effect.z > 0)
        {
            alpha = EffectPalette.Sample(ScreenSampler, float2(albedo.a, Surface.z * input.color.a)).a;
        }
        if (Effect.y > 0)
        {
            color = EffectPalette.Sample(ScreenSampler, float2(source.g, tint.r)).rgb * Effect.w;
        }
        float distance = length(input.world - Camera.xyz) * Quality.z;
        float fog =
            min(FogParams.w, pow(saturate((distance - FogParams.x) / max(1, FogParams.y - FogParams.x)),
                                 max(0.01, FogParams.z)));
        return float4(Linear(lerp(color, FogColor.rgb, fog) * Settings.x), alpha);
    }
    float3 n = SurfaceNormal(input, 1);
    float3 authored = Material.w > 0 && LandscapeLayers.x <= 0 ? Encode(albedo.rgb) : albedo.rgb;
    ApplyProjectedSurface(input, authored, n);
    float facing = saturate(dot(n, normalize(LightDirection.xyz)));
    float3 light =
        OutdoorAmbient(n) + Sunlight.rgb * ImageSpace.x * facing * SunVisibility(input.world, facing);
    if (Detail.z > 0)
    {
        float snow = smoothstep(0, 1, saturate((dot(authored, float3(0.55, 0.55, 0.55)) - 0.4) / 0.6)) * 0.8;
        float noise = TerrainNoise.Sample(TerrainNoiseSampler, input.uv * 3).r;
        authored *= 0.37 + (noise + snow * (0.37 - noise)) / 1.2;
    }
    float3 color = authored * input.color.rgb * light;
    float distance = length(input.world - Camera.xyz) * Quality.z;
    float fog = min(FogParams.w, pow(saturate((distance - FogParams.x) / max(1, FogParams.y - FogParams.x)),
                                     max(0.01, FogParams.z)));
    // Opaque materials often use texture alpha as a material mask. Only the
    // transparent pass enables blending; its surfaces retain authored opacity.
    return float4(Linear(lerp(color, lerp(FogNear.rgb, FogColor.rgb, fog), fog) * Settings.x), alpha);
}

// Copy the current depth sample to a color target inside the window scissor.
float CopySceneryDepthPS(float4 position : SV_POSITION) : SV_TARGET
{
    return ExteriorDepth.Load(int3(int2(position.xy), 0));
}

// Give detailed surfaces precedence where their depth coincides with a coarse mesh.
float4 LODScenePS(Varying input) : SV_TARGET
{
    float detailed = ExteriorDepth.Load(int3(int2(input.pos.xy), 0));
    if (detailed > 0 && input.pos.z >= detailed)
    {
        float lodDistance = ExteriorDepthParams.x / input.pos.z;
        float separation = lodDistance * (input.pos.z - detailed) / detailed * Quality.z;
        // Use one exterior sample's footprint, capped in native world units
        // so genuinely closer scenery still occludes distant detail.
        float2 focalScale = float2(length(ViewProjection[0].xyz), length(ViewProjection[1].xyz));
        float2 footprint = (2 * lodDistance * Quality.z) * Viewport.xy / max(focalScale, 0.001);
        clip(separation - min(8, max(footprint.x, footprint.y)));
    }
    return ScenePS(input);
}

// Accumulate a complete tangent-space normal, leaving absent layers neutral.
float3 WaterRipple(Texture2D<float4> normalMap, float2 uv, float4 layer)
{
    if (layer.y <= 0)
    {
        return 0;
    }
    float2 location = uv * layer.x + layer.zw;
    float3 sample = normalMap.Sample(SurfaceSampler, location).rgb * 2 - 1;
    uint width, height, levels;
    normalMap.GetDimensions(0, width, height, levels);
    float2 dimensions = float2(width, height);
    float footprint = max(length(ddx(location) * dimensions), length(ddy(location) * dimensions));
    // Textures without a full mip chain must also become calm below the pixel footprint.
    float unresolved = max(0, log2(max(footprint, 1)) - (max(levels, 1u) - 1));
    sample.xy *= 1 - smoothstep(0, 2, unresolved);
    return float3(sample.xy, max(sample.z, 0)) * layer.y;
}

// Shade retained water using the terrain depth, outdoor light and authored normals.
float4 WaterPS(Varying input) : SV_TARGET
{
    float3 view = normalize(Camera.xyz - input.world);
    float3 dx = ddx(input.world), dy = ddy(input.world);
    float3 flat = normalize(cross(dy, dx));
    flat *= dot(flat, view) < 0 ? -1 : 1;
    float2 uv = WaterDeep.w > 0 ? input.uv : mul(SkyBasis, float4(input.world, 1)).xy / 4096;
    float3 ripple = float3(0, 0, 1) + WaterRipple(WaterNormal0, uv, WaterLayers[0]) +
                    WaterRipple(WaterNormal1, uv, WaterLayers[1]) +
                    WaterRipple(WaterNormal2, uv, WaterLayers[2]);
    float2 ux = ddx(uv), uy = ddy(uv);
    float3 tangent = cross(dy, flat) * ux.x + cross(flat, dx) * uy.x;
    float3 bitangent = cross(dy, flat) * ux.y + cross(flat, dx) * uy.y;
    // Remove UV stretching from the lighting frame, including steep and mirrored sheets.
    tangent *= rsqrt(max(dot(tangent, tangent), 1e-20));
    bitangent -= tangent * dot(tangent, bitangent);
    bitangent *= rsqrt(max(dot(bitangent, bitangent), 1e-20));
    float3 normal = normalize(flat * ripple.z + tangent * ripple.x + bitangent * ripple.y);
    // A ripple cannot turn the visible sheet into a back-facing mirror at grazing angles.
    normal = normalize(normal + view * max(0, -dot(normal, view)));
    float distance = length(input.world - Camera.xyz) * Quality.z;
    float terrainZ = ExteriorDepth.Load(int3(int2(input.pos.xy), 0));
    float thickness = (ExteriorDepthParams.x / max(terrainZ, 1e-9) -
                       ExteriorDepthParams.x / max(input.pos.z, 1e-9)) * Quality.z;
    float depth = smoothstep(0, max(WaterShallow.w, 1), max(thickness, 0));
    if (WaterLighting.w > 0)
    {
        depth = min(depth, input.color.a);
    }
    float3 light = max(OutdoorAmbient(float3(0, 0, 1)) + 0.25 * SkyLower.rgb, 0);
    float3 body = lerp(WaterShallow.rgb, WaterDeep.rgb, depth) * light;
    float3 reflected = reflect(-view, normal);
    float3 outdoorReflection = normalize(mul((float3x3)SkyBasis, reflected));
    float elevation = pow(saturate(outdoorReflection.z), 0.4);
    float3 sky = elevation < 0.5 ? lerp(SkyLower.rgb, SkyMiddle.rgb, elevation * 2)
                                : lerp(SkyMiddle.rgb, SkyUpper.rgb, elevation * 2 - 1);
    if (Material.y > 0)
    {
        sky = EnvironmentMap.Sample(SurfaceSampler, outdoorReflection).rgb;
    }
    sky *= lerp(float3(1, 1, 1), WaterReflection.rgb, 0.45);
    float fresnel = WaterLighting.x + (1 - WaterLighting.x) * pow(1 - saturate(dot(normal, view)), 5);
    float3 color = lerp(body, sky, fresnel * WaterReflection.w);
    float3 sun = normalize(LightDirection.xyz);
    float facing = saturate(dot(normal, sun));
    // Broaden unresolved highlights and preserve their energy to prevent temporal sparkle.
    float variance = dot(ddx(normal), ddx(normal)) + dot(ddy(normal), ddy(normal));
    float power = WaterLighting.y / (1 + WaterLighting.y * variance);
    float highlight = pow(saturate(dot(reflected, sun)), power) *
                      (power + 1) / (WaterLighting.y + 1);
    color += Sunlight.rgb * ImageSpace.x * highlight * facing * WaterLighting.z *
             SunVisibility(input.world, facing);
    float fog = min(FogParams.w, pow(saturate((distance - FogParams.x) / max(1, FogParams.y - FogParams.x)),
                                     max(0.01, FogParams.z)));
    return float4(Linear(lerp(color, lerp(FogNear.rgb, FogColor.rgb, fog), fog) * Settings.x), 1);
}

// Generate a full-screen triangle for the exterior sky pass.
float4 SkyVS(uint id : SV_VertexID) : SV_POSITION
{
    // Zero is the far plane of the private reversed-depth target.
    return float4(float2((id << 1) & 2, id & 2) * float2(2, -2) + float2(-1, 1), 0, 1);
}

// Derive a repeatable pseudorandom value from a two-dimensional seed.
float Hash(float2 p)
{
    return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

// Blend a tinted cloud sample over the sky.
float3 Cloud(float3 sky, float4 tex, float4 params, float4 color, float horizon)
{
    return lerp(sky, color.rgb * (params.w > 1.5 ? Encode(tex.rgb) : tex.rgb),
                saturate(tex.a * params.x * horizon));
}

// Render exterior sky gradients, the sun, and retained cloud layers.
[earlydepthstencil]
float4 SkyPS(float4 position : SV_POSITION) : SV_TARGET
{
    float2 uv = position.xy * Viewport.xy;
    float4 farPoint = mul(InverseViewProjection, float4(uv * float2(2, -2) + float2(-1, 1), 0.9999, 1));
    float3 dir = normalize(farPoint.xyz / farPoint.w - Camera.xyz);
    float3 outdoorDir = normalize(mul(SkyBasis, float4(dir, 0)).xyz);
    float elevation = pow(saturate(dir.z), 0.4);
    float3 color = elevation < 0.5 ? lerp(SkyLower.rgb, SkyMiddle.rgb, elevation * 2)
                                   : lerp(SkyMiddle.rgb, SkyUpper.rgb, elevation * 2 - 1);
    float sun = pow(saturate(dot(dir, normalize(SunDirection.xyz))), 2200) * (SunDirection.z > 0 ? 1 : 0);
    color += SunDisk.rgb * sun * 2;
    float2 starUV = float2(atan2(outdoorDir.y, outdoorDir.x), asin(outdoorDir.z)) * float2(240, 180);
    float star = step(0.997, Hash(floor(starUV))) * pow(saturate(1 - length(frac(starUV) - 0.5) * 2), 6);
    color += star * Precipitation.w * (1 - Precipitation.z) * 0.5;
    float2 cloudUV = outdoorDir.xy / max(0.15, abs(outdoorDir.z)) * 0.25;
    float horizon = smoothstep(-0.05, 0.15, dir.z);
    if (CloudParams[0].w > 0)
    {
        color = Cloud(color, Cloud0.Sample(SkySampler, cloudUV + Camera.w * CloudParams[0].yz),
                      CloudParams[0], CloudColors[0], horizon);
    }
    if (CloudParams[1].w > 0)
    {
        color = Cloud(color, Cloud1.Sample(SkySampler, cloudUV + Camera.w * CloudParams[1].yz),
                      CloudParams[1], CloudColors[1], horizon);
    }
    if (CloudParams[2].w > 0)
    {
        color = Cloud(color, Cloud2.Sample(SkySampler, cloudUV + Camera.w * CloudParams[2].yz),
                      CloudParams[2], CloudColors[2], horizon);
    }
    if (CloudParams[3].w > 0)
    {
        color = Cloud(color, Cloud3.Sample(SkySampler, cloudUV + Camera.w * CloudParams[3].yz),
                      CloudParams[3], CloudColors[3], horizon);
    }
    return float4(Linear((color + ImageSpace.y) * Settings.x), 1);
}

// Place camera-facing weather sprites in the window volume.
Varying ParticleVS(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    Varying o = (Varying)0;
    float seed = instance + ParticleVolume.w;
    float3 random = float3(Hash(float2(seed, 1)), Hash(float2(seed, 2)), Hash(float2(seed, 3)));
    float box = max(1, ParticleVolume.x);
    float3 volumeCenter = mul(SkyBasis, float4(ParticleCenter.xyz, 1)).xyz;
    float3 p = volumeCenter + (frac(random + (ParticleMotion.xyz - volumeCenter) / box) - 0.5) * box;
    float angle = ParticleMotion.w + random.z * ParticleAtlas.w;
    if (ParticleShape.w > 0)
    {
        float sway = lerp(ParticleVolume.y, ParticleVolume.z, random.x);
        p.xy += float2(sin(angle + random.y * 6.2831853), cos(angle + random.x * 6.2831853)) * sway;
    }
    float3 center = mul(Model, float4(p, 1)).xyz;
    float4 c = mul(InverseViewProjection, float4(0, 0, 0.5, 1));
    float4 r = mul(InverseViewProjection, float4(1, 0, 0.5, 1));
    float4 u = mul(InverseViewProjection, float4(0, 1, 0.5, 1));
    float3 right = normalize(r.xyz / r.w - c.xyz / c.w);
    float3 up = normalize(u.xyz / u.w - c.xyz / c.w);
    float scale = length(mul(Model, float4(1, 0, 0, 0)).xyz);
    float2 halfSize = ParticleShape.xy;
    if (ParticleShape.w > 0)
    {
        float3 rotated = right * cos(angle) + up * sin(angle);
        up = up * cos(angle) - right * sin(angle);
        right = rotated;
    }
    else
    {
        float3 velocity = mul(Model, float4(ParticleVelocity.xyz, 0)).xyz;
        float2 projected = float2(dot(velocity, right), dot(velocity, up));
        float speed = length(projected);
        if (speed > 0.001)
        {
            float2 axis = projected / speed;
            float3 along = right * axis.x + up * axis.y;
            right = right * axis.y - up * axis.x;
            up = along;
        }
        halfSize.y += speed / (120 * max(scale, 0.001));
    }
    const float2 corners[6] = {float2(-1, -1), float2(-1, 1), float2(1, 1),
                               float2(-1, -1), float2(1, 1),  float2(1, -1)};
    float2 corner = corners[vertex];
    o.world = center + (right * corner.x * halfSize.x + up * corner.y * halfSize.y) * scale;
    float4 world = float4(o.world, 1);
    o.pos = mul(ViewProjection, world);
    o.gameDepth = o.pos.z / o.pos.w;
    if (ExteriorDepthParams.y > 0)
    {
        o.pos.z = ExteriorDepthParams.x;
        o.facadeDistance = dot(ExteriorClipPlane, world);
    }
    float2 tile = floor(float2(random.x, random.y) * ParticleAtlas.xy);
    o.uv = (tile + (corner * float2(0.5, -0.5) + 0.5)) / ParticleAtlas.xy;
    // Fade the window-centered volume boundary rather than popping its particles.
    float edge =
        max(abs(p.x - volumeCenter.x), max(abs(p.y - volumeCenter.y), abs(p.z - volumeCenter.z))) / box;
    o.color = float4(1, 1, 1, ParticleShape.z * (1 - smoothstep(0.4, 0.5, edge)));
    return o;
}

// Shade weather particles beyond the pane with exterior light and fog.
float4 ParticlePS(Varying input) : SV_TARGET
{
    float4 plane = EntryAt(input.pos.xy * Viewport.xy);
    clip(dot(plane.xyz, plane.xyz) - 0.9);
    float4 sprite = Diffuse.Sample(SurfaceSampler, input.uv);
    float alpha = saturate(sprite.a * input.color.a);
    clip(alpha - 0.001);
    float3 source = ParticleAtlas.z > 0 ? Encode(sprite.rgb) : sprite.rgb;
    float3 light = Ambient.rgb + Sunlight.rgb * ImageSpace.x;
    float distance = length(input.world - Camera.xyz) * Quality.z;
    float fog = min(FogParams.w, pow(saturate((distance - FogParams.x) / max(1, FogParams.y - FogParams.x)),
                                     max(0.01, FogParams.z)));
    return float4(Linear(lerp(source * light, FogColor.rgb, fog) * Settings.x), alpha);
}

// Composite the exterior view through the visible glass.
float4 GlassPS(Varying input) : SV_TARGET
{
    input.pos.x -= SceneOriginX;
    float2 uv = input.pos.xy * Viewport.xy;
    float2 uvDx = ddx(input.uv);
    float2 uvDy = ddy(input.uv);
    float3 worldDx = ddx(input.world);
    float3 worldDy = ddy(input.world);
    float3 paneNormal = normalize(cross(worldDx, worldDy));
    float2 depthSlope = float2(ddx(input.pos.z), ddy(input.pos.z));
    float visibility = PaneVisibility(input.pos, depthSlope, paneNormal, 0);
    clip(visibility - 0.001);
    float4 diffuse = Diffuse.Sample(SurfaceSampler, input.uv);
    float coverage = ApertureCoverage(input.uv, uvDx, uvDy, diffuse.rgb, input.world);
    float aperture = coverage * visibility;
    clip(aperture - apertureCutoff);
    // Count surviving samples without blending stale scenery into the room.
    if (StainedGlass.z > 0)
    {
        return 0;
    }
    if (Quality.x == 1)
    {
        return float4(float3(0, aperture, 0), aperture);
    }
    if (Quality.x == 2)
    {
        return float4(frac(input.uv), 0, aperture);
    }
    float3 v = normalize(Camera.xyz - input.world);
    float3 n = SurfaceNormal(input, Glass.z);
    float3 view = Exterior.SampleLevel(ScreenSampler, uv, 0).rgb;
    if (Quality.x == 3)
    {
        return float4(Display(GradeExterior(view)), aperture);
    }
    float2 warped = uv + n.xy * Settings.w * Viewport.xy;
    float2 warpOffset = (warped - uv) / Viewport.xy;
    float2 paneUV = input.uv + uvDx * warpOffset.x + uvDy * warpOffset.y;
    float3 paneWorld = input.world + worldDx * warpOffset.x + worldDy * warpOffset.y;
    // Fade refraction into the unwarped view as the glass meets the trim.
    float distortion = smoothstep(0.5, 1, min(coverage, Aperture(paneUV, diffuse.rgb, paneWorld)));
    if (distortion > 0 && PaneVisibility(input.pos, depthSlope, paneNormal, warpOffset) > 0.99)
    {
        view = lerp(view, Exterior.SampleLevel(ScreenSampler, saturate(warped), 0).rgb, distortion);
    }
    view = GradeExterior(view);
    // Preserve the original glass's hue and local surface variation. Normalize
    // away its baked brightness so dark/frosted textures still transmit scenery.
    // Texture alpha is a material mask, not the opacity of this replacement.
    float3 authored = saturate(Material.w > 0 ? Encode(diffuse.rgb) : diffuse.rgb);
    float peak = max(authored.r, max(authored.g, authored.b));
    float3 pigment = peak > 0.001 ? authored / peak : float3(1, 1, 1);
    float3 transmission = Linear(pigment) * lerp(0.75, 1, peak);
    view *= lerp(float3(1, 1, 1), transmission, Settings.y) * Glass.x;
    float fresnel = 0.04 + 0.96 * pow(1 - saturate(dot(n, v)), 5);
    float3 reflected = Reflection.rgb;
    if (Material.y > 0)
    {
        uint cw;
        uint ch;
        uint levels;
        EnvironmentMap.GetDimensions(0, cw, ch, levels);
        reflected = Linear(
            EnvironmentMap.SampleLevel(SurfaceSampler, reflect(-v, n), Glass.y * max(0, (int)levels - 1))
                .rgb);
    }
    float3 color = lerp(view, reflected, saturate(fresnel * Settings.z));
    // The destination already contains the game's fully shaded glass: diffuse
    // detail, glow, material/replacer effects and room lighting. Retain that
    // surface instead of replacing it with a tinted hole. Keep aperture coverage
    // independent so entry/depth masks and diagnostic views stay unchanged.
    float opacity = StainedGlassMaterial.Load(int3(0, 0, 0)) != 0 ? StainedGlass.x : Reflection.w;
    return float4(Display(color), aperture * (1 - saturate(opacity)) * StainedGlass.y);
}
