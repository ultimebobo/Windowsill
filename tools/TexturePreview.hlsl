// Decode the loaded DDS into an RGBA texture for the aperture editor.

Texture2D<float4> Source : register(t0);
RWTexture2D<float4> Target : register(u0);
// Copy the source RGB into an opaque preview pixel.
[numthreads(8, 8, 1)]
void Main(uint3 p : SV_DispatchThreadID)
{
    uint width, height;
    Target.GetDimensions(width, height);
    if (p.x < width && p.y < height)
    {
        Target[p.xy] = float4(Source.Load(int3(p.xy, 0)).rgb, 1);
    }
}

// Preserve all authored channels for offline material-evidence inspection.
[numthreads(8, 8, 1)]
void Channels(uint3 p : SV_DispatchThreadID)
{
    uint width, height;
    Target.GetDimensions(width, height);
    if (p.x < width && p.y < height)
    {
        Target[p.xy] = Source.Load(int3(p.xy, 0));
    }
}
