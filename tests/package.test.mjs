// Verify the installable release ZIP and the runtime files it contains.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {makeESP} from '../tools/lib/esp.mjs';
import {readSKSEMetadata} from '../tools/skse-metadata.mjs';
import {projectRoot, modArchiveName, release} from '../tools/lib/project.mjs';
import {records, subs, unzip} from './support/package-inspection.mjs';

let cachedEntries;
// Read and cache the files from the installable ZIP.
function packagedRelease() {
  if (!cachedEntries) {
    const filename = path.join(projectRoot, 'dist', modArchiveName);
    cachedEntries = unzip(fs.readFileSync(filename));
  }
  return cachedEntries;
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
  assert.equal(global.get('FLTV').readFloatLE(), release.companionVersion);
});
test('MO2 archive contains only runtime files and licenses at the Data level', () => {
  const entries = packagedRelease();
  assert.deepEqual([...entries.keys()].sort(), [
    'Windowsill.esp',
    'SKSE/Plugins/Windowsill.dll',
    'SKSE/Plugins/Windowsill.ini',
    'SKSE/Plugins/Windowsill.apertures',
    'Docs/Windowsill/licenses/CommonLibSSE-NG-EXCEPTIONS.md',
    ...['Windowsill', 'CommonLibSSE-NG', 'CommonLibSSE-NG-MIT', 'spdlog', 'fmt', 'DirectXTK', 'rapidcsv'].map(
        name => `Docs/Windowsill/licenses/${name}.txt`),
  ].sort());
  assert.deepEqual(entries.get('Windowsill.esp'), makeESP());
  for (const name of ['Windowsill.ini', 'Windowsill.apertures'])
    assert.deepEqual(entries.get(`SKSE/Plugins/${name}`), fs.readFileSync(path.join(projectRoot, 'config', name)));
});
test('packaged DLL is the current x64 Release build and exports the SKSE entry points', () => {
  const entries = packagedRelease();
  const dll = entries.get('SKSE/Plugins/Windowsill.dll');
  assert.deepEqual(dll, fs.readFileSync(path.join(projectRoot, 'build/bin/Release/Windowsill.dll')));
  assert.equal(dll.toString('ascii', 0, 2), 'MZ');
  const pe = dll.readUInt32LE(0x3c);
  assert.equal(dll.readUInt32LE(pe), 0x4550);
  assert.equal(dll.readUInt16LE(pe + 4), 0x8664);
  assert.ok(dll.readUInt16LE(pe + 22) & 0x2000);
  assert.ok(dll.includes(Buffer.from('SKSEPlugin_Load')));
  assert.ok(dll.includes(Buffer.from('SKSEPlugin_Version')));
});
test('packaged SKSE metadata passes the 1.7.104 loader structure gate', () => {
  const entries = packagedRelease();
  const metadata = readSKSEMetadata(entries.get('SKSE/Plugins/Windowsill.dll'));
  assert.equal(metadata.dataVersion, 1);
  assert.equal(metadata.name, 'Windowsill');
  assert.equal(metadata.version, `${release.version}.0`);
  assert.equal(metadata.addressLibrary, true);
  assert.equal(metadata.addressLibraryV5, true);
  assert.equal(metadata.passesPost629StructGate, true,
               'SKSE would reject this DLL as compatible only with versions earlier than 1.6.629');
});
