// Decode retained mesh attributes and validate their ranges against the captured GPU buffers.
#pragma once
#include "scene/SceneTypes.h"

namespace ws
{
// Validate the vertex and index allocation against the same descriptor used by the game.
inline bool CaptureVertexLayout(unsigned vertices, unsigned indices,
                                const RE::BSGraphics::VertexDesc& descriptor, Draw& draw)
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
    draw.landOffset = descriptor.HasFlag(VertexAttribute::VF_LANDDATA)
                          ? descriptor.GetAttributeOffset(VertexAttribute::VA_LANDDATA)
                          : 0;
    draw.surface.w = draw.hasVertexNormal ? 1.f : 0.f;
    // Skyrim stores float3 positions even when the full-precision flag is absent.
    draw.fullPrecision = true;
    draw.count = indices;
    draw.vertexCount = vertices;
    if (!draw.count || draw.stride < 12 || draw.stride > 256 ||
        (draw.hasUV && draw.uvOffset + 4 > draw.stride) ||
        (draw.hasColor && draw.colorOffset + 4 > draw.stride) ||
        (draw.hasVertexNormal && draw.normalOffset + 4 > draw.stride) ||
        (draw.landOffset && draw.landOffset + 8 > draw.stride))
    {
        return false;
    }
    D3D11_BUFFER_DESC vertexBuffer{}, indexBuffer{};
    draw.vertices->GetDesc(&vertexBuffer);
    draw.indices->GetDesc(&indexBuffer);
    return draw.count <= indexBuffer.ByteWidth / 2 && vertices <= vertexBuffer.ByteWidth / draw.stride;
}
} // namespace ws
