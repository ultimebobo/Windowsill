// Verify offline diagnostic decoding, packed UV statistics, and before/after geometry comparisons.
import test from 'node:test';
import assert from 'node:assert/strict';
import {decodeHalf, parseSceneryReplay, inspectSceneryReplay} from '../tools/lib/scenery-replay.mjs';

// Encode one tagged archive record exactly as the native capture writer does.
function chunk(tag, payload) {
  const header = Buffer.alloc(8);
  header.write(tag);
  header.writeUInt32LE(payload.length, 4);
  return Buffer.concat([ header, payload ]);
}

// Encode numeric test fields in Windows little-endian order.
function integers(...values) {
  const bytes = Buffer.alloc(values.length * 4);
  values.forEach((value, i) => bytes.writeUInt32LE(value, i * 4));
  return bytes;
}

// Supply one captured triangle with two varying half precision UV coordinates.
function fixture() {
  const vertices = Buffer.alloc(3 * 20);
  for (let i = 0; i < 3; ++i) {
    vertices.writeFloatLE(i, i * 20);
    vertices.writeFloatLE(2 * i, i * 20 + 4);
    vertices.writeUInt16LE(i === 1 ? 0x3c00 : 0, i * 20 + 16);
    vertices.writeUInt16LE(i === 2 ? 0x3c00 : 0, i * 20 + 18);
  }
  const indices = Buffer.from([ 0, 0, 1, 0, 2, 0 ]);
  const constants = Buffer.alloc(16);
  constants.writeFloatLE(2);
  const layout = integers(20, 16, 0, 0, 0, 3, 3, 3, 1, 0, 0, 1, 1, 1, 0);
  const descriptor = Buffer.alloc(8);
  descriptor.writeBigUInt64LE(0x300000000405n);
  const draw = Buffer.concat([
    integers(1, 1, 2, 1, 0, 0), descriptor, layout, constants, integers(1, 0, 3),
    Buffer.from('terrain fixture')
  ]);
  const changed = Buffer.from(vertices);
  changed.writeFloatLE(100);
  return Buffer.concat([
    Buffer.from('WSREPLAY'), integers(1), chunk('SCHM', Buffer.from('paramsBytes 16\nuvTransform 0\n')),
    chunk('BUFF', Buffer.concat([ integers(1), vertices ])),
    chunk('BUFF', Buffer.concat([ integers(2), indices ])),
    chunk('BUFF', Buffer.concat([ integers(3), changed ])), chunk('WIND', integers(1, 64, 32, 0, 0, 64, 32)),
    chunk('DRAW', draw), chunk('PAIR', integers(1, 2, 3, 2))
  ]);
}

test('packed UV values retain signs, small values and exceptional encodings', () => {
  assert.equal(decodeHalf(0x3c00), 1);
  assert.equal(decodeHalf(0xc000), -2);
  assert.equal(decodeHalf(1), 2 ** -24);
  assert.equal(decodeHalf(0x7c00), Infinity);
  assert.ok(Number.isNaN(decodeHalf(0x7e00)));
});

test('scenery report measures referenced triangles and detects rewritten positions', () => {
  const archive = parseSceneryReplay(fixture());
  const report = inspectSceneryReplay(archive);
  assert.equal(report.drawCount, 1);
  assert.equal(report.meshes[0].statistics.triangles, 1);
  assert.equal(report.meshes[0].statistics.degenerateUVTriangles, 0);
  assert.deepEqual(report.meshes[0].statistics.uvMin, [ 0, 0 ]);
  assert.deepEqual(report.meshes[0].statistics.uvMax, [ 1, 1 ]);
  assert.equal(report.comparisons[1].equal, false);
  assert.equal(report.comparisons[2].equal, true);
  assert.deepEqual(report.windows[0].scissor, [ 0, 0, 64, 32 ]);
});

test('incomplete GPU records and absent draw schemas fail before parsing payloads', () => {
  const valid = fixture();
  assert.throws(() => parseSceneryReplay(valid.subarray(0, valid.length - 1)), /Truncated/);
  assert.throws(() => parseSceneryReplay(Buffer.from('WSREPLAY')), /Truncated/);
  assert.throws(() => parseSceneryReplay(
                    Buffer.concat([ Buffer.from('WSREPLAY'), integers(1), chunk('DRAW', Buffer.alloc(96)) ])),
                /schema missing/);
});

test('layered terrain preserves all six diffuse and normal slots', () => {
  const layers = Buffer.alloc(68);
  layers.writeUInt32LE(1);
  layers.writeUInt32LE(17, 4);
  layers.writeUInt32LE(23, 48);
  [1, 1, 0, 32].forEach((value, i) => layers.writeFloatLE(value, 52 + i * 4));
  const archive = parseSceneryReplay(Buffer.concat([ fixture(), chunk('LAND', layers) ]));
  const material = archive.landscapes.get(1);
  assert.deepEqual(material.flags, [ 1, 1, 0, 32 ]);
  assert.equal(material.textures[0], 17);
  assert.equal(material.textures[11], 23);
  assert.deepEqual(material.textures.slice(1, 11), Array(10).fill(0));
});

test('projected surfaces retain noise, diffuse and both normal maps in native order', () => {
  const archive =
      parseSceneryReplay(Buffer.concat([ fixture(), chunk('PROJ', integers(1, 21, 22, 23, 24)) ]));
  assert.deepEqual(archive.coatings.get(1), [ 21, 22, 23, 24 ]);
  assert.throws(() => parseSceneryReplay(Buffer.concat([ fixture(), chunk('PROJ', integers(1, 21)) ])),
                /Truncated/);
});
