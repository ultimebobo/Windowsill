// Verify generic material binding discovery, including nonstandard companion names and malformed records.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {nifTextureSets, MaterialBindings} from '../tools/lib/nif-textures.mjs';

// Build a complete shader texture-set record with arbitrary surrounding binary bytes.
function textureSet(textures) {
  const count = Buffer.alloc(4);
  count.writeUInt32LE(9);
  const strings = Array.from({length : 9}, (_, index) => {
    const value = Buffer.from(textures[index] ?? ''), length = Buffer.alloc(4);
    length.writeUInt32LE(value.length);
    return Buffer.concat([ length, value ]);
  });
  return Buffer.concat([ Buffer.from([ 0, 255, 3 ]), count, ...strings, Buffer.from([ 17, 0 ]) ]);
}

test('material records retain authored aliases and normalize DDS paths', () => {
  const bytes = textureSet([
    'Architecture\\Window.dds', 'textures/shared/relief.dds', 'textures/shared/lighting.dds', '', '',
    'textures/shared/reflection.dds'
  ]);
  const [record] = nifTextureSets(bytes);
  assert.equal(record[0], 'textures/architecture/window.dds');
  assert.equal(record[1], 'textures/shared/relief.dds');
  assert.equal(record[2], 'textures/shared/lighting.dds');
  assert.equal(record[5], 'textures/shared/reflection.dds');
});

test('partial records and nontexture binary strings never become material bindings', () => {
  const complete = textureSet([ 'textures/window.dds', 'textures/normal.dds' ]);
  assert.deepEqual(nifTextureSets(complete.subarray(0, complete.length - 10)), []);
  assert.deepEqual(nifTextureSets(textureSet([ 'textures/window.dds', '../outside.dds' ])), []);
  assert.deepEqual(nifTextureSets(textureSet([ 'textures/window.dds', 'not a texture' ])), []);
  assert.deepEqual(nifTextureSets(complete, new Set([ 'textures/another.dds' ])), []);
});

test('material discovery resolves shared maps and preserves distinct bound variants', () => {
  const root = fs.mkdtempSync(path.join(os.tmpdir(), 'windowsill-materials-'));
  try {
    for (const name of ['textures/window.dds', 'textures/shared/relief.dds', 'textures/shared/lighting.dds',
                        'textures/shared/reflection.dds']) {
      fs.mkdirSync(path.dirname(path.join(root, name)), {recursive : true});
      fs.writeFileSync(path.join(root, name), 'fixture');
    }
    fs.mkdirSync(path.join(root, 'meshes'));
    fs.writeFileSync(path.join(root, 'meshes/material.nif'), Buffer.concat([
      textureSet([ 'textures/window.dds', 'textures/shared/relief.dds', 'textures/shared/lighting.dds' ]),
      textureSet([
        'textures/window.dds', 'textures/shared/relief.dds', '', '', '', 'textures/shared/reflection.dds'
      ]),
    ]));
    const index = new MaterialBindings([ root ], [ 'textures/window.dds' ]);
    const variants = index.variants({texture : 'textures/window.dds', root});
    assert.equal(variants.length, 2);
    assert.equal(variants[0].normal.texture, 'textures/shared/relief.dds');
    assert.equal(variants[0].glow.texture, 'textures/shared/lighting.dds');
    assert.equal(variants[1].environmentMask.texture, 'textures/shared/reflection.dds');
    assert.deepEqual(index.variants({texture : 'textures/window.dds', root : root + '-another'}), []);
  } finally {
    fs.rmSync(root, {recursive : true, force : true});
  }
});
