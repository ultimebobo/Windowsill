// Classify the loaded window material into glass and opaque regions.
// Keep alpha as material evidence because Skyrim also uses it for opaque-surface specularity.

Texture2D<float4> Color : register(t0);
Texture2D<float4> Normals : register(t1);
Texture2D<float> CandidateMask : register(t2);
Texture2D<float4> EnvironmentMask : register(t3);
Texture2D<uint> AtlasEvidence : register(t4);
Texture2D<float4> Glow : register(t5);
Texture2D<float4> MaterialMask : register(t6);
RWTexture2D<float> Mask : register(u0);
RWTexture2D<uint> AtlasDecision : register(u1);
RWTexture2D<float4> ApertureFeatures : register(u2);
RWTexture2D<float4> ApertureSurfaceFeatures : register(u3);
RWTexture2D<float4> ApertureMaterialFeatures : register(u4);
RWTexture2D<float4> ApertureChannelFeatures : register(u5);
SamplerState PointClamp : register(s0);
SamplerState LinearClamp : register(s1);
cbuffer Options : register(b0)
{
    uint HasNormal;
    uint SRGB;
    uint Cleanup;
    uint CompanionFlags;
};

// Recover the authored RGB values from an sRGB-decoding resource view.
float3 Authored(float3 c)
{
    return SRGB ? lerp(c * 12.92, 1.055 * pow(max(c, 0), 1.0 / 2.4) - 0.055, step(0.0031308, c)) : c;
}

// Sample the diffuse in authored color space.
float3 At(float2 uv)
{
    return Authored(Color.SampleLevel(PointClamp, uv, 0).rgb);
}

// Measure perceptual brightness for diffuse contrast.
float Light(float3 c)
{
    return dot(c, float3(0.2126, 0.7152, 0.0722));
}

groupshared uint StainedPalette[6];
groupshared uint StainedSamples;

// Identify substantial, distinct pigments in the loaded artwork rather than its filename.
// A neutral or uniformly tinted pane, dark leading, and small colored stains do not qualify.
[numthreads(64, 1, 1)]
void ClassifyStainedGlass(uint lane : SV_GroupIndex)
{
    if (lane < 6)
    {
        StainedPalette[lane] = 0;
    }
    if (lane == 0)
    {
        StainedSamples = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    [loop]
    for (uint sample = lane; sample < 32 * 32; sample += 64)
    {
        float2 uv = (float2(sample % 32, sample / 32) + 0.5) / 32;
        // An automatic mask keeps colored masonry and frames out of the palette.
        if (Cleanup != 0 && CandidateMask.SampleLevel(PointClamp, uv, 0) < 0.5)
        {
            continue;
        }
        float3 color = At(uv);
        float high = max(color.r, max(color.g, color.b));
        float low = min(color.r, min(color.g, color.b));
        if (high < 0.10)
        {
            continue;
        }
        InterlockedAdd(StainedSamples, 1);
        float chroma = high - low;
        // Weathered artwork can retain distinct hues at low saturation. Require
        // measurable channel separation as well, so dark compression noise and
        // bright near-neutral variation stay ordinary. Palette coverage below
        // still rejects small stains and requires substantial distinct pigments.
        if (chroma < 0.02 || chroma < high * 0.08)
        {
            continue;
        }
        float hue = high == color.r ? (color.g - color.b) / chroma :
                    high == color.g ? 2 + (color.b - color.r) / chroma :
                                      4 + (color.r - color.g) / chroma;
        uint bin = uint(floor(hue + 6)) % 6;
        InterlockedAdd(StainedPalette[bin], 1);
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane == 0)
    {
        uint colored = 0;
        bool diverse = false;
        [unroll]
        for (uint first = 0; first < 6; ++first)
        {
            colored += StainedPalette[first];
            [unroll]
            for (uint second = first + 2; second < 6; ++second)
            {
                uint distance = min(second - first, 6 - (second - first));
                diverse = diverse || (distance >= 2 &&
                    StainedPalette[first] >= max(4u, StainedSamples / 40) &&
                    StainedPalette[second] >= max(4u, StainedSamples / 40));
            }
        }
        AtlasDecision[uint2(0, 0)] = diverse && colored >= max(16u, StainedSamples / 6) ? 1 : 0;
    }
}

// Sample mask intensity from the strongest channel, including single-channel DDS.
float EnvironmentMaskAt(float2 uv)
{
    float3 color = EnvironmentMask.SampleLevel(PointClamp, uv, 0).rgb;
    return max(color.r, max(color.g, color.b));
}

groupshared uint BrightCounts[64];
groupshared uint DarkCounts[64];
groupshared uint BoundaryCounts[64];
groupshared uint AlignedCounts[64];
groupshared uint4 ColorCounts[64];
groupshared uint4 GlowCounts[64];
groupshared uint2 GlowDetailCounts[64];
groupshared uint2 GlowMaterialEdges[64];
groupshared uint GlowIntensitySum[64];
groupshared uint ReflectionSum[64];
groupshared uint2 WideReflectionEdges[64];
groupshared uint4 MaterialPopulations[64];
groupshared uint2 MaterialEdges[64];
groupshared uint NeutralCounts[64];
groupshared uint LuminanceHistogram[64];

static const uint ReflectionMask = 1;
static const uint CoolGlass = 2;
static const uint WarmGlass = 3;
static const uint AlignedGlow = 4;
static const uint TexturedGlow = 5;
static const uint BrightReflectionMask = 6;
static const uint AlignedMaterialMask = 7;
static const uint ReliefGlow = 8;
static const uint NeutralGlow = 9;
static const uint FeatheredGlowFlag = 1u << 8;
static const uint EnvironmentInput = 1;
static const uint GlowInput = 2;
static const uint MaterialInput = 4;
static const uint AtlasSamplesPerAxis = 64;

// Use the strongest authored emissive channel as evidence of a lit pane.
float GlowAt(float2 uv)
{
    float3 color = Glow.SampleLevel(PointClamp, uv, 0).rgb;
    return max(color.r, max(color.g, color.b));
}

// Sample within coarse material-mask texels without importing block-shaped edges.
float MaterialAt(float2 uv)
{
    float3 color = MaterialMask.SampleLevel(LinearClamp, uv, 0).rgb;
    return max(color.r, max(color.g, color.b));
}

// Count bright and dark material populations and check that their edge agrees with the diffuse.
void MeasureMaterialMask(float2 uv, float diffuse, float2 edgeStep, inout uint4 populations,
                         inout uint2 edges)
{
    float material = MaterialAt(uv);
    uint light = uint(round(diffuse * 255));
    if (material < 4.0 / 255)
    {
        populations.x += 1;
        populations.y += light;
    }
    if (material >= 16.0 / 255)
    {
        populations.z += 1;
        populations.w += light;
        const float2 directions[4] = {float2(-1, 0), float2(1, 0), float2(0, -1), float2(0, 1)};
        [unroll]
        for (uint side = 0; side < 4; ++side)
        {
            float2 neighbor = uv + directions[side] * edgeStep;
            if (MaterialAt(neighbor) < material * 0.35)
            {
                edges.x += 1;
                edges.y += diffuse - Light(At(neighbor)) >= 12.0 / 255;
            }
        }
    }
}

// Measure fine normal-map variation around the sample, in both tangent directions.
float NormalDetail(float2 uv, float2 stepSize)
{
    float2 center = Normals.SampleLevel(PointClamp, uv, 0).xy;
    float2 horizontal = Normals.SampleLevel(PointClamp, uv + float2(stepSize.x, 0), 0).xy;
    float2 vertical = Normals.SampleLevel(PointClamp, uv + float2(0, stepSize.y), 0).xy;
    return dot(abs(center - horizontal) + abs(center - vertical), float2(0.5, 0.5));
}

// Measure the gold pigment common in warm glass, independently of its fine detail.
float GoldPigment(float3 color)
{
    return min(color.r - color.b, min(color.g - color.b + 6.0 / 255, color.r * 0.25));
}

// Separate neutral pane and frame populations and bound the shaded frame fringe.
uint NeutralPaneLevels()
{
    float sum = 0;
    [unroll]
    for (uint bin = 0; bin < 64; ++bin)
    {
        sum += LuminanceHistogram[bin] * (bin + 0.5);
    }
    const uint total = AtlasSamplesPerAxis * AtlasSamplesPerAxis;
    uint weight = 0;
    float partial = 0, best = 0, dark = 0, bright = 0;
    [loop]
    for (uint split = 0; split < 63; ++split)
    {
        weight += LuminanceHistogram[split];
        partial += LuminanceHistogram[split] * (split + 0.5);
        if (min(weight, total - weight) < total / 8)
        {
            continue;
        }
        float low = partial / weight;
        float high = (sum - partial) / (total - weight);
        float separation = weight * float(total - weight) * (high - low) * (high - low);
        if (separation > best)
        {
            best = separation;
            dark = low;
            bright = high;
        }
    }
    uint pane = uint(round(lerp(dark, bright, 0.25) * (255.0 / 64)));
    uint fringe = uint(round(lerp(dark, bright, 0.65) * (255.0 / 64)));
    return bright - dark >= 8 ? pane | (fringe << 8) : 0;
}

// Choose which material evidence is reliable enough to classify the atlas.
[numthreads(64, 1, 1)]
void ClassifyAtlas(uint lane : SV_GroupIndex)
{
    LuminanceHistogram[lane] = 0;
    GroupMemoryBarrierWithGroupSync();
    uint neutral = 0;
    uint bright = 0;
    uint dark = 0;
    uint boundaries = 0;
    uint aligned = 0;
    uint reflectionSum = 0;
    uint2 wideReflectionEdges = 0;
    uint4 colors = 0;
    uint4 glow = 0;
    uint2 glowDetail = 0;
    uint2 glowMaterialEdges = 0;
    uint glowIntensitySum = 0;
    uint4 materialPopulations = 0;
    uint2 materialEdges = 0;
    uint width = 1;
    uint height = 1;
    uint levels;
    if (CompanionFlags & EnvironmentInput)
    {
        EnvironmentMask.GetDimensions(0, width, height, levels);
    }
    float2 edgeStep = max(1.0 / float2(width, height), 1.0 / 256);
    float2 glowStep = 1.0 / 1024;
    if (CompanionFlags & GlowInput)
    {
        Glow.GetDimensions(0, width, height, levels);
        glowStep = max(glowStep, 1.0 / float2(width, height));
    }
    float2 materialStep = 1.0 / 128;
    if (CompanionFlags & MaterialInput)
    {
        MaterialMask.GetDimensions(0, width, height, levels);
        materialStep = max(materialStep, 4.0 / float2(width, height));
    }
    const float2 directions[4] = {float2(-1, 0), float2(1, 0), float2(0, -1), float2(0, 1)};
    [loop]
    for (uint row = 0; row < AtlasSamplesPerAxis; ++row)
    {
        float2 uv = (float2(lane, row) + 0.5) / AtlasSamplesPerAxis;
        float3 color = At(uv);
        float blue = color.b - color.r;
        colors += uint4(blue >= 5.0 / 255, blue <= -2.0 / 255,
                        GoldPigment(color) >= 20.0 / 255,
                        color.r < 64.0 / 255 && max(color.r, max(color.g, color.b)) -
                                                min(color.r, min(color.g, color.b)) < 20.0 / 255);
        float diffuse = Light(color);
        neutral += max(color.r, max(color.g, color.b)) - min(color.r, min(color.g, color.b)) <= 8.0 / 255;
        InterlockedAdd(LuminanceHistogram[min(63u, uint(diffuse * 64))], 1);
        if (CompanionFlags & MaterialInput)
        {
            MeasureMaterialMask(uv, diffuse, materialStep, materialPopulations, materialEdges);
        }
        if (CompanionFlags & GlowInput)
        {
            float intensity = GlowAt(uv);
            glow.y += intensity < 4.0 / 255;
            if (intensity >= 12.0 / 255)
            {
                ++glow.x;
                glowIntensitySum += uint(round(intensity * 255));
                [unroll]
                for (uint side = 0; side < 4; ++side)
                {
                    float2 neighbor = uv + directions[side] * glowStep;
                    if (GlowAt(neighbor) < intensity * 0.35)
                    {
                        ++glow.z;
                        glow.w += diffuse - Light(At(neighbor)) > 4.0 / 255;
                    }
                    // Emission can fade before a brighter wood or stone frame.
                    // Validate material changes across that wider transition too.
                    float2 outside = uv + directions[side] * glowStep * 8;
                    if (GlowAt(outside) < 4.0 / 255)
                    {
                        ++glowMaterialEdges.x;
                        float3 other = At(outside);
                        float3 pigment = color / max(0.01, dot(color, float3(1, 1, 1)));
                        float3 otherPigment = other / max(0.01, dot(other, float3(1, 1, 1)));
                        bool materialEdge = abs(diffuse - Light(other)) >= 12.0 / 255 ||
                                            any(abs(pigment - otherPigment) >= 0.035);
                        if (HasNormal)
                        {
                            float2 slope = Normals.SampleLevel(PointClamp, uv, 0).xy;
                            float2 otherSlope = Normals.SampleLevel(PointClamp, outside, 0).xy;
                            materialEdge = materialEdge || length(slope - otherSlope) >= 0.15;
                        }
                        glowMaterialEdges.y += materialEdge;
                    }
                }
            }
            if (HasNormal && (intensity >= 12.0 / 255 || intensity < 4.0 / 255))
            {
                bool textured = NormalDetail(uv, glowStep) >= 6.0 / 255;
                glowDetail += uint2(textured && intensity >= 12.0 / 255, textured && intensity < 4.0 / 255);
            }
        }
        if (!(CompanionFlags & EnvironmentInput))
        {
            continue;
        }
        float intensity = EnvironmentMaskAt(uv);
        dark += intensity < 4.0 / 255;
        if (intensity < 12.0 / 255)
        {
            continue;
        }
        ++bright;
        reflectionSum += uint(round(intensity * 255));
        [unroll]
        for (uint side = 0; side < 4; ++side)
        {
            float2 neighbor = uv + directions[side] * edgeStep;
            if (EnvironmentMaskAt(neighbor) < intensity * 0.35)
            {
                ++boundaries;
                aligned += diffuse - Light(At(neighbor)) > 4.0 / 255;
            }
            float2 wideNeighbor = uv + directions[side] * edgeStep * 4;
            if (EnvironmentMaskAt(wideNeighbor) < intensity * 0.35)
            {
                ++wideReflectionEdges.x;
                wideReflectionEdges.y += diffuse - Light(At(wideNeighbor)) > 4.0 / 255;
            }
        }
    }
    BrightCounts[lane] = bright;
    DarkCounts[lane] = dark;
    BoundaryCounts[lane] = boundaries;
    AlignedCounts[lane] = aligned;
    ColorCounts[lane] = colors;
    GlowCounts[lane] = glow;
    GlowDetailCounts[lane] = glowDetail;
    GlowMaterialEdges[lane] = glowMaterialEdges;
    GlowIntensitySum[lane] = glowIntensitySum;
    NeutralCounts[lane] = neutral;
    ReflectionSum[lane] = reflectionSum;
    WideReflectionEdges[lane] = wideReflectionEdges;
    MaterialPopulations[lane] = materialPopulations;
    MaterialEdges[lane] = materialEdges;
    GroupMemoryBarrierWithGroupSync();
    [unroll]
    for (uint stride = 32; stride > 0; stride >>= 1)
    {
        if (lane < stride)
        {
            BrightCounts[lane] += BrightCounts[lane + stride];
            DarkCounts[lane] += DarkCounts[lane + stride];
            BoundaryCounts[lane] += BoundaryCounts[lane + stride];
            AlignedCounts[lane] += AlignedCounts[lane + stride];
            ColorCounts[lane] += ColorCounts[lane + stride];
            GlowCounts[lane] += GlowCounts[lane + stride];
            GlowDetailCounts[lane] += GlowDetailCounts[lane + stride];
            GlowMaterialEdges[lane] += GlowMaterialEdges[lane + stride];
            GlowIntensitySum[lane] += GlowIntensitySum[lane + stride];
            NeutralCounts[lane] += NeutralCounts[lane + stride];
            ReflectionSum[lane] += ReflectionSum[lane + stride];
            WideReflectionEdges[lane] += WideReflectionEdges[lane + stride];
            MaterialPopulations[lane] += MaterialPopulations[lane + stride];
            MaterialEdges[lane] += MaterialEdges[lane + stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0)
    {
        bool alignedMask = BrightCounts[0] >= 64 && DarkCounts[0] >= 64 && BoundaryCounts[0] >= 16 &&
                           AlignedCounts[0] * 3 >= BoundaryCounts[0] * 2;
        uint4 counts = ColorCounts[0];
        // Both populations must cover a substantial part of the atlas and
        // together explain nearly all samples. Mixed palettes use the local detector.
        const uint sampleCount = AtlasSamplesPerAxis * AtlasSamplesPerAxis;
        const uint substantial = sampleCount / 6;
        const uint separated = sampleCount * 9 / 10;
        bool cool = min(counts.x, counts.y) >= substantial && counts.x + counts.y >= separated;
        bool warm = min(counts.z, counts.w) >= substantial && counts.z + counts.w >= separated;
        uint4 emissive = GlowCounts[0];
        uint2 detail = GlowDetailCounts[0];
        bool distinctGlow = min(emissive.x, emissive.y) >= 64;
        bool alignedGlow = distinctGlow && emissive.z >= 24 && emissive.w * 4 >= emissive.z * 3;
        // A glow map can retain a different lead pattern. Use it as a cue for
        // textured glass only when detail is common in lit areas and rare elsewhere.
        bool texturedGlow = distinctGlow && detail.x * 2 >= emissive.x && detail.y * 4 <= emissive.y;
        uint2 glowEdges = GlowMaterialEdges[0];
        bool reliefGlow = distinctGlow && glowEdges.x >= 32 && glowEdges.y * 3 >= glowEdges.x * 2;
        uint neutralLevels = NeutralCounts[0] * 100 >= sampleCount * 97 && reliefGlow &&
                             GlowIntensitySum[0] > emissive.x * 64 ? NeutralPaneLevels() : 0;
        uint atlas = 0;
        // Bright reflections can fade into the frame before the diffuse edge.
        // Check wider contrast as well for those masks with a shaded boundary.
        uint2 wide = WideReflectionEdges[0];
        bool brightReflection = ReflectionSum[0] > BrightCounts[0] * 96 &&
                                BrightCounts[0] >= 64 && DarkCounts[0] >= 64 && wide.x >= 24 &&
                                wide.y * 3 >= wide.x * 2;
        if (alignedMask || brightReflection)
        {
            atlas = brightReflection ? BrightReflectionMask : ReflectionMask;
        }
        else if (alignedGlow)
        {
            atlas = AlignedGlow;
        }
        else if (neutralLevels)
        {
            atlas = NeutralGlow | (neutralLevels << 8);
        }
        else if (texturedGlow && emissive.z >= 24)
        {
            atlas = TexturedGlow;
        }
        else if (reliefGlow)
        {
            atlas = ReliefGlow | (GlowIntensitySum[0] > emissive.x * 64 ? FeatheredGlowFlag : 0);
        }
        else if (cool || warm)
        {
            atlas = cool ? CoolGlass : WarmGlass;
        }
        else if (texturedGlow)
        {
            atlas = TexturedGlow;
        }
        else
        {
            uint4 material = MaterialPopulations[0];
            uint2 edges = MaterialEdges[0];
            float darkMean = float(material.y) / max(1u, material.x);
            float brightMean = float(material.w) / max(1u, material.z);
            // A material mask can describe unrelated surface properties.
            // Require agreement on both the broad regions and their boundaries.
            if (min(material.x, material.z) >= sampleCount / 12 && edges.x >= 32 &&
                edges.y * 3 >= edges.x * 2 && brightMean - darkMean >= 32)
            {
                const uint lightFloor = uint(round(lerp(darkMean, brightMean, 0.16)));
                atlas = AlignedMaterialMask | (lightFloor << 8);
            }
        }
        AtlasDecision[uint2(0, 0)] = atlas;
    }
}

// Read diffuse brightness across the center and four adjacent mask texels.
float SmoothLight(float2 uv, float2 texel)
{
    float2 x = float2(texel.x, 0);
    float2 y = float2(0, texel.y);
    return (2 * Light(At(uv)) + Light(At(uv - x)) + Light(At(uv + x)) +
            Light(At(uv - y)) + Light(At(uv + y))) / 6;
}

// Use the aligned material mask for coverage and the diffuse for fine leading.
bool MaterialMaskGlass(float2 uv, float2 texel, float lightFloor)
{
    float material = MaterialAt(uv);
    if (material < 3.0 / 255)
    {
        return false;
    }
    float diffuse = SmoothLight(uv, texel);
    if (diffuse < lightFloor)
    {
        return false;
    }
    if (material >= 22.0 / 255)
    {
        return true;
    }
    // A lead strip is darker than the panes on both sides. Test oblique
    // directions as well as the texture axes to preserve diagonal seams.
    const float2 axes[8] = {float2(1, 0), float2(0, 1), float2(0.7071, 0.7071),
                            float2(0.7071, -0.7071), float2(0.8944, 0.4472), float2(0.8944, -0.4472),
                            float2(0.4472, 0.8944), float2(0.4472, -0.8944)};
    float2 reach = max(texel * 4, 7.0 / 1024);
    [unroll]
    for (uint axis = 0; axis < 8; ++axis)
    {
        float2 offset = axes[axis] * reach;
        float opposite = min(SmoothLight(uv - offset, texel), SmoothLight(uv + offset, texel));
        if (diffuse < opposite * 0.84)
        {
            return false;
        }
    }
    return true;
}

// Keep the pigment boundary at the diffuse resolution, even on a downsampled mask.
bool PaletteGlass(uint palette, float2 uv, float2 texel)
{
    float2 quarter = texel * 0.25;
    float3 color = (At(uv - quarter) + At(uv + quarter) + At(uv + float2(quarter.x, -quarter.y)) +
                    At(uv + float2(-quarter.x, quarter.y))) * 0.25;
    return palette == CoolGlass ? color.b - color.r >= 2.5 / 255 : GoldPigment(color) >= 14.0 / 255;
}

// Relative brightness follows shaded glass while retaining the dark lead lines.
bool EnvironmentMaskGlass(float2 uv, float2 texel, bool brightMask)
{
    uint width, height, levels;
    EnvironmentMask.GetDimensions(0, width, height, levels);
    float center = EnvironmentMaskAt(uv);
    if (any(texel * float2(width, height) > 1.5))
    {
        // Combine samples across the mask texel so leading does not disappear
        // when a single point lands on the glass side of a diagonal edge.
        float2 quarter = 0.25 * texel;
        center = (EnvironmentMaskAt(uv - quarter) + EnvironmentMaskAt(uv + quarter) +
                  EnvironmentMaskAt(uv + float2(quarter.x, -quarter.y)) +
                  EnvironmentMaskAt(uv + float2(-quarter.x, quarter.y))) * 0.25;
    }
    if (center < (brightMask ? 16.0 : 5.0) / 255)
    {
        return false;
    }
    float peak = center;
    [unroll]
    for (int y = -3; y <= 3; ++y)
    {
        [unroll]
        for (int x = -3; x <= 3; ++x)
        {
            peak = max(peak, EnvironmentMaskAt(uv + float2(x, y) * texel));
        }
    }
    return center >= peak * (brightMask ? 0.19 : 0.39);
}

// Reject dark leading and wood highlights inside an otherwise aligned glow atlas.
float AlignedGlowCandidate(float2 uv, float2 texel)
{
    float3 color = At(uv);
    float glow = GlowAt(uv);
    if (glow < 8.0 / 255)
    {
        return 0;
    }
    float nearLight = 0;
    float warmSurround = 0;
    float glowSupport = 0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float2 neighbor = uv + float2(x, y) * texel * 3;
            nearLight += Light(At(neighbor));
            float3 surround = At(uv + float2(x, y) * texel * 6);
            warmSurround += surround.r - surround.g;
            glowSupport += GlowAt(uv + float2(x, y) * texel * 6);
        }
    }
    // A highlight on a shutter can be brighter than the glass. Its surrounding
    // material remains warm even beyond the width of the highlight.
    bool woodHighlight = color.r - color.b > 6.0 / 255 && warmSurround > 9.0 * 3 / 255 &&
                         glowSupport < glow * 4.5;
    if (woodHighlight)
    {
        return 0;
    }
    float light = Light(color);
    if (light < min(12.0 / 255, nearLight * (0.23 / 9)))
    {
        return glow >= 16.0 / 255 && light > 5.0 / 255 ? 0.25 : 0;
    }
    return 1;
}

// Compare local pigment independently of shading and compression grain.
float3 SurfacePigment(float2 uv, float2 texel)
{
    float3 color = 0;
    [unroll]
    for (int y = -2; y <= 2; ++y)
    {
        [unroll]
        for (int x = -2; x <= 2; ++x)
        {
            color += At(uv + float2(x, y) * texel * 2);
        }
    }
    return color / max(0.01, dot(color, float3(1, 1, 1)));
}

// Distinguish coherent rough frame grain from a pane's fine isotropic frosting.
bool DirectionalFrameGrain(float2 uv, float2 texel)
{
    if (!HasNormal)
    {
        return false;
    }
    float2 mean = 0;
    float3 products = 0;
    [unroll]
    for (int y = -2; y <= 2; ++y)
    {
        [unroll]
        for (int x = -2; x <= 2; ++x)
        {
            float2 normal = Normals.SampleLevel(PointClamp, uv + float2(x, y) * texel * 2, 0).xy * 2 - 1;
            mean += normal;
            products += float3(normal.x * normal.x, normal.x * normal.y, normal.y * normal.y);
        }
    }
    mean /= 25;
    float3 covariance = products / 25 - float3(mean.x * mean.x, mean.x * mean.y, mean.y * mean.y);
    float variance = max(0, covariance.x + covariance.z);
    return variance > 0.025 && length(float2(covariance.x - covariance.z, 2 * covariance.y)) > variance * 0.6;
}

// Find a neighboring lit pane marker without requiring emission at a shaded corner.
void FindGlowReference(float2 uv, float2 texel, float spacing, inout float peak, inout float2 referenceUV)
{
    [unroll]
    for (int y = -2; y <= 2; ++y)
    {
        [unroll]
        for (int x = -2; x <= 2; ++x)
        {
            float2 sampleUV = uv + float2(x, y) * texel * spacing;
            float sample = GlowAt(sampleUV);
            if (sample > peak)
            {
                peak = sample;
                referenceUV = sampleUV;
            }
        }
    }
}

// Treat bright emission as a pane marker and its shaded textured margin as uncertain.
// The region repair stops at confirmed relief boundaries rather than a glow halo.
float FeatheredGlowCandidate(float2 uv, float2 texel)
{
    float glow = GlowAt(uv);
    float peak = glow;
    float2 referenceUV = uv;
    FindGlowReference(uv, texel, 12, peak, referenceUV);
    if (peak < 16.0 / 255)
    {
        return 0;
    }
    float3 pigment = SurfacePigment(uv, texel);
    float3 reference = SurfacePigment(referenceUV, texel);
    // A warm frame remains a boundary where a filtered emissive halo spills
    // onto it. Compare against the neighboring pane instead of a fixed glass hue.
    // Neutral frost beside a cooler marker is not itself warm frame material.
    float warmDifference = (pigment.r - pigment.b) - (reference.r - reference.b);
    bool warmMaterial = pigment.r - pigment.b > 1.0 / 255;
    // Neutral framing can share the pane's tint. Its sustained grain and lower
    // diffuse brightness still distinguish it from bright neutral frosting.
    bool darkMaterial = SmoothLight(uv, texel) < SmoothLight(referenceUV, texel) * 0.4;
    if (((warmMaterial && warmDifference > 0.018) || darkMaterial) && glow < peak * 0.8 &&
        DirectionalFrameGrain(uv, texel))
    {
        return 0;
    }
    if (glow >= max(12.0 / 255, peak * 0.45))
    {
        return 1;
    }
    // Recover shaded pane corners, while a smooth unlit atlas matte stays closed.
    float detail = 0;
    if (HasNormal)
    {
        [unroll]
        for (int y = -2; y <= 2; ++y)
        {
            [unroll]
            for (int x = -2; x <= 2; ++x)
            {
                detail += NormalDetail(uv + float2(x, y) * texel * 2, texel);
            }
        }
    }
    return HasNormal && detail >= 25.0 * 2 / 255 ? 0.25 : 0;
}

// Use broad glow support to find glass material when the fine emissive pattern
// is unreliable. Let the diffuse and normals decide the individual boundaries.
float TexturedGlowCandidate(float2 uv, float2 texel)
{
    float3 center = At(uv);
    float detail = 0;
    float nearbyLight = 0;
    float nearbyGlow = 0;
    float broadDetail = 0;
    float broadLight = 0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float2 direction = float2(x, y);
            detail += NormalDetail(uv + direction * texel * 3, texel);
            nearbyLight += Light(At(uv + direction * texel * 4));
            nearbyGlow += GlowAt(uv + direction * texel * 7);
        }
    }
    const float byteSum = 9.0 / 255;
    // The atlas has corroborated glass relief; its pigment may be any hue.
    if (Light(center) < min(12.0 / 255, nearbyLight * (0.23 / 9)))
    {
        return 0;
    }
    if (detail >= (nearbyGlow >= 12 * byteSum ? 3 : 7) * byteSum)
    {
        return 1;
    }
    // A smooth insert in decorated glass has glass relief in its surrounding
    // area, unlike a flat atlas matte. Its pigment may differ from nearby glass.
    if (Light(center) >= 20.0 / 255)
    {
        [unroll]
        for (int y = -1; y <= 1; ++y)
        {
            [unroll]
            for (int x = -1; x <= 1; ++x)
            {
                float2 neighbor = uv + float2(x, y) * texel * 9;
                broadDetail += NormalDetail(neighbor, texel);
                broadLight += Light(At(neighbor));
            }
        }
        if (broadDetail >= 8 * byteSum && broadLight >= 28 * byteSum)
        {
            return 1;
        }
    }
    // A flat insert may belong to a textured pane. Cleanup can restore these
    // uncertain texels when glass surrounds them without an intervening edge.
    return 0.25;
}

// Project the tangent-space normal along the specified texture direction.
float NormalSlope(float2 uv, float2 axis)
{
    float2 n = Normals.SampleLevel(PointClamp, uv, 0).xy * 2 - 1;
    // Normal-map Y points up; texture V points down.
    return dot(n, float2(axis.x, -axis.y));
}

// Average a bevel along its length so individual noisy texels cannot define a bar.
float SupportedSlope(float2 uv, float2 axis, float2 texel, float spacing, float threshold)
{
    float slope = NormalSlope(uv, axis);
    if (abs(slope) < threshold)
    {
        return 0;
    }
    float2 tangent = float2(-axis.y, axis.x) * texel * spacing;
    return (slope + NormalSlope(uv - tangent, axis) + NormalSlope(uv + tangent, axis) +
            NormalSlope(uv - tangent * 2, axis) + NormalSlope(uv + tangent * 2, axis)) /
           5;
}

// Keep sustained frame bevels as barriers when extending a shaded pane marker.
bool SustainedBoundary(float2 uv, float2 texel)
{
    const float2 axes[4] = {float2(1, 0), float2(0, 1), float2(0.7071, 0.7071),
                           float2(0.7071, -0.7071)};
    [unroll]
    for (uint axis = 0; axis < 4; ++axis)
    {
        if (abs(SupportedSlope(uv, axes[axis], texel, 6, 0.65)) >= 0.65)
        {
            return true;
        }
    }
    return false;
}

// Compare tint independently of brightness.
float3 Pigment(float3 c)
{
    return c / max(0.01, max(c.r, max(c.g, c.b)));
}

// Detect the paired bevels that mark the faces of a mullion or strip.
bool BarCrossSection(float2 uv, float2 texel, float3 color, bool materialStrip, int radius, float spacing)
{
    const float2 axes[4] = {float2(1, 0), float2(0, 1), float2(0.70710678, 0.70710678),
                            float2(0.70710678, -0.70710678)};
    float threshold = materialStrip ? 0.35 : 0.5;
    [loop]
    for (int axis = 0; axis < 4; ++axis)
    {
        float2 direction = axes[axis];
        float left = 0;
        float right = 0;
        float2 leftUV = uv;
        float2 rightUV = uv;
        [loop]
        for (int r = 1; r <= radius; ++r)
        {
            if (abs(left) < threshold)
            {
                leftUV = uv - direction * r * texel;
                left = SupportedSlope(leftUV, direction, texel, spacing, threshold);
            }
            if (abs(right) < threshold)
            {
                rightUV = uv + direction * r * texel;
                right = SupportedSlope(rightUV, direction, texel, spacing, threshold);
            }
            // Stop at the first supported slopes instead of looking through a
            // recessed glass boundary for a more distant pair of metal edges.
            if (!materialStrip && (left > threshold || right < -threshold))
            {
                break;
            }
            if (abs(left) >= threshold && abs(right) >= threshold)
            {
                if (!materialStrip)
                {
                    return left < 0 && right > 0;
                }
                // A thin grooved strip can have inward bevels. Only enclose it when
                // its center and both edges share the same colored material.
                float3 pigment = Pigment(color);
                if (left * right < 0 && all(abs(Pigment(At(leftUV)) - pigment) < 0.25) &&
                    all(abs(Pigment(At(rightUV)) - pigment) < 0.25))
                {
                    return true;
                }
                break;
            }
        }
    }
    return false;
}

// Recognize a dark stroke by contrast across it and support along its length.
// A single dark stain has no sustained tangent support and remains part of glass.
bool OpaqueStroke(float2 uv, float2 texel, bool feathered = false)
{
    const float2 axes[8] = {float2(1, 0), float2(0.8944, 0.4472), float2(0.7071, 0.7071),
                           float2(0.4472, 0.8944), float2(0, 1), float2(-0.4472, 0.8944),
                           float2(-0.7071, 0.7071), float2(-0.8944, 0.4472)};
    float3 centerColor = At(uv);
    float center = Light(centerColor);
    // Wider searches need feathered material evidence or a near-black stroke;
    // dark colored artwork must not become opaque merely because it is broad.
    bool wideSupport = feathered || all(centerColor <= 17.0 / 255);
    [loop]
    for (uint section = 0; section < (wideSupport ? 24u : 8u); ++section)
    {
        uint axis = section % 8;
        bool broad = section >= 8;
        float2 across = axes[axis] * texel * (3u << (section / 8));
        float opposite = min(Light(At(uv - across)), Light(At(uv + across)));
        float contrast = feathered || broad ? 0.55 : 0.7;
        if (center >= opposite * contrast || opposite - center < 12.0 / 255)
        {
            continue;
        }
        float2 tangent = float2(-axes[axis].y, axes[axis].x) * texel;
        uint supported = 0;
        [unroll]
        for (int step = -4; step <= 4; ++step)
        {
            if (!feathered && !broad && abs(step) > 2)
            {
                continue;
            }
            float2 along = uv + tangent * step;
            float light = Light(At(along));
            // A crossing lead can occupy a neighboring cross-section. Retain
            // the center's established pane contrast when checking continuity.
            float sides = min(Light(At(along - across)), Light(At(along + across)));
            if (center < opposite * 0.4 && sides < opposite * 0.4)
            {
                sides = opposite;
            }
            supported += light < sides * contrast && sides - light >= 12.0 / 255;
        }
        if (supported >= (feathered || broad ? 6u : 3u))
        {
            return true;
        }
    }
    return false;
}

// Read authored values before averaging so sRGB views and ordinary views produce the same material evidence.
float4 FeaturePoint(Texture2D<float4> source, float2 uv, bool authoredColor)
{
    float4 value = source.SampleLevel(PointClamp, uv, 0);
    if (authoredColor)
    {
        value.rgb = Authored(value.rgb);
    }
    return value;
}

// Preserve subtexel frame detail when a larger source atlas is reduced to the bounded aperture resolution.
float4 FeatureSample(Texture2D<float4> source, float2 uv, float2 texel, bool authoredColor = false)
{
    uint width, height;
    source.GetDimensions(width, height);
    if (any(float2(width, height) * texel > 1.01))
    {
        float2 step = texel * 0.25;
        return (FeaturePoint(source, uv + float2(-step.x, -step.y), authoredColor) +
                FeaturePoint(source, uv + float2(step.x, -step.y), authoredColor) +
                FeaturePoint(source, uv + float2(-step.x, step.y), authoredColor) +
                FeaturePoint(source, uv + float2(step.x, step.y), authoredColor)) * 0.25;
    }
    return FeaturePoint(source, uv, authoredColor);
}

// Capture bounded color, signed relief, fine normal variation, and independently validated material hints.
[numthreads(8, 8, 1)]
void CaptureApertureFeatures(uint3 id : SV_DispatchThreadID)
{
    uint width, height;
    ApertureFeatures.GetDimensions(width, height);
    if (id.x >= width || id.y >= height)
    {
        return;
    }
    float2 texel = 1.0 / float2(width, height);
    float2 uv = (float2(id.xy) + 0.5) * texel;
    float2 normal = 0;
    float normalSquare = 0;
    if (HasNormal)
    {
        [unroll]
        for (int y = -1; y <= 1; ++y)
        {
            [unroll]
            for (int x = -1; x <= 1; ++x)
            {
                float2 sample = FeatureSample(Normals, uv + float2(x, y) * texel, texel).xy * 2 - 1;
                normal += sample;
                normalSquare += dot(sample, sample);
            }
        }
    }
    normal /= 9;
    bool protectedStroke = CandidateMask.Load(int3(id.xy, 0)) < 0.5 && OpaqueStroke(uv, texel, false);
    float packedRelief = (floor(saturate(length(normal)) * 127) + (protectedStroke ? 128 : 0)) / 255.0;
    float roughness = sqrt(max(0, normalSquare / 9 - dot(normal, normal))) / sqrt(2.0);
    uint atlas = AtlasEvidence.Load(int3(0, 0, 0)) & 0xff;
    float hint = 0;
    float3 sourceEnvironment = (CompanionFlags & EnvironmentInput) ? FeatureSample(EnvironmentMask, uv, texel).rgb : 0;
    float3 sourceGlow = (CompanionFlags & GlowInput) ? FeatureSample(Glow, uv, texel).rgb : 0;
    float environmentValue = max(sourceEnvironment.r, max(sourceEnvironment.g, sourceEnvironment.b));
    float glowValue = max(sourceGlow.r, max(sourceGlow.g, sourceGlow.b));
    if (atlas == ReflectionMask || atlas == BrightReflectionMask)
    {
        hint = environmentValue;
    }
    else if (atlas == AlignedGlow || atlas == TexturedGlow || atlas == ReliefGlow || atlas == NeutralGlow)
    {
        hint = glowValue;
    }
    else if (atlas == AlignedMaterialMask)
    {
        hint = MaterialAt(uv);
    }
    float colorMean=0, colorSquare=0;
    [unroll] for(int cy=-1;cy<=1;++cy) [unroll] for(int cx=-1;cx<=1;++cx)
    {
        float value=Light(FeatureSample(Color, uv+float2(cx,cy)*texel, texel, true).rgb);
        colorMean+=value/9; colorSquare+=value*value/9;
    }
    float colorVariation=sqrt(max(0,colorSquare-colorMean*colorMean));
    ApertureMaterialFeatures[id.xy]=float4(glowValue, environmentValue,
        (CompanionFlags&MaterialInput)?MaterialAt(uv):0,colorVariation);
    float4 sourceNormal = HasNormal ? FeatureSample(Normals, uv, texel) : float4(0.5, 0.5, 1, 1);
    ApertureChannelFeatures[id.xy] = float4(FeatureSample(Color, uv, texel).a,
                                            sourceNormal.a, sourceNormal.xy);
    ApertureFeatures[id.xy] = float4(FeatureSample(Color, uv, texel, true).rgb, packedRelief);
    ApertureSurfaceFeatures[id.xy] = float4(normal * 0.5 + 0.5, roughness, hint);
}

// Read a binary mask texel without treating an out-of-bounds load as a frame.
bool CandidateGlass(int2 pixel, uint2 dimensions)
{
    pixel = clamp(pixel, int2(0, 0), int2(dimensions) - 1);
    return CandidateMask.Load(int3(pixel, 0)) >= 0.5;
}

// Measure whether an opaque neighbor belongs to a thin stroke or a solid frame.
uint OpaqueNeighborCount(int2 pixel, uint2 dimensions)
{
    uint count = 0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            if (x || y)
            {
                count += !CandidateGlass(pixel + int2(x, y), dimensions);
            }
        }
    }
    return count;
}

// Keep a one-texel lead when its opaque neighbors continue across or around a bend.
bool OpaqueContinuation(int2 pixel, uint2 dimensions)
{
    const int2 directions[8] = {int2(1, 0), int2(1, 1), int2(0, 1), int2(-1, 1),
                               int2(-1, 0), int2(-1, -1), int2(0, -1), int2(1, -1)};
    [loop]
    for (uint side = 0; side < 8; ++side)
    {
        if (CandidateGlass(pixel + directions[side], dimensions))
        {
            continue;
        }
        [loop]
        for (uint bend = 2; bend <= 6; ++bend)
        {
            if (!CandidateGlass(pixel + directions[(side + bend) % 8], dimensions))
            {
                if ((bend == 2 || bend == 6) &&
                    (OpaqueNeighborCount(pixel + directions[side], dimensions) > 4 &&
                     OpaqueNeighborCount(pixel + directions[(side + bend) % 8], dimensions) > 4))
                {
                    continue;
                }
                return true;
            }
        }
    }
    return false;
}

// Smooth single-texel contour bumps and notches while retaining thin leading.
bool SmoothContour(int2 pixel, uint2 dimensions)
{
    bool center = CandidateGlass(pixel, dimensions);
    uint neighbors = 0;
    uint cardinal = 0;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            if (x || y)
            {
                neighbors += CandidateGlass(pixel + int2(x, y), dimensions);
                if (!x || !y)
                {
                    cardinal += CandidateGlass(pixel + int2(x, y), dimensions);
                }
            }
        }
    }
    if (center && neighbors <= 3 && cardinal <= 1)
    {
        // A narrow opening's endpoint is valid; a bump on a broad pane is not.
        const int2 sides[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
        [unroll]
        for (uint side = 0; side < 4; ++side)
        {
            int2 neighbor = pixel + sides[side];
            if (CandidateGlass(neighbor, dimensions) && OpaqueNeighborCount(neighbor, dimensions) >= 5)
            {
                return true;
            }
        }
        return false;
    }
    if (!center && neighbors >= 5 && !OpaqueContinuation(pixel, dimensions))
    {
        return true;
    }
    return center;
}

// Average a shaded material contour over its local footprint, rather than
// retaining every grain-sized notch as an opaque continuation.
bool SmoothReliefContour(int2 pixel, uint2 dimensions)
{
    uint glassWeight = 0;
    [unroll]
    for (int y = -4; y <= 4; ++y)
    {
        [unroll]
        for (int x = -4; x <= 4; ++x)
        {
            glassWeight += CandidateGlass(pixel + int2(x, y), dimensions) * (5 - abs(x)) * (5 - abs(y));
        }
    }
    return glassWeight > 312;
}

// Check connected area and distinguish small panes from detached thin slivers.
bool SubstantialRegion(uint2 pixel, uint2 dimensions, bool glass, uint areaLimit, bool smallPanes = false)
{
    // A solid 9-by-9 patch exceeds the component limits for both materials.
    bool solid = true;
    [loop]
    for (int y = -4; y <= 4 && solid; ++y)
    {
        [loop]
        for (int x = -4; x <= 4; ++x)
        {
            int2 p = int2(pixel) + int2(x, y);
            if (any(p < 0) || any(p >= int2(dimensions)) || (CandidateMask.Load(int3(p, 0)) >= 0.5) != glass)
            {
                solid = false;
                break;
            }
        }
    }
    if (solid)
    {
        return true;
    }

    // Search the complete connected region up to the given area limit.
    const int2 neighbors[8] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1),
                               int2(-1, -1), int2(1, -1), int2(-1, 1), int2(1, 1)};
    // A diagonal lead line can be connected only at the corners of texels.
    uint directions = glass ? 4 : 8;
    uint visited[64];
    visited[0] = pixel.y * dimensions.x + pixel.x;
    uint count = 1;
    uint required = min(areaLimit + 1, max(1u, dimensions.x * dimensions.y / 2));
    bool interior = false;
    // Discovery changes the queue length; traverse it dynamically.
    [loop]
    for (uint head = 0; head < count; ++head)
    {
        uint2 current = uint2(visited[head] % dimensions.x, visited[head] / dimensions.x);
        if (smallPanes && glass && all(current + 1 < dimensions))
        {
            interior = interior ||
                       (CandidateGlass(int2(current) + int2(1, 0), dimensions) &&
                        CandidateGlass(int2(current) + int2(0, 1), dimensions) &&
                        CandidateGlass(int2(current) + int2(1, 1), dimensions));
        }
        if (count >= required || (interior && count > 12))
        {
            return true;
        }
        [loop]
        for (uint direction = 0; direction < directions; ++direction)
        {
            int2 neighbor = int2(current) + neighbors[direction];
            if (any(neighbor < 0) || any(neighbor >= int2(dimensions)))
            {
                continue;
            }
            uint2 next = uint2(neighbor);
            if ((CandidateMask.Load(int3(next, 0)) >= 0.5) != glass)
            {
                continue;
            }
            uint key = next.y * dimensions.x + next.x;
            bool known = false;
            [loop]
            for (uint i = 0; i < count; ++i)
            {
                if (visited[i] == key)
                {
                    known = true;
                    break;
                }
            }
            if (!known)
            {
                if (count + 1 >= required)
                {
                    return true;
                }
                visited[count] = key;
                count += 1;
            }
        }
    }
    return false;
}

// Restore enclosed uncertain flecks or grow a feathered pane margin from glass.
// Stop at confirmed frame texels and texture edges so repair cannot bridge leading.
bool EnclosedFleck(int2 pixel, int maximumDistance = 8, bool allowMargins = false)
{
    const int2 directions[8] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1),
                                int2(-1, -1), int2(1, -1), int2(-1, 1), int2(1, 1)};
    uint glassSides = 0;
    [loop]
    for (int side = 0; side < (allowMargins ? 8 : 4); ++side)
    {
        float sample = 0.25;
        [loop]
        // Protected stroke markers are opaque barriers, not unresolved glass.
        for (int distance = 1; distance <= maximumDistance && sample >= 0.2 && sample < 0.5; ++distance)
        {
            sample = CandidateMask.Load(int3(pixel + directions[side] * distance, 0));
        }
        if (sample >= 0.5)
        {
            glassSides |= 1u << side;
        }
        else if (!allowMargins)
        {
            return false;
        }
    }
    return !allowMargins || glassSides != 0;
}

// Classify texels, repair regions, smooth contours, and verify the finished topology.
[numthreads(8, 8, 1)]
void MakeMask(uint3 id : SV_DispatchThreadID)
{
    uint w;
    uint h;
    Mask.GetDimensions(w, h);
    if (id.x >= w || id.y >= h)
    {
        return;
    }
    uint evidence = AtlasEvidence.Load(int3(0, 0, 0));
    uint atlas = evidence & 0xff;
    if (Cleanup)
    {
        float candidate = CandidateMask.Load(int3(id.xy, 0));
        if (Cleanup == 4)
        {
            // Component repair changes both materials at once. Inspect its
            // result so a removed clear fleck cannot become a lone opaque dot.
            bool glass = candidate >= 0.5;
            uint matching = 0, valid = 0;
            [unroll]
            for (int y = -1; y <= 1; ++y)
            {
                [unroll]
                for (int x = -1; x <= 1; ++x)
                {
                    int2 neighbor = int2(id.xy) + int2(x, y);
                    if ((!x && !y) || any(neighbor < 0) || any(neighbor >= int2(w, h)))
                    {
                        continue;
                    }
                    ++valid;
                    if (!glass || !x || !y)
                    {
                        matching += CandidateGlass(neighbor, uint2(w, h)) == glass;
                    }
                }
            }
            Mask[id.xy] = valid && !matching ? !glass : glass;
            return;
        }
        // A supported diffuse stroke is material evidence, not a compression
        // fleck. Carry its tag through repair and contour smoothing.
        bool protectedFrame = candidate > 0 && candidate < 0.2;
        if (protectedFrame && Cleanup != 3)
        {
            Mask[id.xy] = 0.125;
            return;
        }
        if (Cleanup == 2)
        {
            if (atlas == NeutralGlow && candidate >= 0.5 && candidate < 0.9)
            {
                // A dark pane margin immediately beside a verified lead stroke
                // belongs to its shaded edge. Brighter glass remains untouched.
                [unroll]
                for (int y = -2; y <= 2; ++y)
                {
                    [unroll]
                    for (int x = -2; x <= 2; ++x)
                    {
                        if (x * x + y * y > 4)
                        {
                            continue;
                        }
                        float neighbor = CandidateMask.Load(int3(int2(id.xy) + int2(x, y), 0));
                        if (neighbor > 0 && neighbor < 0.2)
                        {
                            Mask[id.xy] = 0.125;
                            return;
                        }
                    }
                }
            }
            bool shadedRelief = atlas == ReliefGlow && (evidence & FeatheredGlowFlag);
            Mask[id.xy] = shadedRelief ? SmoothReliefContour(int2(id.xy), uint2(w, h)) :
                                        SmoothContour(int2(id.xy), uint2(w, h));
            return;
        }
        if (Cleanup == 3)
        {
            // Measure the finished contour, after repairs can have split regions.
            // Never fill opaque islands into a new isolated clear component.
            bool glass = candidate >= 0.5;
            if (glass)
            {
                Mask[id.xy] = SubstantialRegion(id.xy, uint2(w, h), true, 64, atlas != 0);
            }
            else
            {
                Mask[id.xy] = 0;
                if (!SubstantialRegion(id.xy, uint2(w, h), false, 24))
                {
                    const int2 sides[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
                    [loop]
                    for (uint side = 0; side < 4; ++side)
                    {
                        int2 neighbor = int2(id.xy) + sides[side];
                        if (all(neighbor >= 0) && all(neighbor < int2(w, h)) &&
                            CandidateGlass(neighbor, uint2(w, h)) &&
                            SubstantialRegion(uint2(neighbor), uint2(w, h), true, 64, atlas != 0))
                        {
                            Mask[id.xy] = 1;
                            break;
                        }
                    }
                }
            }
            return;
        }
        if (atlas)
        {
            if (candidate > 0 && candidate < 0.5)
            {
                int reach = atlas == ReliefGlow && (evidence & FeatheredGlowFlag) ? 48 : 8;
                Mask[id.xy] = EnclosedFleck(int2(id.xy), reach, reach > 8) ? 1 : 0;
                return;
            }
            if (atlas == NeutralGlow)
            {
                // Retain the confidence of shaded margins until frame-edge repair.
                Mask[id.xy] = candidate;
                return;
            }
            // Remove compression flecks on frame and pinholes in the glass.
            // Keep thin strips connected to a frame or to the atlas boundary.
            bool glass = candidate >= 0.5;
            bool substantial = SubstantialRegion(id.xy, uint2(w, h), glass, glass ? 12 : 24);
            Mask[id.xy] = substantial == glass ? 1 : 0;
            return;
        }
        Mask[id.xy] = (candidate >= 0.5 && SubstantialRegion(id.xy, uint2(w, h), true, 64)) ||
                      (candidate > 0 && candidate < 0.5 && EnclosedFleck(int2(id.xy))) ? 1 : 0;
        return;
    }
    float2 uv = (id.xy + 0.5) / float2(w, h);
    // Classify pane regions, not individual flecks of diffuse/normal detail.
    // Work at mask resolution so replacers do not change the cleanup footprint.
    float2 texel = 1.0 / float2(w, h);
    if (atlas)
    {
        float glass;
        if (atlas == ReflectionMask || atlas == BrightReflectionMask)
        {
            glass = EnvironmentMaskGlass(uv, texel, atlas == BrightReflectionMask);
        }
        else if (atlas == AlignedGlow)
        {
            glass = AlignedGlowCandidate(uv, texel);
        }
        else if (atlas == TexturedGlow)
        {
            glass = TexturedGlowCandidate(uv, texel);
        }
        else if (atlas == AlignedMaterialMask)
        {
            glass = MaterialMaskGlass(uv, texel, float(evidence >> 8) / 255);
        }
        else if (atlas == NeutralGlow)
        {
            float light = SmoothLight(uv, texel);
            float pane = float((evidence >> 8) & 255) / 255;
            float fringe = float((evidence >> 16) & 255) / 255;
            glass = light < pane ? 0 : light < fringe ? 0.75 : 1;
        }
        else if (atlas == ReliefGlow)
        {
            glass = (evidence & FeatheredGlowFlag) ? FeatheredGlowCandidate(uv, texel) : GlowAt(uv) > 0.5 / 255;
        }
        else
        {
            glass = PaletteGlass(atlas, uv, texel);
        }
        // Dark leading remains opaque even when emission describes only the broad pane.
        if (glass && HasNormal && atlas == ReliefGlow && (evidence & FeatheredGlowFlag) &&
            SustainedBoundary(uv, texel))
        {
            glass = 0;
        }
        // Broad emission can omit both thin leading and wider structural bars.
        // Require stronger contrast in feathered materials to ignore soft shadows.
        bool patternedGlow = atlas == AlignedGlow || atlas == TexturedGlow || atlas == ReliefGlow ||
                             atlas == NeutralGlow;
        bool feathered = atlas == ReliefGlow && (evidence & FeatheredGlowFlag);
        if ((glass || atlas == NeutralGlow) && patternedGlow && OpaqueStroke(uv, texel, feathered))
        {
            // Feathered contours need an explicit barrier during their wider
            // smoothing. Other materials retain their existing topology repair.
            glass = feathered || atlas == NeutralGlow ? 0.125 : 0;
        }
        Mask[id.xy] = glass;
        return;
    }
    float3 border = At(float2(0, 0));
    float3 centerColor = At(uv);
    uint same = 0;
    [unroll]
    for (uint k = 0; k < 8; ++k)
    {
        float2 p = k < 4 ? float2((k + 0.5) / 4, 0) : float2((k - 4 + 0.5) / 4, 1);
        same += all(abs(At(p) - border) < 0.012) ? 1 : 0;
    }
    uint different = 0;
    [unroll]
    for (uint j = 0; j < 4; ++j)
    {
        different += any(abs(At(float2((j % 2 + 0.5) / 2, (j / 2 + 0.5) / 2)) - border) > 0.04) ? 1 : 0;
    }
    uint padding = 0;
    float3 c = 0;
    float3 materialColor = 0;
    float colorSquare = 0;
    uint warmSamples = 0;
    float2 meanNormal = 0;
    float normalSquare = 0;
    float2 materialNormal = 0;
    float3 normalProducts = 0;
    uint tiltedSamples = 0;
    [unroll]
    for (int y = -2; y <= 2; ++y)
    {
        [unroll]
        for (int x = -2; x <= 2; ++x)
        {
            float2 p = uv + float2(x, y) * texel;
            float3 sample = At(p);
            c += sample;
            float3 materialSample = At(uv + float2(x, y) * texel * 2);
            materialColor += materialSample;
            colorSquare += dot(materialSample, materialSample);
            float sampleHigh = max(materialSample.r, max(materialSample.g, materialSample.b));
            warmSamples += min(materialSample.r, materialSample.g) - materialSample.b > sampleHigh * 0.025;
            padding += all(abs(sample - border) < 0.012) ? 1 : 0;
            if (HasNormal)
            {
                float2 n = Normals.SampleLevel(PointClamp, p, 0).xy * 2 - 1;
                meanNormal += n;
                normalSquare += dot(n, n);
                float2 detail = Normals.SampleLevel(PointClamp, uv + float2(x, y) * texel * 2, 0).xy * 2 - 1;
                materialNormal += detail;
                normalProducts += float3(detail.x * detail.x, detail.x * detail.y, detail.y * detail.y);
                tiltedSamples += length(n) >= 0.35;
            }
        }
    }
    c /= 25;
    materialColor /= 25;
    meanNormal /= 25;
    materialNormal /= 25;
    float value = Light(c);
    // Atlas mattes can include a slight baked shadow alongside the frame.
    // Test the pigment as well as flat, repeated border color.
    bool matte = same >= 6 && different > 0;
    bool shadedMatte = HasNormal && length(meanNormal) < 0.12 &&
                       all(abs(c - border) < 0.055) &&
                       all(abs(Pigment(c) - Pigment(border)) < 0.055);
    if (value < 0.04 || (matte && (padding >= 13 || shadedMatte)))
    {
        Mask[id.xy] = 0;
        return;
    }
    float high = max(c.r, max(c.g, c.b));
    float low = min(c.r, min(c.g, c.b));
    float chroma = (high - low) / max(high, 0.001);
    // Muted warm grain is structural material, even where a flat normal map
    // makes weathered wood look like glass. Keep uniform tinted glass and cool
    // or achromatic pane mottling; material alpha is still not an opacity label.
    float colorRoughness = sqrt(max(0, colorSquare / 25 - dot(materialColor, materialColor)));
    float materialHigh = max(materialColor.r, max(materialColor.g, materialColor.b));
    bool warmGrain = min(materialColor.r, materialColor.g) - materialColor.b > materialHigh * 0.025 &&
                     warmSamples >= 13 && colorRoughness > 0.015;
    float normalRoughness = sqrt(max(0, normalSquare / 25 - dot(meanNormal, meanNormal)));
    // Frosting varies in both tangent directions. A strip's bevel can also
    // have low mean slope, but its variation follows one dominant direction.
    // Use the nine-texel material footprint to see past compressed normal blocks.
    float3 covariance = normalProducts / 25 -
                        float3(materialNormal.x * materialNormal.x, materialNormal.x * materialNormal.y,
                               materialNormal.y * materialNormal.y);
    float detailVariance = max(0, covariance.x + covariance.z);
    float directional = length(float2(covariance.x - covariance.z, 2 * covariance.y));
    bool frosted = HasNormal && detailVariance > 0.02 * 0.02 && detailVariance < 0.32 * 0.32 &&
                   length(materialNormal) < 0.15 && directional < detailVariance * 0.9;
    // Keep coherent thin strokes that averaging alone would erase. Isolated
    // dark or tilted samples inside glass do not constitute a frame/lead line.
    float bend = length(meanNormal);
    bool darkStroke = false;
    bool darkMaterial = false;
    // Nearby contrast protects narrow leading. Wider context also protects
    // broad dark framing, but only across a pigment boundary or for deeply
    // dark material. This keeps ordinary shading within a tinted pane clear.
    float nearby = value;
    float materialNearby = value;
    uint darkerSides = 0;
    const float2 contextAxes[8] = {float2(-1, 0), float2(1, 0), float2(0, -1), float2(0, 1),
                                  float2(-1, -1), float2(1, -1), float2(-1, 1), float2(1, 1)};
    [loop]
    for (int side = 0; side < 8; ++side)
    {
        float2 axis = contextAxes[side];
        [loop]
        for (int scale = 0; scale < 3; ++scale)
        {
            if (scale == 0 && side >= 4)
            {
                continue;
            }
            float3 region = 0;
            float distance = scale == 0 ? 8 : scale == 1 ? 32 : 128;
            [unroll]
            for (int j = -2; j <= 2; ++j)
            {
                region += At(uv + (axis * distance + float2(-axis.y, axis.x) * j) * texel);
            }
            region /= 5;
            if (scale > 0 && side < 4 && Light(region) < value * 0.58 &&
                (Light(region) < 0.14 || any(abs(Pigment(region) - Pigment(c)) > 0.13)))
            {
                darkerSides |= 1u << side;
            }
            if (scale == 0 && side < 4)
            {
                nearby = max(nearby, Light(region));
            }
            else if (scale > 0 && (Light(materialColor) < 0.12 ||
                                  any(abs(Pigment(region) - Pigment(materialColor)) > 0.15)))
            {
                materialNearby = max(materialNearby, Light(region));
            }
        }
    }
    const int2 directions[8] = {int2(1, 0), int2(2, 1),  int2(1, 1),  int2(1, 2),
                                int2(0, 1), int2(-1, 2), int2(-1, 1), int2(-2, 1)};
    [loop]
    for (int axis = 0; axis < 8; ++axis)
    {
        float2 direction = directions[axis];
        uint2 dark = 0;
        uint2 materialDark = 0;
        float2 leftNormal = 0;
        float2 rightNormal = 0;
        [unroll]
        for (int k = 1; k <= 4; ++k)
        {
            float2 a = uv - direction * k * texel;
            float2 b = uv + direction * k * texel;
            float2 light = float2(Light(At(a)), Light(At(b)));
            dark += light < nearby * 0.4;
            materialDark += light < materialNearby * 0.6;
            if (HasNormal)
            {
                leftNormal += Normals.SampleLevel(PointClamp, a, 0).xy * 2 - 1;
                rightNormal += Normals.SampleLevel(PointClamp, b, 0).xy * 2 - 1;
            }
        }
        darkStroke = darkStroke || all(dark >= 3);
        darkMaterial = darkMaterial || all(materialDark >= 3);
        bend = max(bend, min(length(leftNormal / 4), length(rightNormal / 4)));
    }
    float pointLight = Light(centerColor);
    if ((pointLight < nearby * 0.6 && darkStroke) || (pointLight < materialNearby * 0.6 && darkMaterial))
    {
        Mask[id.xy] = 0;
        return;
    }
    // Strong contrast around warm mottling is evidence of a backlit pane.
    // Warm grain on its own is ambiguous with weathered wood.
    const uint horizontalSides = 0x3;
    const uint verticalSides = 0xC;
    bool backlit = (darkerSides & horizontalSides) && (darkerSides & verticalSides) && value > 0.22 &&
                   (!HasNormal || (normalRoughness < 0.32 && length(meanNormal) < 0.18));
    bool glass = !warmGrain || frosted || backlit;
    if (HasNormal)
    {
        // Grain and scratches vary around the pane normal. Sustained bevels
        // have a consistent direction; variance alone must not close the glass.
        float pointBend = length(Normals.SampleLevel(PointClamp, uv, 0).xy * 2 - 1);
        // Shallow bevels need broad support so a small stain or isolated
        // tilted normal retains the earlier glass-mottling behavior.
        bool bevel = (bend >= 0.55 && pointBend >= 0.55) ||
                     (tiltedSamples >= 20 && length(meanNormal) >= 0.35 && pointBend >= 0.35);
        // Normal evidence supports tinted glass continuously, including muted
        // colors between neutral and saturated. Hue alone is not a boundary.
        bool smoothPane = length(meanNormal) < 0.32 && normalRoughness < 0.32;
        glass = glass && !bevel && (chroma < 0.2 || smoothPane);
        // Opposing outward bevels enclose the complete raised metal bar,
        // including a flat bright center whose own normal looks like glass.
        if ((glass || !bevel) &&
            (BarCrossSection(uv, texel, c, false, 16, 2) || BarCrossSection(uv, texel, c, false, 4, 1) ||
             (chroma >= 0.2 && BarCrossSection(uv, texel, c, true, 8, 1))))
        {
            Mask[id.xy] = 0;
            return;
        }
        // A sustained mean slope is a solid boundary. Small or incoherent
        // normal-map details can be reconsidered by the cleanup pass.
        Mask[id.xy] = glass ? 1 : (bevel && length(meanNormal) >= 0.35 ? 0 : 0.25);
    }
    else
    {
        // Without normal evidence, use a conservative neutral-glass selector.
        Mask[id.xy] = glass && (chroma < 0.2 || (warmGrain && backlit)) ? 1 : 0.25;
    }
}
