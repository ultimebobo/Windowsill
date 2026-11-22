// Exercise the standalone editor model, local API, and native DDS helper.
import test from 'node:test';
import assert from 'node:assert/strict';
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import {once} from 'node:events';
import http from 'node:http';
import {projectRoot} from '../tools/lib/project.mjs';
import {temporaryWorkspace, writeFixture, singleAssetBsa} from './support/tool-fixtures.mjs';
import {
  assetPath,
  encodeRows,
  decodeRows,
  serializeMask,
  mergeMask,
  findProfile,
  readMask,
  compareMasks,
  MaskHistory,
  sections
} from '../tools/aperture-editor/model.mjs';
import {discoverTextures, readAsset} from '../tools/aperture-editor/assets.mjs';
import {EditorService, defaultHelper, textureOperation} from '../tools/aperture-editor/service.mjs';
import {createEditorServer} from '../tools/aperture-editor.mjs';
import {reviewedApertureCoverage} from './fixtures/ReviewedApertureCoverage.mjs';
import {apertureMaterialLandmarks} from './fixtures/ApertureMaterialLandmarks.mjs';
import {stainedGlassMaterials} from './fixtures/StainedGlassMaterials.mjs';
import {nativeValidationMask} from '../tools/validate-apertures.mjs';
const workspace = temporaryWorkspace(projectRoot);
const originalDigest = 'a'.repeat(64);
const replacementDigest = 'b'.repeat(64);
// Create an uncompressed DDS with optional per-pixel colors for native helper tests.
function dds(width = 16, height = 8, pixel = () => [90, 170, 210, 255]) {
  const body = Buffer.alloc(128 + width * height * 4);
  body.write('DDS ');
  body.writeUInt32LE(124, 4);
  body.writeUInt32LE(0x100f, 8);
  body.writeUInt32LE(height, 12);
  body.writeUInt32LE(width, 16);
  body.writeUInt32LE(width * 4, 20);
  body.writeUInt32LE(32, 76);
  body.writeUInt32LE(0x41, 80);
  body.writeUInt32LE(32, 88);
  [0xff, 0xff00, 0xff0000, 0xff000000].forEach((mask, i) => body.writeUInt32LE(mask, 92 + i * 4));
  body.writeUInt32LE(0x1000, 108);
  for (let y = 0; y < height; y++)
    for (let x = 0; x < width; x++)
      body.set(pixel(x, y), 128 + (y * width + x) * 4);
  return body;
}

test('editor loads mesh-bound material aliases before suffix companions', async () => {
  const directory = path.join(workspace, 'bound-material-source');
  const diffuse = dds(), normal = dds(16, 8, () => [128, 128, 255, 17]);
  writeFixture(directory, 'textures/architecture/pane/window.dds', diffuse);
  writeFixture(directory, 'textures/shared/normal.dds', normal);
  writeFixture(directory, 'textures/architecture/pane/window_n.dds', dds());
  const slots = ['architecture/pane/window.dds', 'shared/normal.dds', '', '', '', '', '', '', ''];
  const count = Buffer.alloc(4);
  count.writeUInt32LE(9);
  const record = Buffer.concat([count, ...slots.flatMap(slot => {
    const text = Buffer.from(slot), size = Buffer.alloc(4);
    size.writeUInt32LE(text.length);
    return [size, text];
  })]);
  writeFixture(directory, 'meshes/architecture/window.nif', record);
  const service = new EditorService({sources: [directory], output: path.join(workspace, 'binding-profiles')});
  service.scan();
  const entry = service.entries.find(candidate => candidate.texture === 'textures/architecture/pane/window.dds');
  assert(entry);
  const loaded = await service.load(entry.id);
  assert.deepEqual(loaded.normal, normal, 'The preview must use the mesh-bound normal map');
});
test('pixel masks preserve single pixels, holes, empty masks, non-square images and fragmented rows', () => {
  for (const [w, h] of [[ 16, 8 ], [ 8192, 1 ], [ 1, 16 ]]) {
    const mask = new Uint8Array(w * h);
    for (let i = 0; i < mask.length; i++)
      mask[i] = i % 2;
    const rows = encodeRows(mask, w, h);
    assert.deepEqual(decodeRows(rows, w, h), mask);
    const text = serializeMask({texture : 'textures/custom/glass.dds', diffuseSHA256 : originalDigest,
                                width : w, height : h, rows});
    assert.ok(text.split('\n').every(line => line.length < 16384));
    assert.deepEqual(readMask(findProfile(text, originalDigest), w, h), mask);
  }
  assert.deepEqual(decodeRows([], 3, 2), new Uint8Array(6));
  assert.throws(() => decodeRows([ [ 0, 2, 1 ] ], 3, 2), /Invalid/);
  assert.throws(() => decodeRows([ [ 2, 0, 1 ] ], 3, 2), /Invalid/);
  assert.throws(() => assetPath('textures/../escape.dds'), /game-relative/);
});
test('saving updates only the matching scope and preserves specific precedence and unrelated profiles', () => {
  const old =
      `; Header\n[textures/custom/glass.dds]\nDiffuseSHA256=${originalDigest}\nModel=meshes/a.nif\nSize=16\nPolygon=0,0 16,0 16,16\n\n` +
      `[textures/custom/glass.dds]\nDiffuseSHA256=${originalDigest}\nSize=16\nGlassOnly=1\n\n` +
      '[textures/other.dds]\nGlassOnly=1\n';
  const profile = {texture : 'textures/custom/glass.dds', diffuseSHA256 : originalDigest,
                   width : 16, height : 8, rows : [ [ 0, 0, 1 ] ]};
  const text = mergeMask(old, profile), parsed = sections(text);
  assert.equal(parsed.length, 3);
  assert.match(parsed[0].text, /Model=meshes\/a.nif/);
  assert.match(parsed[1].text, /MaskSize=16,8/);
  assert.match(text, /\[textures\/other.dds\]\nGlassOnly=1/);
  const scoped = mergeMask(text, {...profile, model : 'meshes/a.nif'});
  assert.match(sections(scoped)[0].text, /Model=meshes\/a.nif/);
  assert.equal(sections(mergeMask(scoped, profile)).length, 3);
  const replacement = mergeMask(scoped, {...profile, diffuseSHA256 : replacementDigest, rows : []});
  assert.equal(sections(replacement).length, 4);
  assert.equal(readMask(findProfile(replacement, originalDigest), 16, 8)[0], 1);
  assert.equal(readMask(findProfile(replacement, replacementDigest), 16, 8)[0], 0);
});
test('editor import accepts runtime whitespace, inline comments and space-separated polygon coordinates', () => {
  const text =
      ` ; header\n [ Textures/Custom/Glass.dds ] ; material\n DiffuseSHA256 = ${originalDigest.toUpperCase()} ; DDS\n` +
      ' Size = 16 ; UV size\n Polygon = 0, 0  8, 0  8, 16  0, 16 ; left half\n';
  const mask = readMask(findProfile(text, originalDigest), 16, 8);
  assert.equal(mask.reduce((a, b) => a + b), 64);
  const merged = mergeMask(text, {texture : 'textures/renamed.dds', diffuseSHA256 : originalDigest,
                                  width : 16, height : 8, rows : []});
  assert.equal(sections(merged).length, 1);
  assert.deepEqual(readMask(findProfile(merged, originalDigest), 16, 8), new Uint8Array(128));
});
test('brush strokes interpolate skipped events; erase, undo, redo and redo invalidation retain pixel values',
     () => {
       const history = new MaskHistory(16, 8);
       history.begin();
       history.line({x : 0, y : 0}, {x : 15, y : 7}, 1);
       history.end();
       const painted = history.pixels.slice();
       assert.equal(painted.reduce((a, b) => a + b), 16);
       history.undo();
       assert.ok(history.pixels.every(p => !p));
       history.redo();
       assert.deepEqual(history.pixels, painted);
       history.begin();
       history.paint(0, 0, 0);
       history.end();
       assert.equal(history.pixels[0], 0);
       history.undo();
       assert.equal(history.pixels[0], 1);
       history.begin();
       history.paint(15, 0, 1, 1);
       history.end();
       assert.equal(history.redoStack.length, 0);
       history.replace(new Uint8Array(128));
       history.undo();
       assert.equal(history.pixels[15], 1);
       history.rectangle({x : -10, y : -10}, {x : 1, y : 1}, 1);
       assert.equal(history.pixels[16], 1);
       history.undo();
       assert.equal(history.pixels[16], 0);
     });
test('fill turns a traced panel into an aperture without crossing its contour or other panels', () => {
  const history = new MaskHistory(13, 8);
  history.begin();
  for (const left of [1, 7]) {
    const corners = [{x : left, y : 1}, {x : left + 4, y : 1},
                     {x : left + 4, y : 6}, {x : left, y : 6}];
    for (let index = 0; index < corners.length; index++)
      history.line(corners[index], corners[(index + 1) % corners.length], 1);
  }
  history.end();
  const contour = history.pixels.slice();
  assert.equal(history.fill(3, 3), true);
  const filled = history.pixels.slice();
  for (let y = 0; y < history.height; y++)
    for (let x = 0; x < history.width; x++)
      assert.equal(filled[y * history.width + x],
                   contour[y * history.width + x] || Number(x > 1 && x < 5 && y > 1 && y < 6));
  assert.equal(history.undoStack.length, 2);
  history.undo();
  assert.deepEqual(history.pixels, contour);
  history.redo();
  assert.deepEqual(history.pixels, filled);
  const text = serializeMask({texture : 'textures/custom/window.dds', diffuseSHA256 : originalDigest,
                              width : history.width, height : history.height,
                              rows : encodeRows(filled, history.width, history.height)});
  assert.deepEqual(readMask(findProfile(text, originalDigest), history.width, history.height), filled);
});

test('fill respects diagonal contours and preserves enclosed unconnected holes', () => {
  const history = new MaskHistory(9, 9);
  history.begin();
  const corners = [{x : 4, y : 0}, {x : 8, y : 4}, {x : 4, y : 8}, {x : 0, y : 4}];
  for (let index = 0; index < corners.length; index++)
    history.line(corners[index], corners[(index + 1) % corners.length], 1);
  for (const point of [{x : 4, y : 3}, {x : 3, y : 4}, {x : 5, y : 4}, {x : 4, y : 5}])
    history.paint(point.x, point.y, 1);
  history.end();
  const contour = history.pixels.slice();
  assert.equal(history.fill(4, 2), true);
  for (let y = 0; y < 9; y++)
    for (let x = 0; x < 9; x++)
      assert.equal(history.pixels[y * 9 + x],
                   Number(Math.abs(x - 4) + Math.abs(y - 4) <= 4 && (x !== 4 || y !== 4)));
  history.undo();
  assert.deepEqual(history.pixels, contour);
});

test('fill clips to non-square texture edges and never wraps between rows', () => {
  for (const [width, height] of [[7, 3], [1, 8], [8, 1]]) {
    const history = new MaskHistory(width, height);
    assert.equal(history.fill(width - 1, height - 1), true);
    assert.ok(history.pixels.every(pixel => pixel === 1));
    history.undo();
    assert.ok(history.pixels.every(pixel => pixel === 0));
  }
  const history = new MaskHistory(4, 2, Uint8Array.from([1, 1, 1, 0, 0, 1, 1, 1]));
  history.fill(3, 0);
  assert.equal(history.pixels[4], 0);
});

test('fill no-ops retain redo while a new fill invalidates redo', () => {
  const history = new MaskHistory(5, 3);
  history.rectangle({x : 2, y : 0}, {x : 2, y : 2}, 1);
  history.fill(0, 0);
  history.undo();
  for (const [x, y] of [[2, 0], [-1, 0], [5, 0], [0, -1], [0, 3], [.5, 0], [NaN, 0]])
    assert.equal(history.fill(x, y), false);
  assert.equal(history.redoStack.length, 1);
  assert.equal(history.undoStack.length, 1);
  history.fill(4, 1);
  assert.equal(history.redoStack.length, 0);
  assert.equal(history.pixels[0], 0);
  assert.equal(history.pixels[4], 1);
});

test('fill follows a gap in an open contour and reaches the connected exterior', () => {
  const history = new MaskHistory(7, 7);
  history.rectangle({x : 1, y : 1}, {x : 5, y : 5}, 1);
  history.rectangle({x : 2, y : 2}, {x : 4, y : 4}, 0);
  history.rectangle({x : 3, y : 1}, {x : 3, y : 1}, 0);
  const original = history.pixels.slice();
  history.fill(3, 3);
  assert.ok(history.pixels.every(pixel => pixel === 1));
  history.undo();
  assert.deepEqual(history.pixels, original);
});

test('fill traverses atlas-sized regions without recursion and records one compact undo action', () => {
  const history = new MaskHistory(2048, 1024);
  history.fill(1024, 512);
  assert.ok(history.pixels.every(pixel => pixel === 1));
  assert.equal(history.undoStack.length, 1);
  const edit = history.undoStack[0];
  assert.equal(edit.indices.byteLength + edit.values.byteLength, history.pixels.length * 5);
  history.undo();
  assert.ok(history.pixels.every(pixel => pixel === 0));
  history.redo();
  assert.ok(history.pixels.every(pixel => pixel === 1));
});

test('area copies preserve glass and frame, clip at atlas edges, and undo as one edit', () => {
  const source = new MaskHistory(4, 3, Uint8Array.from([ 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0 ]));
  const copied = source.copyArea({left : 1, top : 0, right : 3, bottom : 2});
  assert.equal(copied.width, 2);
  assert.equal(copied.height, 2);
  source.rectangle({x : 1, y : 0}, {x : 2, y : 1}, 0);
  assert.deepEqual([...copied.pixels ], [ 1, 0, 0, 1 ]);

  const destination = new MaskHistory(3, 3, new Uint8Array(9).fill(1));
  const original = destination.pixels.slice();
  assert.equal(destination.pasteArea({x : 2, y : 1}, copied), true);
  assert.deepEqual([...destination.pixels ], [ 1, 1, 1, 1, 1, 1, 1, 1, 0 ]);
  assert.equal(destination.pasteArea({x : 2, y : 1}, copied), false);
  assert.equal(destination.undoStack.length, 1);
  destination.undo();
  assert.deepEqual(destination.pixels, original);
  destination.redo();
  assert.equal(destination.pixels[8], 0);

  assert.equal(destination.pasteArea({x : -1, y : -1}, copied), false);
  assert.equal(destination.pasteArea({x : -1, y : 0}, copied), true);
  assert.deepEqual([...destination.pixels ], [ 0, 1, 1, 1, 1, 1, 1, 1, 0 ]);
});

test('comparison counts false glass and missed glass with detector-resolution sampling', () => {
  const result = compareMasks(Uint8Array.from([ 1, 0, 1, 0 ]), 4, 1, Uint8Array.from([ 1, 0 ]), 2, 1);
  assert.equal(result.iou, 1 / 3);
  assert.equal(result.precision, .5);
  assert.equal(result.recall, .5);
  assert.equal(result.falseGlass, 1);
  assert.equal(result.missedGlass, 1);
});
test('discovery lists compressed BSA and loose variants without requiring extraction or hiding duplicates',
     () => {
       const root = path.join(workspace, 'discovery');
       const fixture = singleAssetBsa({version : 105, compressed : true, body : dds()});
       writeFixture(root, 'textures.bsa', fixture.archive);
       writeFixture(root, 'textures/windows/window.dds', dds());
       writeFixture(root, 'textures/windows/window_n.dds', dds());
       writeFixture(root, 'textures/custom/odd.dds', dds());
       const found = discoverTextures([ root ], [ 'textures/custom/odd.dds' ]);
       assert.equal(found.entries.length, 3);
       assert.equal(found.warnings.length, 0);
       assert.ok(found.entries.every(e => e.candidate));
       assert.deepEqual(readAsset(found.entries.find(e => e.archive)), fixture.body);
       assert.equal(found.entries.filter(e => e.texture === 'textures/windows/window.dds').length, 2);
     });
test('editor uses the selected variant’s environment mask without requiring a normal map',
     {skip : !fs.existsSync(defaultHelper)}, async () => {
       const root = path.join(workspace, 'environment-mask');
       const replacement = path.join(workspace, 'without-environment-mask');
       const width = 128, height = 128;
       // The panes are dark in diffuse and surrounded by a dark frame and bright wood.
       const isGlass = (x, y) => x >= 36 && x < 92 && y >= 22 && y < 106 && (x < 62 || x >= 66);
       const rgba = value => [value, value, value, 255];
       const diffuse = dds(width, height, (x, y) => rgba(isGlass(x, y) ? 18 : x < 31 || x >= 97 ? 100 : 2));
       const environmentMask = dds(width, height, (x, y) => rgba(isGlass(x, y) ? 30 + y : 0));
       writeFixture(root, 'textures/custom/window.dds', diffuse);
       writeFixture(root, 'textures/custom/window_EM.dds', environmentMask);
       writeFixture(replacement, 'textures/custom/window.dds', diffuse);
       const service = new EditorService({sources : [root, replacement]});
       service.scan();
       assert.equal(service.entries.length, 2);
       const [original, other] = service.entries;
       const opened = await service.texture(original.id);
       assert.equal(opened.normal, false);
       assert.equal(opened.environmentMask, true);
       assert.equal((await service.texture(other.id)).environmentMask, false);
       const mask = await service.automatic(original.id);
       assert.equal(mask.pixels[40 * width + 50], 255);
       assert.equal(mask.pixels[40 * width + 64], 0);
       assert.equal(mask.pixels[40 * width + 10], 0);
       const fallback = await service.automatic(other.id);
       assert.notDeepEqual(mask.pixels, fallback.pixels);
       writeFixture(replacement, 'textures/custom/window_em.dds', Buffer.from('invalid DDS'));
       service.scan();
       assert.deepEqual((await service.automatic(other.id)).pixels, fallback.pixels);
     });

test('editor passes a glow map to the native detector and fingerprints it on save',
     {skip : !fs.existsSync(defaultHelper)}, async () => {
       const root = path.join(workspace, 'aligned-glow');
       const output = path.join(workspace, 'glow-profiles');
       const width = 192, height = 128;
       // Gray padding would otherwise be selected by the local diffuse rules.
       const isGlass = (x, y) => x >= 27 && x < 152 && y >= 21 && y < 113 && (x < 83 || x >= 88);
       const grayscale = value => [value, value, value, 255];
       const diffuse = dds(width, height, (x, y) => grayscale(isGlass(x, y) ? 95 : 50));
       const glow = dds(width, height, (x, y) => grayscale(isGlass(x, y) ? 115 : 0));
       writeFixture(root, 'textures/custom/window.dds', diffuse);
       writeFixture(root, 'textures/custom/window_G.dds', glow);
       const service = new EditorService({sources : [root], output});
       service.scan();
       assert.equal(service.entries.length, 1);
       const [{id}] = service.entries;
       const texture = await service.texture(id);
       assert.equal(texture.glow, true);
       const mask = await service.automatic(id);
       assert.equal(mask.pixels[45 * width + 60], 255);
       assert.equal(mask.pixels[45 * width + 85], 0);
       assert.equal(mask.pixels[45 * width + 10], 0);
       const {label} = await service.save({id, width, height, rows : encodeRows(mask.pixels, width, height),
                                          expectedRevision : texture.revision});
       assert.equal(JSON.parse(fs.readFileSync(label)).glowSHA256, crypto.createHash('sha256').update(glow).digest('hex'));
       writeFixture(root, 'textures/custom/window_G.dds', Buffer.from('invalid DDS'));
       service.scan();
       assert.notDeepEqual((await service.automatic(id)).pixels, mask.pixels);
     });

test('editor forwards the selected material mask and records its fingerprint',
     {skip : !fs.existsSync(defaultHelper)}, async () => {
       const root = path.join(workspace, 'material-mask');
       const output = path.join(workspace, 'material-mask-profiles');
       const width = 192, height = 128;
       const gray = value => [value, value, value, 255];
       const inside = (x, y) => x >= 32 && x < 160 && y >= 24 && y < 104;
       const diffuse = dds(width, height, (x, y) => gray(inside(x, y) ? 150 : 60));
       const material = dds(width / 4, height / 4, (x, y) => gray(inside(x * 4, y * 4) ? 120 : 0));
       writeFixture(root, 'textures/custom/window.dds', diffuse);
       writeFixture(root, 'textures/custom/window_M.dds', material);
       const service = new EditorService({sources : [root], output});
       service.scan();
       assert.equal(service.entries.length, 1);
       const [{id}] = service.entries;
       const texture = await service.texture(id);
       assert.equal(texture.materialMask, true);
       const mask = await service.automatic(id);
       assert.equal(mask.pixels[50 * width + 96], 255);
       assert.equal(mask.pixels[50 * width + 16], 0);
       const {label} = await service.save({id, width, height, rows : encodeRows(mask.pixels, width, height),
                                          expectedRevision : texture.revision});
       const digest = crypto.createHash('sha256').update(material).digest('hex');
       assert.equal(JSON.parse(fs.readFileSync(label)).materialMaskSHA256, digest);
     });

test('reviewable auxiliary overlays have zero automatic coverage', {skip : !fs.existsSync(defaultHelper)}, async () => {
  const root = path.join(workspace, 'overlay-textures');
  const output = path.join(workspace, 'overlay-profiles');
  const textures = ['textures/custom/window_g.dds', 'textures/custom/window_mask.dds'];
  for (const texture of textures)
    writeFixture(root, texture, dds(16, 8, () => [180, 180, 180, 255]));
  writeFixture(output, 'SKSE/Plugins/Windowsill.apertures', textures.map(texture => `[${texture}]`).join('\n'));
  const service = new EditorService({sources : [root], output});
  service.scan();
  assert.equal(service.entries.length, textures.length);
  for (const entry of service.entries) {
    const mask = await service.automatic(entry.id);
    assert.deepEqual(mask, {width : 16, height : 8, pixels : Buffer.alloc(128)});
    const nativeMask = await nativeValidationMask(service, entry.id);
    assert.equal(nativeMask.width, 16);
    assert.equal(nativeMask.height, 8);
    assert(nativeMask.pixels.every(value => value === 255), 'Validation must exercise the native generator');
  }
});

test('native shader cache preserves masks and replaces corrupt bytecode',
     {skip: !fs.existsSync(defaultHelper)}, async () => {
  const root = path.join(workspace, 'native-shader-cache');
  writeFixture(root, 'helper.exe', fs.readFileSync(defaultHelper));
  const helper = path.join(root, 'helper.exe');
  const diffuse = dds(32, 16, x => x < 16 ? [128, 128, 128, 255] : [8, 8, 8, 255]);
  const expected = await textureOperation(helper, 'auto', diffuse);
  assert(expected.pixels.some(value => value >= 128) && expected.pixels.some(value => value < 128));
  const directory = path.join(root, 'shader-cache');
  const cacheFile = path.join(directory, fs.readdirSync(directory).find(name => name.startsWith('MakeMask-')));
  fs.writeFileSync(cacheFile, 'corrupted bytecode');
  assert.deepEqual((await textureOperation(helper, 'auto', diffuse)).pixels, expected.pixels);
  assert(fs.statSync(cacheFile).size > 100);
  const modified = fs.statSync(cacheFile).mtimeMs;
  assert.deepEqual((await textureOperation(helper, 'auto', diffuse)).pixels, expected.pixels);
  assert.equal(fs.statSync(cacheFile).mtimeMs, modified, 'Valid compiled bytecode should be reused');
});

// Check the finished mask's topology independently of the GPU cleanup implementation.
function assertCleanApertureTopology(pixels, width, height) {
  const visited = new Uint8Array(pixels.length);
  const queue = new Uint32Array(pixels.length);
  const directions = [[-1, 0], [1, 0], [0, -1], [0, 1], [-1, -1], [1, -1], [-1, 1], [1, 1]];
  for (let seed = 0; seed < pixels.length; seed++) {
    if (visited[seed])
      continue;
    const glass = pixels[seed] >= 128;
    let head = 0, count = 1, hasInterior = false;
    queue[0] = seed;
    visited[seed] = 1;
    while (head < count) {
      const index = queue[head++], x = index % width, y = Math.floor(index / width);
      if (glass && x + 1 < width && y + 1 < height && pixels[index + 1] >= 128 &&
          pixels[index + width] >= 128 && pixels[index + width + 1] >= 128)
        hasInterior = true;
      for (let side = 0; side < (glass ? 4 : 8); side++) {
        const nx = x + directions[side][0], ny = y + directions[side][1];
        if (nx < 0 || ny < 0 || nx >= width || ny >= height)
          continue;
        const next = ny * width + nx;
        if (!visited[next] && (pixels[next] >= 128) === glass) {
          visited[next] = 1;
          queue[count++] = next;
        }
      }
    }
    assert(count > 1, `The finished mask contains an isolated ${glass ? 'glass' : 'opaque'} pixel`);
    if (glass && count <= 64)
      assert(hasInterior, 'The finished mask contains a small one-pixel-wide glass island');
  }
}

// Collect independently reviewed glass regions and their bounds without assuming pane coordinates.
function reviewedPaneRegions(expected, width, height) {
  const visited = new Uint8Array(expected.length), queue = new Uint32Array(expected.length);
  const panes = [];
  for (let seed = 0; seed < expected.length; ++seed) {
    if (visited[seed] || !expected[seed])
      continue;
    let count = 1, head = 0, left = width, right = 0, top = height, bottom = 0;
    queue[0] = seed;
    visited[seed] = 1;
    while (head < count) {
      const index = queue[head++], x = index % width, y = Math.floor(index / width);
      left = Math.min(left, x);
      right = Math.max(right, x);
      top = Math.min(top, y);
      bottom = Math.max(bottom, y);
      for (const [dx, dy] of [[-1, 0], [1, 0], [0, -1], [0, 1]]) {
        const nx = x + dx, ny = y + dy, next = ny * width + nx;
        if (nx >= 0 && nx < width && ny >= 0 && ny < height && !visited[next] && expected[next]) {
          visited[next] = 1;
          queue[count++] = next;
        }
      }
    }
    if (count < 64)
      continue;
    panes.push({pixels : queue.slice(0, count), left, right, top, bottom});
  }
  assert(panes.length > 0, 'The reviewed mask must contain panes');
  return panes;
}

// Check each pane's inner corner regions independently, so a good center cannot hide opaque corners.
function assertPaneCornerCoverage(expected, width, height, mask, minimum) {
  const panes = reviewedPaneRegions(expected, width, height);
  for (const [paneIndex, pane] of panes.entries()) {
    const {pixels, left, right, top, bottom} = pane;
    const paneWidth = right - left + 1, paneHeight = bottom - top + 1;
    // Exclude the immediate traced border, where subpixel contour placement differs.
    const inset = Math.ceil(Math.min(paneWidth, paneHeight) * .05);
    const cornerWidth = Math.ceil(paneWidth * .2), cornerHeight = Math.ceil(paneHeight * .2);
    const corners = Array.from({length : 4}, () => ({pixels : 0, open : 0}));
    for (const index of pixels) {
      const x = index % width, y = Math.floor(index / width);
      if (x < left + inset || x > right - inset || y < top + inset || y > bottom - inset)
        continue;
      const side = x < left + cornerWidth ? 0 : x >= right - cornerWidth + 1 ? 1 : -1;
      const row = y < top + cornerHeight ? 0 : y >= bottom - cornerHeight + 1 ? 1 : -1;
      if (side < 0 || row < 0)
        continue;
      const corner = corners[row * 2 + side];
      const mx = Math.floor((x + .5) * mask.width / width), my = Math.floor((y + .5) * mask.height / height);
      ++corner.pixels;
      corner.open += mask.pixels[my * mask.width + mx] >= 128;
    }
    for (let corner = 0; corner < corners.length; ++corner) {
      const region = corners[corner];
      assert(region.pixels > 0, `Reviewed pane ${paneIndex + 1} must contain four corner regions`);
      assert(region.open / region.pixels >= minimum,
             `Pane ${paneIndex + 1}, corner ${corner + 1} is only ${region.open / region.pixels} open`);
    }
  }
}

// Keep the wood immediately above and below each reviewed rectangular pane opaque.
function assertPaneRailCoverage(expected, width, height, mask, minimum) {
  const panes = reviewedPaneRegions(expected, width, height);
  for (const [paneIndex, pane] of panes.entries()) {
    const {left, right, top, bottom} = pane;
    const inset = Math.ceil((right - left + 1) * .1);
    for (const side of ['top', 'bottom']) {
      let pixels = 0, opaque = 0;
      for (let distance = 1; distance <= 4; ++distance) {
        const y = side === 'top' ? top - distance : bottom + distance;
        if (y < 0 || y >= height)
          continue;
        for (let x = left + inset; x <= right - inset; ++x) {
          if (expected[y * width + x])
            continue;
          const mx = Math.floor((x + .5) * mask.width / width);
          const my = Math.floor((y + .5) * mask.height / height);
          ++pixels;
          opaque += mask.pixels[my * mask.width + mx] < 128;
        }
      }
      assert(pixels > 0, `Reviewed pane ${paneIndex + 1} must have a ${side} rail`);
      assert(opaque / pixels >= minimum,
             `Pane ${paneIndex + 1}, ${side} wood rail is only ${opaque / pixels} opaque`);
    }
  }
}

// Check dark frame interiors near reviewed glass, excluding the unlit atlas background.
function assertDarkFrameCoverage(expected, preview, mask, minimum) {
  const {width, height, pixels} = preview;
  let framePixels = 0, retained = 0;
  for (let y = 4; y < height - 4; ++y) {
    for (let x = 4; x < width - 4; ++x) {
      const index = y * width + x, rgba = index * 4;
      if (expected[index] || expected[index - 1] || expected[index + 1] ||
          expected[index - width] || expected[index + width] ||
          Math.max(pixels[rgba], pixels[rgba + 1], pixels[rgba + 2]) > 24)
        continue;
      if (!(expected[index - 4] || expected[index + 4] ||
            expected[index - width * 4] || expected[index + width * 4]))
        continue;
      const mx = Math.floor((x + .5) * mask.width / width);
      const my = Math.floor((y + .5) * mask.height / height);
      ++framePixels;
      retained += mask.pixels[my * mask.width + mx] < 128;
    }
  }
  assert(framePixels > 0, 'The reviewed source must contain dark framing near its glass');
  assert(retained / framePixels >= minimum,
         `Dark framing coverage ${retained / framePixels} fell below ${minimum}`);
}

const reviewedLabel = process.env.WINDOWSILL_APERTURE_LABEL ?? path.join(projectRoot, 'tests/fixtures/apertures');
const reviewedSource = process.env.WINDOWSILL_APERTURE_SOURCE;
test('loaded classic and stained artwork select independent opacity categories', {skip : !reviewedSource}, async () => {
  const profiles = path.join(workspace, 'stained-material-profiles');
  writeFixture(profiles, 'SKSE/Plugins/Windowsill.apertures',
               stainedGlassMaterials.map(reference => `[${reference.texture}]`).join('\n'));
  const service = new EditorService({sources : [reviewedSource], output : profiles});
  service.scan();
  for (const reference of stainedGlassMaterials) {
    const entry = service.entries.find(candidate => candidate.texture === reference.texture &&
        crypto.createHash('sha256').update(readAsset(candidate)).digest('hex') === reference.diffuseSHA256);
    assert(entry, 'Supply the reviewed glass material: ' + reference.texture);
    const assets = await service.load(entry.id);
    const result = await textureOperation(defaultHelper, 'classify', assets.diffuse, assets.normal,
                                          undefined, assets.environmentMask, assets.glow, assets.materialMask);
    assert.equal(result.width, 1);
    assert.equal(result.height, 1);
    assert.equal(result.pixels.readUInt32LE(0), Number(reference.stained), reference.texture);
  }
});
test('detector reproduces the locally reviewed texture masks',
     {skip : !process.env.WINDOWSILL_APERTURE_LABEL && !reviewedSource}, async () => {
  assert(reviewedSource, 'Supply WINDOWSILL_APERTURE_SOURCE and optionally WINDOWSILL_APERTURE_LABEL');
  const labelFiles = fs.statSync(reviewedLabel).isDirectory()
      ? fs.readdirSync(reviewedLabel).filter(name => name.endsWith('.expected.json'))
            .map(name => path.join(reviewedLabel, name))
      : [reviewedLabel];
  const labels = labelFiles.map(file => JSON.parse(fs.readFileSync(file, 'utf8')));
  assert(labels.length > 0, 'Supply one label file or a directory of labels');
  // Profile names allow reviewed auxiliary textures to appear in the library.
  const profileIndex = path.join(workspace, 'reviewed-labels');
  writeFixture(profileIndex, 'SKSE/Plugins/Windowsill.apertures', labels.map(label => `[${label.texture}]`).join('\n'));
  const service = new EditorService({sources : [reviewedSource], output : profileIndex});
  service.scan();
  // Fingerprint the exact texture variant used to paint each reference.
  const digest = bytes => crypto.createHash('sha256').update(bytes).digest('hex');
  for (const label of labels) {
    const reference = reviewedApertureCoverage.get(label.diffuseSHA256);
    const entry = service.entries.find(candidate => candidate.texture === label.texture &&
                                                   digest(readAsset(candidate)) === label.diffuseSHA256);
    assert(entry, 'The source must contain the reviewed diffuse DDS: ' + label.texture);
    const assets = await service.load(entry.id);
    if (label.normalSHA256)
      assert.equal(assets.normal && digest(assets.normal), label.normalSHA256);
    // Older labels called this same environment-mask fingerprint emissionSHA256.
    const environmentMaskDigest = label.environmentMaskSHA256 ?? label.emissionSHA256;
    if (environmentMaskDigest)
      assert.equal(assets.environmentMask && digest(assets.environmentMask), environmentMaskDigest);
    const glowDigest = label.glowSHA256 ?? reference?.glowSHA256;
    if (glowDigest)
      assert.equal(assets.glow && digest(assets.glow), glowDigest);
    const materialDigest = label.materialMaskSHA256 ?? reference?.materialMaskSHA256;
    if (materialDigest)
      assert.equal(assets.materialMask && digest(assets.materialMask), materialDigest);

    const expected = decodeRows(label.rows, label.width, label.height);
    const {width, height, pixels} = await service.automatic(entry.id);
    const metrics = compareMasks(expected, label.width, label.height, pixels, width, height);
    if (reference?.cleanTopology)
      assertCleanApertureTopology(pixels, width, height);
    if (reference?.paneCornerCoverage)
      assertPaneCornerCoverage(expected, label.width, label.height, {width, height, pixels},
                               reference.paneCornerCoverage);
    if (reference?.paneRailCoverage)
      assertPaneRailCoverage(expected, label.width, label.height, {width, height, pixels},
                             reference.paneRailCoverage);
    if (reference?.darkFrameCoverage) {
      assert.equal(assets.preview.width, label.width);
      assert.equal(assets.preview.height, label.height);
      assertDarkFrameCoverage(expected, assets.preview, {width, height, pixels}, reference.darkFrameCoverage);
    }
    console.log(label.texture, metrics);
    if (label.rows.length === 0)
      assert.equal(metrics.falseGlass, 0, 'An opaque overlay must have zero automatic coverage');
    else {
      const minimum = reference ?? {iou : .97, precision : .98, recall : .98};
      assert(metrics.iou >= minimum.iou && metrics.precision >= minimum.precision && metrics.recall >= minimum.recall,
             'The detector should closely match reviewed coverage: ' + label.texture);
    }
  }
});

test('detector preserves locally supplied structural frame and pane landmarks', {skip : !reviewedSource}, async t => {
  const service = new EditorService({sources : [reviewedSource], output : path.join(workspace, 'material-landmarks')});
  service.scan();
  let checked = 0;
  for (const reference of apertureMaterialLandmarks) {
    const entry = service.entries.find(candidate => candidate.texture === reference.texture &&
        crypto.createHash('sha256').update(readAsset(candidate)).digest('hex') === reference.diffuseSHA256);
    if (!entry)
      continue;
    const mask = await service.automatic(entry.id);
    for (const [kind, points] of [['frame', reference.frame], ['glass', reference.glass]]) {
      for (const [x, y] of points) {
        const mx = Math.floor((x + .5) * mask.width / reference.width);
        const my = Math.floor((y + .5) * mask.height / reference.height);
        assert.equal(mask.pixels[my * mask.width + mx], kind === 'glass' ? 255 : 0,
                     `${kind} landmark changed at ${x},${y} in ${reference.texture}`);
      }
    }
    assertCleanApertureTopology(mask.pixels, mask.width, mask.height);
    ++checked;
  }
  if (!checked)
    t.skip('No matching landmark source material supplied');
});

test('local API requires a session token and rejects cross-origin writes and DNS rebinding', async () => {
  const service = new EditorService({sources : [], output : path.join(workspace, 'http-output')});
  const {server, token} = createEditorServer(service);
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const url = `http://127.0.0.1:${server.address().port}`;
  try {
    const missing = await fetch(url + '/api/state', {method : 'POST'});
    assert.equal(missing.status, 403);
    assert.match((await missing.json()).error, /session.*missing/i);
    assert.equal((await fetch(url + '/api/state', {
                   method : 'POST',
                   headers : {'X-Editor-Token' : token, Origin : 'https://example.org'}
                 })).status,
                 403);
    const rebound = await new Promise((resolve, reject) => {
      const request = http.request(
          url + '/api/state',
          {method : 'POST', headers : {'X-Editor-Token' : token, Host : 'attacker.example'}}, response => {
            response.resume();
            response.on('end', () => resolve(response.statusCode));
          });
      request.on('error', reject);
      request.end();
    });
    assert.equal(rebound, 403);
    const result = await fetch(url + '/api/state', {method : 'POST', headers : {'X-Editor-Token' : token}});
    assert.equal(result.status, 200);
    assert.deepEqual((await result.json()).entries, []);
    const page = await fetch(url + '/');
    assert.equal(page.status, 200);
    const html = await page.text();
    assert.ok(html.includes('Preview automatic apertures'));
    assert.match(html, /id="fill"[^>]*aria-pressed="false"[^>]*disabled>Fill aperture/);
    for (const retiredControl
             of ['edge-threshold', 'edge-expand', 'edge-smoothing', 'id="generator"', 'detector-worker.mjs'])
      assert.ok(!html.includes(retiredControl), `Unexpected editor filter control: ${retiredControl}`);
    const freshToken = html.match(/name="windowsill-editor-token" content="([a-f0-9]{48})"/)?.[1];
    assert.equal(freshToken, token);
    assert.ok(!html.includes('__WINDOWSILL_EDITOR_TOKEN__'));
    // No fragment, cookie or sessionStorage from the original browser is needed.
    const freshBrowser =
        await fetch(url + '/api/state', {method : 'POST', headers : {'X-Editor-Token' : freshToken}});
    assert.equal(freshBrowser.status, 200);
    assert.deepEqual((await freshBrowser.json()).sources, []);
    const stale =
        await fetch(url + '/api/state', {method : 'POST', headers : {'X-Editor-Token' : 'expired'}});
    assert.equal(stale.status, 403);
    assert.match((await stale.json()).error, /Reload/);
  } finally {
    await new Promise(resolve => server.close(resolve));
  }
});

test('real DDS helper, production parser, save/reopen, backup, labels and detector preview work together',
     {skip : !fs.existsSync(defaultHelper)}, async () => {
       const root = path.join(workspace, 'integration'), output = path.join(workspace, 'output');
       const diffuse = dds();
       writeFixture(root, 'textures/custom/window.dds', diffuse);
       const replacement = Buffer.from(diffuse);
       replacement[128]++;
       const replacementRoot = path.join(workspace, 'replacement');
       writeFixture(replacementRoot, 'textures/custom/window.dds', replacement);
       const service = new EditorService({sources : [root, replacementRoot], output});
       service.scan();
       const id = service.entries[0].id, opened = await service.texture(id);
       assert.equal(opened.width, 16);
       assert.equal(opened.height, 8);
       assert.deepEqual(Buffer.from(opened.rgba, 'base64').subarray(0, 4),
                        Buffer.from([ 90, 170, 210, 255 ]));
       const auto = await service.automatic(id);
       assert.equal(auto.width, 16);
       assert.equal(auto.height, 8);
       const cached = await service.automatic(id);
       assert.equal(cached, auto, 'Repeated previews should reuse the bounded mask cache');
       const profile = {
         id,
         width : 16,
         height : 8,
         rows : [ [ 0, 0, 1 ], [ 7, 15, 16 ] ],
         expectedRevision : opened.revision
       };
       const saved = await service.save(profile);
       assert.ok(fs.existsSync(saved.file));
       assert.ok(fs.existsSync(saved.label));
       const reopened = await service.texture(id);
       assert.equal(reopened.hasProfile, true);
       assert.deepEqual(reopened.rows, profile.rows);
       const replacementId = service.entries[1].id;
       const openedReplacement = await service.texture(replacementId);
       assert.equal(openedReplacement.hasProfile, false);
       assert.deepEqual(openedReplacement.rows, []);
       await assert.rejects(service.save(profile), /changed on disk/);
       const second = await service.save({...profile, expectedRevision : reopened.revision, rows : []});
       assert.ok(fs.readFileSync(second.file + '.bak', 'utf8').includes('MaskRow=0 0,1'));
       assert.deepEqual((await service.texture(id)).rows, []);
       const label = JSON.parse(fs.readFileSync(saved.label, 'utf8'));
       assert(label.detectorSources.includes('src/windows/EdgeAperture.h'));
       assert(label.detectorSources.includes('src/windows/ApertureContour.h'));
       assert.match(label.detectorSHA256, /^[a-f0-9]{64}$/);
       assert.equal(label.texture, 'textures/custom/window.dds');
       assert.deepEqual(label.rows, []);
       const savedReplacement = await service.save({...profile, id : replacementId, expectedRevision : second.revision});
       assert.notEqual(savedReplacement.label, saved.label);
       assert.deepEqual((await service.texture(replacementId)).rows, profile.rows);
       assert.deepEqual((await service.texture(id)).rows, []);
     });

test('binary texture responses preserve pixels and canceled previews release the request queue', async () => {
  let beginPreview;
  const started = new Promise(resolve => { beginPreview = resolve; });
  const service = {
    // Wait for client cancellation to exercise the server's in-flight signal.
    async automatic(id, signal) {
      beginPreview();
      await new Promise((resolve, reject) => {
        signal.addEventListener('abort', () => reject(Error('Canceled')), {once : true});
      });
    },
    // Return a small RGBA fixture through the same wire format as real textures.
    async texture() {
      return {width : 1, height : 1, rows : [], rgba : Buffer.from([12, 34, 56, 255])};
    }
  };
  const {server, token} = createEditorServer(service);
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  const url = `http://127.0.0.1:${server.address().port}`;
  const headers = {'X-Editor-Token' : token, 'Content-Type' : 'application/json'};
  try {
    const abort = new AbortController();
    const preview = fetch(url + '/api/auto', {method : 'POST', headers, body : '{"id":0}', signal : abort.signal});
    const rejected = assert.rejects(preview, {name : 'AbortError'});
    await started;
    abort.abort();
    await rejected;
    const response = await fetch(url + '/api/texture', {
      method : 'POST', headers : {...headers, Accept : 'application/octet-stream'},
      body : '{"id":1}', signal : AbortSignal.timeout(5000)
    });
    assert.equal(response.headers.get('Content-Type'), 'application/octet-stream');
    const body = Buffer.from(await response.arrayBuffer()), length = body.readUInt32LE(0);
    assert.deepEqual(JSON.parse(body.subarray(4, 4 + length)), {width : 1, height : 1, rows : []});
    assert.deepEqual(body.subarray(4 + length), Buffer.from([12, 34, 56, 255]));
  } finally {
    server.closeAllConnections();
    await new Promise(resolve => server.close(resolve));
  }
});
