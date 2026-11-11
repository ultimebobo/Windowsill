// Verify the packaged mod, its source distribution, and its SKSE metadata.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {makeESP} from '../tools/package.mjs';
import {readSKSEMetadata} from '../tools/skse-metadata.mjs';
import {projectRoot, modArchiveName, sourceArchiveName} from '../tools/lib/project.mjs';
import {sha256} from '../tools/lib/package-files.mjs';
import {records, subs, unzip} from './support/package-inspection.mjs';

let cachedRelease;
// Read and cache the current mod archive and its embedded source archive.
function packagedRelease() {
  if (!cachedRelease) {
    const filename = path.join(projectRoot, 'dist', modArchiveName);
    const data = fs.readFileSync(filename);
    const entries = unzip(data);
    const source = unzip(entries.get(`Docs/Windowsill/${sourceArchiveName}`));
    cachedRelease = {filename, data, entries, source};
  }
  return cachedRelease;
}
// Require each expected path to be present in the archive.
function assertFilesPresent(entries, names) {
  for (const name of names)
    assert.ok(entries.has(name), name);
}
// Check that the archive excludes Bethesda game assets.
function assertNoGameAssets(entries) {
  for (const name of entries.keys())
    assert.ok(!/\.(bsa|nif|dds|esm)$/i.test(name), 'No Bethesda asset redistribution: ' + name);
}
// Compare archived files to the current source tree.
function assertCurrentSource(source, directory, prefix = directory) {
  for (const item of fs.readdirSync(path.join(projectRoot, directory), {withFileTypes : true})) {
    const relative = `${prefix}/${item.name}`;
    if (item.isDirectory())
      assertCurrentSource(source, `${directory}/${item.name}`, relative);
    else if (item.isFile())
      assert.deepEqual(source.get(relative), fs.readFileSync(path.join(projectRoot, directory, item.name)),
                       `Stale packaged source: ${relative}`);
  }
}
test('ESP is ESL flagged, compact, and has no cell/world/reference edits', () => {
  const list = records(makeESP());
  assert.deepEqual(list.map(record => record.type), [ 'TES4', 'GRUP', 'GLOB' ]);
  assert.equal(list[0].flags & 0x200, 0x200);
  const header = subs(list[0].body);
  assert.equal(header.get('MAST').toString(), 'Skyrim.esm\0');
  assert.equal(header.get('HEDR').readUInt32LE(4), 2);
  assert.equal(header.get('HEDR').readUInt32LE(8), 0x801);
  assert.equal(list[2].id, 0x01000800);
  const global = subs(list[2].body);
  assert.equal(global.get('EDID').toString(), 'Windowsill_Version\0');
  assert.equal(global.get('FLTV').readFloatLE(), 245);
});
test('MO2 archive contains a real x64 DLL, settings, documentation and licenses', () => {
  const {entries} = packagedRelease();
  assertFilesPresent(entries, [
    'Windowsill.esp',
    'SKSE/Plugins/Windowsill.dll',
    'SKSE/Plugins/Windowsill.ini',
    'Docs/Windowsill/README.md',
    'Docs/Windowsill/VALIDATION.md',
    'Docs/Windowsill/ARCHITECTURE.md',
    'Docs/Windowsill/IMPLEMENTATION_PLAN.md',
    `Docs/Windowsill/${sourceArchiveName}`,
    ...['Windowsill', 'CommonLibSSE-NG', 'spdlog', 'fmt', 'DirectXTK'].map(
        name => `Docs/Windowsill/licenses/${name}.txt`),
  ]);
  assert.deepEqual(entries.get('Windowsill.esp'), makeESP());
  assert.deepEqual(entries.get('SKSE/Plugins/Windowsill.apertures'),
                   fs.readFileSync(path.join(projectRoot, 'config/Windowsill.apertures')));
  const dll = entries.get('SKSE/Plugins/Windowsill.dll');
  assert.equal(dll.toString('ascii', 0, 2), 'MZ');
  const pe = dll.readUInt32LE(0x3c);
  assert.equal(dll.readUInt32LE(pe), 0x4550);
  assert.equal(dll.readUInt16LE(pe + 4), 0x8664);
  assert.ok(dll.readUInt16LE(pe + 22) & 0x2000);
  assert.ok(dll.includes(Buffer.from('SKSEPlugin_Load')));
  assert.ok(dll.includes(Buffer.from('SKSEPlugin_Version')));
  assertNoGameAssets(entries);
});
test('corresponding source includes dependencies and current project files', () => {
  const {source} = packagedRelease();
  assertNoGameAssets(source);
  assertFilesPresent(source, [
    'src/plugin/Plugin.cpp',
    'src/scene/Scene.cpp',
    'src/rendering/Renderer.cpp',
    'src/rendering/Windowsill.hlsl',
    'src/windows/TextureAperture.hlsl',
    'tools/TexturePreview.hlsl',
    'CMakeLists.txt',
    'Build.ps1',
    'Build-Dependencies.ps1',
    'external/CommonLibSSE-NG/src/REL/IDDB.cpp',
    'external/CommonLibSSE-NG/COPYING.txt',
    'external/CommonLibSSE-NG/EXCEPTIONS.md',
    'third_party/dist/fmtlib-fmt-12.1.0.tar.gz',
    'third_party/dist/gabime-spdlog-v1.17.0.tar.gz',
    'third_party/dist/Microsoft-DirectXTK-oct2025.tar.gz',
    'third_party/rapidcsv/rapidcsv.h',
    'ARCHITECTURE.md',
    '.clang-format',
  ]);
  assert.equal(JSON.parse(source.get('SOURCE-MANIFEST.json')).commonlib.revision,
               'dec1be18b1880c1f643afedc0d01db0118d648f9');
  for (const directory of ['src', 'tests', 'tools', 'config'])
    assertCurrentSource(source, directory);
  for (const name of ['IMPLEMENTATION_PLAN.md', 'ARCHITECTURE.md', 'Build.ps1', 'Build-Dependencies.ps1',
                      'CMakeLists.txt'])
    assert.deepEqual(source.get(name), fs.readFileSync(path.join(projectRoot, name)),
                     `Stale packaged source: ${name}`);
});
test('package manifest and archive checksum match their payloads', () => {
  const {filename, data, entries} = packagedRelease();
  const manifest = JSON.parse(entries.get('Docs/Windowsill/manifest.json'));
  for (const item of manifest.files) {
    const body = entries.get(item.name);
    assert.equal(body.length, item.bytes);
    assert.equal(sha256(body), item.sha256);
  }
  const expected = fs.readFileSync(filename + '.sha256', 'utf8').split(' ')[0];
  assert.equal(sha256(data), expected);
});
test('packaged SKSE metadata passes the 1.7.104 loader structure gate', () => {
  const {entries} = packagedRelease();
  const metadata = readSKSEMetadata(entries.get('SKSE/Plugins/Windowsill.dll'));
  assert.equal(metadata.dataVersion, 1);
  assert.equal(metadata.name, 'Windowsill');
  assert.equal(metadata.version, '0.2.45.0');
  assert.equal(metadata.addressLibrary, true);
  assert.equal(metadata.addressLibraryV5, true);
  assert.equal(metadata.passesPost629StructGate, true,
               'SKSE would reject this DLL as compatible only with versions earlier than 1.6.629');
});
