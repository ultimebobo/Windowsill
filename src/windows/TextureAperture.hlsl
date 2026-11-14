// Classify the loaded window material into glass and opaque regions.
// Ignore alpha because Skyrim also uses it for specularity on opaque windows.

Texture2D<float4> Color : register(t0);
Texture2D<float4> Normals : register(t1);
Texture2D<float> CandidateMask : register(t2);
Texture2D<float4> EnvironmentMask : register(t3);
Texture2D<uint> AtlasEvidence : register(t4);
Texture2D<float4> Glow : register(t5);
Texture2D<float4> MaterialMask : register(t6);
RWTexture2D<float> Mask : register(u0);
RWTexture2D<uint> AtlasDecision : register(u1);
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
groupshared uint ReflectionSum[64];
groupshared uint2 WideReflectionEdges[64];
groupshared uint4 MaterialPopulations[64];
groupshared uint2 MaterialEdges[64];

static const uint ReflectionMask = 1;
static const uint CoolGlass = 2;
static const uint WarmGlass = 3;
static const uint AlignedGlow = 4;
static const uint TexturedGlow = 5;
static const uint BrightReflectionMask = 6;
static const uint AlignedMaterialMask = 7;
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

// Choose which material evidence is reliable enough to classify the atlas.
[numthreads(64, 1, 1)]
void ClassifyAtlas(uint lane : SV_GroupIndex)
{
    uint bright = 0;
    uint dark = 0;
    uint boundaries = 0;
    uint aligned = 0;
    uint reflectionSum = 0;
    uint2 wideReflectionEdges = 0;
    uint4 colors = 0;
    uint4 glow = 0;
    uint2 glowDetail = 0;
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
                [unroll]
                for (uint side = 0; side < 4; ++side)
                {
                    float2 neighbor = uv + directions[side] * glowStep;
                    if (GlowAt(neighbor) < intensity * 0.35)
                    {
                        ++glow.z;
                        glow.w += diffuse - Light(At(neighbor)) > 4.0 / 255;
                    }
                }
            }
            if (HasNormal && (intensity >= 12.0 / 255 || intensity < 4.0 / 255))
            {
                bool textured = color.g >= color.r - 2.0 / 255 && NormalDetail(uv, glowStep) >= 6.0 / 255;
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
        }
    }
    // A highlight on a shutter can be brighter than the glass. Its surrounding
    // material remains warm even beyond the width of the highlight.
    bool woodHighlight = color.r - color.b > 6.0 / 255 && warmSurround > 9.0 * 3 / 255;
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

// Use broad glow support to find glass material when the fine emissive pattern
// is unreliable. Let the diffuse and normals decide the individual boundaries.
float TexturedGlowCandidate(float2 uv, float2 texel)
{
    float3 center = At(uv);
    float3 color = 0;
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
            color += At(uv + direction * texel * 2);
            detail += NormalDetail(uv + direction * texel * 3, texel);
            nearbyLight += Light(At(uv + direction * texel * 4));
            nearbyGlow += GlowAt(uv + direction * texel * 7);
        }
    }
    const float byteSum = 9.0 / 255;
    bool glassTint = color.g >= color.r - 2 * byteSum && color.g >= color.b - byteSum;
    if (!glassTint || Light(center) < min(12.0 / 255, nearbyLight * (0.23 / 9)))
    {
        return 0;
    }
    if (detail >= (nearbyGlow >= 12 * byteSum ? 3 : 7) * byteSum)
    {
        return 1;
    }
    // A smooth insert in decorated glass shares its tint. It also has glass
    // relief in the surrounding area, unlike a flat atlas matte.
    if (center.g >= center.r && Light(center) >= 20.0 / 255)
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

// Check whether a region is substantial or reaches the atlas edge.
bool SubstantialRegion(uint2 pixel, uint2 dimensions, bool glass, uint areaLimit)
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
    // Discovery changes the queue length; traverse it dynamically.
    [loop]
    for (uint head = 0; head < count; ++head)
    {
        uint2 current = uint2(visited[head] % dimensions.x, visited[head] / dimensions.x);
        if (any(current == 0) || any(current + 1 == dimensions))
        {
            return true;
        }
        [loop]
        for (uint direction = 0; direction < directions; ++direction)
        {
            uint2 next = uint2(int2(current) + neighbors[direction]);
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
                if (count == areaLimit)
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

// Restore uncertain flecks enclosed by glass in both directions. Stop at a
// confirmed frame or a texture edge so the repair cannot bridge leading.
bool EnclosedFleck(int2 pixel)
{
    const int2 directions[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    [loop]
    for (int side = 0; side < 4; ++side)
    {
        float sample = 0.25;
        [loop]
        for (int distance = 1; distance <= 8 && sample > 0 && sample < 0.5; ++distance)
        {
            sample = CandidateMask.Load(int3(pixel + directions[side] * distance, 0));
        }
        if (sample < 0.5)
        {
            return false;
        }
    }
    return true;
}

// Classify each texel, then refine the candidate mask in a second dispatch.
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
        if (atlas)
        {
            if (candidate > 0 && candidate < 0.5)
            {
                Mask[id.xy] = EnclosedFleck(int2(id.xy)) ? 1 : 0;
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
        else
        {
            glass = PaletteGlass(atlas, uv, texel);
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
