// Define the shaders for exterior rendering, aperture masking, and glass composition.
#pragma once
namespace ws
{
inline constexpr const char* shaderSource = R"HLSL(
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
    float4 ShadowTransition;
    float4 ExteriorDepthParams;
    float4 DepthJitter;
    float4 ParticleShape;
    float4 ParticleMotion;
    float4 ParticleAtlas;
    float4 ParticleVolume;
    float4 ParticleVelocity;
    float4 ParticleCenter;
    row_major float4x4 RevealView;
    float4 RevealPlane;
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
Texture2D<float> RevealMask : register(t16);
SamplerState SurfaceSampler : register(s0);
SamplerState ScreenSampler : register(s1);
SamplerState SkySampler : register(s2);
SamplerState ApertureSampler : register(s3);
SamplerComparisonState ShadowSampler : register(s4);
struct Input
{
    float4 pos : POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    float4 normal : NORMAL0;
};

struct Varying
{
    float4 pos : SV_POSITION;
    float2 uv : TEXCOORD0;
    float3 world : TEXCOORD1;
    float3 normal : TEXCOORD2;
    float4 color : COLOR0;
    noperspective float gameDepth : TEXCOORD3;
};

float3 Linear(float3 c)
{
    c = max(c, 0);
    return lerp(c / 12.92, pow((c + 0.055) / 1.055, 2.4), step(0.04045, c));
}

float3 Encode(float3 c)
{
    c = max(c, 0);
    return lerp(c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055, step(0.0031308, c));
}

float3 Display(float3 c)
{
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

float VisibleSurfaceDepth(float4 position)
{
    uint dw;
    uint dh;
    GameDepth.GetDimensions(dw, dh);
    float2 uv = position.xy * Viewport.xy + DepthJitter.xy;
    return GameDepth.Load(int3(min(uint2(saturate(uv) * float2(dw, dh)), uint2(dw - 1, dh - 1)), 0));
}

float PaneVisibility(float4 position, float2 slope, float2 offset)
{
    uint dw;
    uint dh;
    GameDepth.GetDimensions(dw, dh);
    float2 uv = (position.xy + offset) * Viewport.xy + DepthJitter.xy;
    float2 location = uv * float2(dw, dh) - 0.5;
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
            int2 pixel = clamp(origin + int2(x, y), int2(0, 0), int2(dw - 1, dh - 1));
            float2 samplePosition = ((float2(pixel) + 0.5) / float2(dw, dh) - DepthJitter.xy) / Viewport.xy;
            float paneDepth = position.z + dot(slope, samplePosition - position.xy);
            float match = abs(paneDepth - GameDepth.Load(int3(pixel, 0))) <= Viewport.z ? 1 : 0;
            float2 weight = lerp(1 - fraction, fraction, float2(x, y));
            coverage += match * weight.x * weight.y;
        }
    }
    return coverage;
}

Varying VS(Input input)
{
    Varying o;
    float4 world = mul(Model, float4(input.pos.xyz, 1));
    o.pos = mul(ViewProjection, world);
    o.world = world.xyz;
    o.gameDepth = o.pos.z / o.pos.w;
    if (ExteriorDepthParams.y > 0)
    {
        o.pos.z = ExteriorDepthParams.x;
    }
    o.uv = (Viewport.w > 0 ? input.uv : float2(0.5, 0.5)) * UVTransform.xy + UVTransform.zw;
    o.color = Quality.y > 0 ? input.color : float4(1, 1, 1, 1);
    o.normal = Surface.w > 0 ? normalize(mul((float3x3)Model, input.normal.xyz * 2 - 1)) : float3(0, 0, 0);
    return o;
}

float3 SurfaceNormal(Varying input, float strength)
{
    float3 dx = ddx(input.world), dy = ddy(input.world);
    float3 n = Surface.w > 0 ? normalize(input.normal) : normalize(cross(dy, dx));
    float3 v = normalize(Camera.xyz - input.world);
    if (dot(n, v) < 0)
    {
        n = -n;
    }
    if (Material.x > 0 && strength > 0)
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
        float2 xy = NormalMap.Sample(SurfaceSampler, input.uv).rg * 2 - 1;
        float3 mapped = normalize((t * xy.x + b * xy.y) * invLength + n * sqrt(saturate(1 - dot(xy, xy))));
        n = normalize(lerp(n, mapped, strength));
    }
    return n;
}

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

float SunVisibility(float3 world, float facing)
{
    if (Shadow.x < 0.5)
    {
        return 1;
    }
    float current = FilterSunShadow(SunShadow, ShadowView, world, facing);
    if (ShadowTransition.x >= 1)
    {
        return current;
    }
    float previous = FilterSunShadow(PreviousSunShadow, PreviousShadowView, world, facing);
    return lerp(previous, current, ShadowTransition.x);
}

void AlphaTest(float4 albedo, float vertexAlpha)
{
    if (Surface.x < 0)
    {
        return;
    }
    float alpha = albedo.a * Surface.z * vertexAlpha;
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

void ShadowPS(Varying input)
{
    if (HostClipping.x > 0)
    {
        float3 host = abs(mul(HostVolume, float4(input.world, 1)).xyz);
        clip(max(host.x, max(host.y, host.z)) - 1);
    }
    AlphaTest(Diffuse.Sample(SurfaceSampler, input.uv), input.color.a);
}

float Aperture(float2 uv, float3 diffuse)
{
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
    return saturate((lerp(top, bottom, upperWeight.y) - tail) / (1 - 2 * tail));
}

float ApertureCoverage(float2 uv, float2 uvDx, float2 uvDy, float3 diffuse)
{
    if (Material.z <= 0.5 || Material.z > 1.5)
    {
        return Aperture(uv, diffuse);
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
// Geometric openings are independent of room occlusion. Only final composition
// tests room visibility; a frame-edge depth sample must not close a shell reveal.
// Zero normal means no opening.
float4 EntryPS(Varying input) : SV_TARGET
{
    clip(Material.z - 0.5); // Never use the legacy brightness mask for geometry removal.
    // Clear backing behind the entire feather, including partially covered pixels.
    clip(ApertureCoverage(input.uv, ddx(input.uv), ddy(input.uv), 0) - apertureCutoff);
    if (ExteriorDepthParams.w > 0)
    {
        return 1; // fixed pane-space coverage, stored in the R8 reveal atlas
    }
    float3 n = normalize(cross(ddx(input.world), ddy(input.world)));
    return float4(n, -dot(n, input.world - Camera.xyz));
}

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
)HLSL"
R"HLSL(
bool InWindowReveal(Varying input)
{
    float4 plane = RevealPlane;
    if (dot(plane.xyz, plane.xyz) < 0.9)
    {
        return false;
    }
    float distance = dot(plane.xyz, input.world) + plane.w;
    if (abs(distance) * Quality.z > HostClipping.z)
    {
        return false;
    }
    // Orthogonal extrusion, rather than a camera-ray cut: a floor below the
    // opening projects below the glass and survives even when looking down.
    float3 projected = input.world - plane.xyz * distance;
    float4 clipPoint = mul(RevealView, float4(projected, 1));
    float2 uv = clipPoint.xy / clipPoint.w * float2(0.5, -0.5) + 0.5;
    if (any(uv < 0) || any(uv >= 1))
    {
        return false;
    }
    uint w, h;
    RevealMask.GetDimensions(w, h);
    return RevealMask.Load(int3(min(uint2(uv * float2(w, h)), uint2(w - 1, h - 1)), 0)) > 0.99;
}

float4 ScenePS(Varying input) : SV_TARGET
{
    // Retained scenery can be viewed from the opposite side of its captured
    // surface after door mapping. Preserve floors and terrain in either winding;
    // only the spatial proxy/reveal rules below may remove building fragments.
    // Room visibility belongs to final composition. Clipping individual spatial
    // samples here makes frame edges flicker between scenery and sky/host backing.
    // Without geometric entry-plane clipping, retain the room-depth fallback.
    if (ExteriorDepthParams.z <= 0)
    {
        clip(input.gameDepth - VisibleSurfaceDepth(input.pos));
    }
    if (ExteriorDepthParams.z > 0)
    {
        float4 opening = EntryAt(input.pos.xy * Viewport.xy);
        if (dot(opening.xyz, opening.xyz) > 0.9)
        {
            float3 ray = input.world - Camera.xyz;
            float denominator = dot(opening.xyz, ray);
            if (abs(denominator) > 1e-6)
            {
                float entry = -opening.w / denominator;
                // The outdoor glass is coincident with its matched indoor opening.
                // It must not become a second opaque window in the retained scenery,
                // including alpha-blended glass and hosts without usable OBND bounds.
                if (entry > 0 && (1 - entry) * length(ray) * Quality.z < 0.25)
                {
                    discard;
                }
            }
        }
    }
    // Only identified object-LOD proxy draws opt into this clipping. Detailed
    // geometry and terrain remain even inside the host bounds or by the door.
    if (HostClipping.x > 0)
    {
        float3 host = abs(mul(HostVolume, float4(input.world, 1)).xyz);
        clip(max(host.x, max(host.y, host.z)) - 1);
    }
    if (HostClipping.y > 0)
    {
        float3 host = abs(mul(HostVolume, float4(input.world, 1)).xyz);
        if (all(host < 1) && InWindowReveal(input))
        {
            clip(-1);
        }
    }
    float4 albedo = Diffuse.Sample(SurfaceSampler, input.uv);
    AlphaTest(albedo, input.color.a);
    float alpha = saturate(albedo.a * Surface.z * input.color.a);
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
    float facing = saturate(dot(n, normalize(LightDirection.xyz)));
    float3 light =
        OutdoorAmbient(n) + Sunlight.rgb * ImageSpace.x * facing * SunVisibility(input.world, facing);
    float3 authored = Material.w > 0 ? Encode(albedo.rgb) : albedo.rgb;
    if (Detail.z > 0)
    {
        float snow = smoothstep(0, 1, saturate((dot(authored, float3(0.55, 0.55, 0.55)) - 0.4) / 0.6)) * 0.8;
        float noise = TerrainNoise.Sample(SurfaceSampler, input.uv * 3).r;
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
)HLSL"
R"HLSL(
float4 SkyVS(uint id : SV_VertexID) : SV_POSITION
{
    return float4(float2((id << 1) & 2, id & 2) * float2(2, -2) + float2(-1, 1), 1, 1);
}

float Hash(float2 p)
{
    return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

float3 Cloud(float3 sky, float4 tex, float4 params, float4 color, float horizon)
{
    return lerp(sky, color.rgb * (params.w > 1.5 ? Encode(tex.rgb) : tex.rgb),
                saturate(tex.a * params.x * horizon));
}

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
    o.pos = mul(ViewProjection, float4(o.world, 1));
    o.gameDepth = o.pos.z / o.pos.w;
    if (ExteriorDepthParams.y > 0)
    {
        o.pos.z = ExteriorDepthParams.x;
    }
    float2 tile = floor(float2(random.x, random.y) * ParticleAtlas.xy);
    o.uv = (tile + (corner * float2(0.5, -0.5) + 0.5)) / ParticleAtlas.xy;
    // Fade the window-centered volume boundary rather than popping its particles.
    float edge =
        max(abs(p.x - volumeCenter.x), max(abs(p.y - volumeCenter.y), abs(p.z - volumeCenter.z))) / box;
    o.color = float4(1, 1, 1, ParticleShape.z * (1 - smoothstep(0.4, 0.5, edge)));
    return o;
}

float4 ParticlePS(Varying input) : SV_TARGET
{
    float4 plane = EntryAt(input.pos.xy * Viewport.xy);
    clip(dot(plane.xyz, plane.xyz) - 0.9);
    float3 ray = input.world - Camera.xyz;
    float denominator = dot(plane.xyz, ray);
    // Reject particles on the room side of the pane, independent of its winding.
    float entry = -plane.w / (abs(denominator) > 1e-6 ? denominator : 1e-6);
    if (entry <= 0 || entry >= 1)
    {
        discard;
    }
    float4 sprite = Diffuse.Sample(SurfaceSampler, input.uv);
    float alpha = saturate(sprite.a * input.color.a);
    clip(alpha - 0.001);
    float3 source = ParticleAtlas.z > 0 ? Encode(sprite.rgb) : sprite.rgb;
    float3 light = Ambient.rgb + Sunlight.rgb * ImageSpace.x;
    float distance = length(ray) * Quality.z;
    float fog = min(FogParams.w, pow(saturate((distance - FogParams.x) / max(1, FogParams.y - FogParams.x)),
                                     max(0.01, FogParams.z)));
    return float4(Linear(lerp(source * light, FogColor.rgb, fog) * Settings.x), alpha);
}

float4 GlassPS(Varying input) : SV_TARGET
{
    float2 uv = input.pos.xy * Viewport.xy;
    float2 uvDx = ddx(input.uv);
    float2 uvDy = ddy(input.uv);
    float2 depthSlope = float2(ddx(input.pos.z), ddy(input.pos.z));
    float visibility = PaneVisibility(input.pos, depthSlope, 0);
    clip(visibility - 0.001);
    float4 diffuse = Diffuse.Sample(SurfaceSampler, input.uv);
    float coverage = ApertureCoverage(input.uv, uvDx, uvDy, diffuse.rgb);
    float aperture = coverage * visibility;
    clip(aperture - apertureCutoff);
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
    // Fade refraction into the unwarped view as the glass meets the trim.
    float distortion = smoothstep(0.5, 1, min(coverage, Aperture(paneUV, diffuse.rgb)));
    if (distortion > 0 && PaneVisibility(input.pos, depthSlope, warpOffset) > 0.99)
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
    return float4(Display(color), aperture * (1 - saturate(Reflection.w)));
}
)HLSL";
}
