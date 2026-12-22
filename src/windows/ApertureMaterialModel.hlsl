// Evaluate shared material rules using bounded source features and source-relative neighbor samples.
ByteAddressBuffer Evidence : register(t0);
struct DecisionNode
{
    uint feature;
    float value;
    uint left;
    uint right;
};
StructuredBuffer<DecisionNode> Nodes : register(t1);
StructuredBuffer<uint> Roots : register(t2);
RWTexture2D<float> Mask : register(u0);
cbuffer Parameters : register(b0)
{
    uint Width, Height, TreeCount, FirstRow;
};

// Read one quantized source statistic from the packed material buffer.
uint StoredFeature(uint pixel, uint feature)
{
    uint address = pixel * 72 + feature;
    uint word = Evidence.Load(address & ~3u);
    return (word >> ((address & 3) * 8)) & 255;
}

// Fetch fine neighboring material cues without storing eight duplicate source patches per pixel.
uint MaterialFeature(uint2 pixel, uint feature)
{
    if (feature < 67)
    {
        return StoredFeature(pixel.y * Width + pixel.x, feature);
    }
    uint position = (feature - 67) / 8, channel = (feature - 67) % 8;
    const int2 offsets[8] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1),
                             int2(-3, 0), int2(3, 0), int2(0, -3), int2(0, 3)};
    const uint channels[8] = {0, 1, 2, 67, 68, 10, 11, 13};
    int2 neighbor = clamp(int2(pixel) + offsets[position], int2(0, 0), int2(Width, Height) - 1);
    return StoredFeature(neighbor.y * Width + neighbor.x, channels[channel]);
}

// Sum the learned image-feature decisions and classify the glass logit at its shared zero threshold.
[numthreads(8, 8, 1)] void ClassifyMaterial(uint3 id : SV_DispatchThreadID)
{
    id.y += FirstRow;
    if (id.x >= Width || id.y >= Height)
    {
        return;
    }
    float score = 0;
    for (uint tree = 0; tree < TreeCount; ++tree)
    {
        uint index = Roots[tree];
        for (uint depth = 0; depth < 16; ++depth)
        {
            DecisionNode node = Nodes[index];
            if (node.feature == 0xffffffff)
            {
                score += node.value;
                break;
            }
            index = MaterialFeature(id.xy, node.feature) <= node.value ? node.left : node.right;
        }
    }
    Mask[id.xy] = score >= 0;
}
