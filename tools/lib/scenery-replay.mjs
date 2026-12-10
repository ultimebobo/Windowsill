// Decode bounded scenery GPU archives and measure the bytes actually submitted to the renderer.
import {createHash} from 'node:crypto';

// Reject incomplete records before any numeric field or resource payload is consumed.
function requireBytes(buffer, offset, length) {
  if (offset < 0 || length < 0 || offset + length > buffer.length) {
    throw new Error('Truncated scenery replay');
  }
}

// Read the packed half precision UV values used by the production input layout.
export function decodeHalf(value) {
  const sign = value & 0x8000 ? -1 : 1;
  const exponent = (value >>> 10) & 31;
  const fraction = value & 1023;
  if (exponent === 31)
    return fraction ? NaN : sign * Infinity;
  return sign * (exponent ? 2 ** (exponent - 15) * (1 + fraction / 1024) : fraction / 2 ** 24);
}

// Recover resource payloads, per-window draw constants, visible ranges and capture/render pairs.
export function parseSceneryReplay(buffer) {
  requireBytes(buffer, 0, 12);
  if (buffer.toString('ascii', 0, 8) !== 'WSREPLAY' || buffer.readUInt32LE(8) !== 1) {
    throw new Error('Unsupported scenery replay');
  }
  const result = {
    schema : {},
    buffers : new Map(),
    textures : new Map(),
    landscapes : new Map(),
    coatings : new Map(),
    windows : [],
    draws : [],
    pairs : []
  };
  for (let offset = 12; offset < buffer.length;) {
    requireBytes(buffer, offset, 8);
    const tag = buffer.toString('ascii', offset, offset + 4);
    const length = buffer.readUInt32LE(offset + 4);
    requireBytes(buffer, offset + 8, length);
    const record = buffer.subarray(offset + 8, offset + 8 + length);
    offset += 8 + length;
    if (tag === 'SCHM') {
      result.schema = Object.fromEntries(record.toString().trim().split('\n').map(line => {
        const [name, value] = line.split(' ');
        return [ name, Number(value) ];
      }));
    } else if (tag === 'BUFF') {
      requireBytes(record, 0, 4);
      result.buffers.set(record.readUInt32LE(0), record.subarray(4));
    } else if (tag === 'TEX2') {
      requireBytes(record, 0, 52);
      const values = Array.from({length : 11}, (_, i) => record.readUInt32LE(4 + i * 4));
      const [width, height, mipLevels, arraySize, format] = values;
      const texture =
          {width, height, mipLevels, arraySize, format, viewFormat : record.readUInt32LE(48), mips : []};
      let mipOffset = 52;
      for (let mip = 0; mip < mipLevels; ++mip) {
        requireBytes(record, mipOffset, 8);
        const pitch = record.readUInt32LE(mipOffset), rows = record.readUInt32LE(mipOffset + 4);
        const size = pitch * rows;
        requireBytes(record, mipOffset + 8, size);
        texture.mips.push({pitch, rows, pixels : record.subarray(mipOffset + 8, mipOffset + 8 + size)});
        mipOffset += 8 + size;
      }
      if (mipOffset !== record.length)
        throw new Error('Invalid scenery texture length');
      result.textures.set(record.readUInt32LE(0), texture);
    } else if (tag === 'LAND') {
      requireBytes(record, 0, 68);
      result.landscapes.set(record.readUInt32LE(0), {
        textures : Array.from({length : 12}, (_, i) => record.readUInt32LE(4 + i * 4)),
        flags : Array.from({length : 4}, (_, i) => record.readFloatLE(52 + i * 4))
      });
    } else if (tag === 'PROJ') {
      requireBytes(record, 0, 20);
      result.coatings.set(record.readUInt32LE(0),
                          Array.from({length : 4}, (_, i) => record.readUInt32LE(4 + i * 4)));
    } else if (tag === 'WIND') {
      requireBytes(record, 0, 28);
      const values = Array.from({length : 7}, (_, i) => record.readInt32LE(i * 4));
      result.windows.push({id : values[0], width : values[1], height : values[2], scissor : values.slice(3)});
    } else if (tag === 'PAIR') {
      requireBytes(record, 0, 16);
      result.pairs.push(Array.from({length : 4}, (_, i) => record.readUInt32LE(i * 4)));
    } else if (tag === 'DRAW') {
      const constantsOffset = 92;
      const constantsEnd = constantsOffset + result.schema.paramsBytes;
      if (!Number.isInteger(constantsEnd))
        throw new Error('Scenery schema missing before draw');
      requireBytes(record, 0, constantsEnd + 4);
      const ids = Array.from({length : 6}, (_, i) => record.readUInt32LE(i * 4));
      const layout = Array.from({length : 15}, (_, i) => record.readUInt32LE(32 + i * 4));
      const names = [
        'stride', 'uvOffset', 'colorOffset', 'normalOffset', 'landOffset', 'vertexCount', 'indexCount',
        'clampMode', 'hasUV', 'hasColor', 'hasNormal', 'fullPrecision', 'distant', 'landscape',
        'cullBackFaces'
      ];
      const rangeCount = record.readUInt32LE(constantsEnd);
      requireBytes(record, constantsEnd + 4, rangeCount * 8);
      const ranges =
          Array.from({length : rangeCount}, (_, i) => ({
                                              first : record.readUInt32LE(constantsEnd + 4 + i * 8),
                                              count : record.readUInt32LE(constantsEnd + 8 + i * 8)
                                            }));
      result.draws.push({
        window : ids[0],
        vertices : ids[1],
        indices : ids[2],
        diffuse : ids[3],
        normal : ids[4],
        noise : ids[5],
        descriptor : record.readBigUInt64LE(24).toString(16),
        ...Object.fromEntries(names.map((name, i) => [name, layout[i]])),
        constants : record.subarray(constantsOffset, constantsEnd),
        ranges,
        description : record.toString('utf8', constantsEnd + 4 + rangeCount * 8)
      });
    }
  }
  return result;
}

// Measure only vertices referenced by the retained visible triangle ranges.
function meshStatistics(archive, draw) {
  const vertices = archive.buffers.get(draw.vertices), indices = archive.buffers.get(draw.indices);
  if (!vertices || !indices || draw.stride < 12)
    return {invalid : 'missing buffers or layout'};
  const used = new Set();
  let triangles = 0, degenerateUVTriangles = 0, invalidIndices = 0;
  const uv = index => [decodeHalf(vertices.readUInt16LE(index * draw.stride + draw.uvOffset)),
                       decodeHalf(vertices.readUInt16LE(index * draw.stride + draw.uvOffset + 2))];
  for (const range of draw.ranges) {
    for (let first = range.first; first + 2 < range.first + range.count; first += 3) {
      if ((first + 3) * 2 > indices.length) {
        ++invalidIndices;
        continue;
      }
      const face = [ 0, 1, 2 ].map(i => indices.readUInt16LE((first + i) * 2));
      if (face.some(i => i >= draw.vertexCount || (i + 1) * draw.stride > vertices.length)) {
        ++invalidIndices;
        continue;
      }
      face.forEach(i => used.add(i));
      ++triangles;
      if (draw.hasUV && draw.uvOffset + 4 <= draw.stride) {
        const [a, b, c] = face.map(uv);
        const area = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1]);
        if (Math.abs(area) < 1e-10)
          ++degenerateUVTriangles;
      }
    }
  }
  const positionMin = [ Infinity, Infinity, Infinity ], positionMax = [ -Infinity, -Infinity, -Infinity ];
  const uvMin = [ Infinity, Infinity ], uvMax = [ -Infinity, -Infinity ];
  let nonFinite = 0;
  for (const index of used) {
    const position = [ 0, 1, 2 ].map(i => vertices.readFloatLE(index * draw.stride + i * 4));
    const coords = draw.hasUV ? uv(index) : [];
    if ([...position, ...coords ].some(value => !Number.isFinite(value)))
      ++nonFinite;
    position.forEach((value, i) => {
      positionMin[i] = Math.min(positionMin[i], value);
      positionMax[i] = Math.max(positionMax[i], value);
    });
    coords.forEach((value, i) => {
      uvMin[i] = Math.min(uvMin[i], value);
      uvMax[i] = Math.max(uvMax[i], value);
    });
  }
  return {
    triangles,
    referencedVertices : used.size,
    invalidIndices,
    nonFinite,
    degenerateUVTriangles,
    positionMin,
    positionMax,
    uvMin,
    uvMax
  };
}

// Summarize texture identities, UV coverage, and any geometry rewritten after the exterior capture.
export function inspectSceneryReplay(archive) {
  const meshes = new Map();
  for (const draw of archive.draws) {
    const key = `${draw.vertices}/${draw.indices}/${draw.diffuse}`;
    if (!meshes.has(key))
      meshes.set(key,
                 {...draw, constants : undefined, windows : [], statistics : meshStatistics(archive, draw)});
    meshes.get(key).windows.push(draw.window);
  }
  const changedBuffers = new Map();
  for (const [liveVertices, liveIndices, originalVertices, originalIndices] of archive.pairs) {
    for (const [live, original] of [[ liveVertices, originalVertices ], [ liveIndices, originalIndices ]]) {
      const before = archive.buffers.get(original), after = archive.buffers.get(live);
      if (!before || !after)
        continue;
      changedBuffers.set(
          live,
          {original, equal : before.equals(after), beforeBytes : before.length, afterBytes : after.length});
    }
  }
  return {
    windows : archive.windows,
    drawCount : archive.draws.length,
    resourceCount : archive.buffers.size + archive.textures.size,
    comparisons : Object.fromEntries(changedBuffers),
    meshes : [...meshes.values() ],
    textures : Object.fromEntries([...archive.textures ].map(
        ([ id, texture ]) => [id, {
          ...texture,
          mips : texture.mips.map(mip => ({
                                    pitch : mip.pitch,
                                    rows : mip.rows,
                                    sha256 : createHash('sha256').update(mip.pixels).digest('hex')
                                  }))
        }]))
  };
}
