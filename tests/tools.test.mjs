// Verify the project utilities against small local fixtures.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {crc32, makeZip} from '../tools/lib/zip.mjs';
import {makeESP} from '../tools/lib/esp.mjs';
import {projectRoot, release} from '../tools/lib/project.mjs';
import {sha256} from '../tools/lib/package-files.mjs';
import {createModPackage} from '../tools/package.mjs';
import {createSourcePackage} from '../tools/source-package.mjs';
import {readAddressOffset} from '../tools/address-offset.mjs';
import {readSKSEMetadata} from '../tools/skse-metadata.mjs';
import {BsaArchive} from '../tools/lib/bsa.mjs';
import {decodeLz4} from '../tools/lib/lz4.mjs';
import {summarizeBsa} from '../tools/list-bsa.mjs';
import {inspectBsa} from '../tools/inspect-bsa.mjs';
import {decodeRows, findProfile, readMask} from '../tools/aperture-editor/model.mjs';
import {inspectWindowMapping} from '../tools/window-mapping-report.mjs';
import {unzip, records} from './support/package-inspection.mjs';
import {
  temporaryWorkspace,
  writeFixture,
  addressLibrary,
  singleAssetBsa,
  createModPackagingInputs,
  createSourcePackagingInputs
} from './support/tool-fixtures.mjs';

const workspace = temporaryWorkspace(projectRoot);
test('mapping report detects crossed floors and reversed portal facing', () => {
  const portal = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1];
  const data = {schema:1,cell:1,interior:[{normal:[1,0,0]}],exterior:[{normal:[-1,0,0]}],
                placements:[{valid:true,matched:true,exterior:0,interiorFloor:0,exteriorFloor:0,portal}]};
  const good = inspectWindowMapping(data);
  assert.equal(good.paired,1);
  assert.equal(good.crossFloorPairs.length,0);
  assert.equal(good.reversedOrTiltedPairs.length,0);
  data.placements[0].exteriorFloor=1;
  data.placements[0].portal=[-1,0,0,0, 0,-1,0,0, 0,0,1,0, 0,0,0,1];
  const bad=inspectWindowMapping(data);
  assert.equal(bad.crossFloorPairs.length,1);
  assert.equal(bad.reversedOrTiltedPairs[0].orientationErrorDegrees,180);
  assert.throws(()=>inspectWindowMapping({schema:2}),/Unsupported/);
});
test('mapping report exposes foreign building pairs and doorway evidence', () => {
  const portal = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1];
  const data = {
    schema:1, cell:100, interior:[{normal:[1,0,0]}], exterior:[{owner:20,normal:[-1,0,0]}],
    placements:[{valid:true,matched:true,exterior:0,interiorFloor:0,exteriorFloor:0,portal}],
    buildingSelection:{owners:[10,11],entrances:[{host:10,cell:100},{host:20,cell:200},{host:10,cell:300}]},
    entranceFit:{interiorRow:0,exteriorRow:1,scale:2,openings:[0]}
  };
  const report = inspectWindowMapping(data);
  assert.deepEqual(report.buildingOwners,[10,11]);
  assert.deepEqual(report.foreignEntranceHosts,[20]);
  assert.deepEqual(report.sharedEntranceHosts,[10]);
  assert.equal(report.foreignBuildingPairs.length,1);
  assert.deepEqual(report.entranceFit,data.entranceFit);
  data.exterior[0].owner=11;
  assert.equal(inspectWindowMapping(data).foreignBuildingPairs.length,0);
});

test('ZIP output is deterministic, sorted, lossless and rejects unsafe names', () => {
  assert.equal(crc32(Buffer.from('123456789')), 0xcbf43926);
  const entries = new Map([ [ 'z.txt', Buffer.from('last') ], [ 'a.txt', Buffer.from('first') ] ]);
  assert.deepEqual(makeZip(entries), makeZip(new Map([...entries ].reverse())));
  assert.deepEqual([...unzip(makeZip(entries)) ], [...entries ].reverse());
  for (const name of ['../escape', '/absolute', 'bad\\path'])
    assert.throws(() => makeZip(new Map([ [ name, Buffer.alloc(0) ] ])), /Unsafe ZIP/);
});
test('companion ESP retains its three-record shape',
     () => { assert.deepEqual(records(makeESP()).map(record => record.type), [ 'TES4', 'GRUP', 'GLOB' ]); });
test('shipped Farmhouse and Riften masks match their authored labels', () => {
  const shipped = fs.readFileSync(path.join(projectRoot, 'config/Windowsill.apertures'), 'utf8');
  const labelDirectory = path.join(projectRoot, 'config/Windowsill-labels');
  const labelNames = ['bc4503ff590a2e66f4b6.expected.json', '6253134a53105135e88c.expected.json'];
  for (const labelName of labelNames) {
    const label = fs.readFileSync(path.join(labelDirectory, labelName), 'utf8');
    const {texture, diffuseSHA256, width, height, rows} = JSON.parse(label);
    const expected = decodeRows(rows, width, height);
    const profile = findProfile(shipped, diffuseSHA256);
    assert.equal(profile?.name, texture);
    const actual = readMask(profile, width, height);
    assert.equal(Buffer.compare(actual, expected), 0, `Shipped aperture pixels differ for ${texture}`);
  }
});
test('Address Library flat and delta encodings retain offsets and scaling', () => {
  assert.deepEqual(readAddressOffset(addressLibrary(5), 1),
                   {format : 5, version : [ 1, 6, 1170, 0 ], id : 1, offset : '0x200', va : '0x140000200'});
  assert.equal(readAddressOffset(addressLibrary(2), 10).offset, '0x1234');
  assert.equal(readAddressOffset(addressLibrary(2), 11).offset, '0x123c');
  assert.equal(readAddressOffset(addressLibrary(2), 12), undefined);
  assert.throws(() => readAddressOffset(addressLibrary(5), 2), /out of range/);
  assert.throws(() => readAddressOffset(Buffer.alloc(3), 0), /Truncated/);
  assert.throws(() => readAddressOffset(addressLibrary(5), -1), /nonnegative/);
});
test('LZ4 handles overlapping matches, framed storage and malformed input', () => {
  assert.equal(decodeLz4(Buffer.from([ 0x40, 97, 98, 99, 100, 4, 0 ]), 8).toString(), 'abcdabcd');
  const header = Buffer.from([ 4, 34, 77, 24, 0x60, 0x40, 0 ]);
  const block = Buffer.alloc(4);
  block.writeUInt32LE(0x80000004);
  assert.equal(
      decodeLz4(Buffer.concat([ header, block, Buffer.from('test'), Buffer.alloc(4) ]), 4).toString(),
      'test');
  assert.throws(() => decodeLz4(Buffer.from([ 0, 0, 0 ]), 4), /offset/);
  assert.throws(() => decodeLz4(Buffer.from([ 0x40, 1 ]), 4), /literal/);
});
test('BSA listing and inspection share the same archive parser', () => {
  for (const version of [104, 105])
    for (const compressed of [false, true]) {
      const fixture = singleAssetBsa({version, compressed});
      const filename = writeFixture(workspace, `assets-${version}-${compressed}.bsa`, fixture.archive);
      const summary = summarizeBsa(filename);
      assert.deepEqual(summary, {
        version,
        folders : 1,
        files : 1,
        windowNames : [ 'window.dds' ],
        windowDirs : [ 'textures\\windows' ]
      });
      const archive = new BsaArchive(filename);
      try {
        assert.deepEqual(archive.readEntry(archive.entries[0]), fixture.body);
      } finally {
        archive.close();
      }
      const reports = [];
      const output = path.join(workspace, `extract-${version}-${compressed}`);
      inspectBsa(filename, 'window', output, value => reports.push(value));
      assert.equal(reports[0].bytes, fixture.body.length);
      assert.deepEqual(fs.readFileSync(path.join(output, 'textures/windows/window.dds')), fixture.body);
    }
});
test('archive inspection rejects traversal and truncated input', () => {
  const malicious = singleAssetBsa({name : '..\\..\\escape.dds'});
  const filename = writeFixture(workspace, 'malicious.bsa', malicious.archive);
  assert.throws(() => inspectBsa(filename, 'escape', path.join(workspace, 'destination')),
                /Unsafe asset path/);
  assert.throws(() => new BsaArchive(writeFixture(workspace, 'truncated.bsa', Buffer.alloc(4))), /Truncated/);
});
test('SKSE metadata reader checks the real Release DLL without executing it', () => {
  const metadata =
      readSKSEMetadata(fs.readFileSync(path.join(projectRoot, 'build/bin/Release/Windowsill.dll')));
  assert.equal(metadata.name, 'Windowsill');
  assert.equal(metadata.version, `${release.version}.0`);
  assert.equal(metadata.addressLibraryV5, true);
  assert.throws(() => readSKSEMetadata(Buffer.from('bad')), /Not a PE/);
});
test('source packaging needs only maintained project files and preserves dependency hashes', () => {
  const inputs = createSourcePackagingInputs(path.join(workspace, 'source-package'));
  writeFixture(inputs.root, 'scratch-notes.md', 'Local notes do not belong in the source package');
  const source = createSourcePackage(inputs);
  const sourceFiles = unzip(fs.readFileSync(source.filename));
  const projectFiles = ['CMakeLists.txt', 'Build.ps1', 'Build-Dependencies.ps1', 'README.md',
                        'ARCHITECTURE.md', 'THIRD_PARTY.md', 'LICENSE', '.gitignore', '.clang-format'];
  assert.deepEqual([...sourceFiles.keys()].filter(name => !name.includes('/')).sort(),
                   [...projectFiles, 'SOURCE-MANIFEST.json'].sort());
  for (const name of projectFiles)
    assert.deepEqual(sourceFiles.get(name), fs.readFileSync(path.join(inputs.root, name)));
  assert.equal(sourceFiles.get('src/example.cpp').toString(), 'source fixture');
  const manifest = JSON.parse(sourceFiles.get('SOURCE-MANIFEST.json'));
  assert.equal(manifest.archives.length, 3);
  for (const archive of manifest.archives)
    assert.equal(archive.sha256, sha256(sourceFiles.get(`third_party/dist/${archive.file}`)));
  assert.equal(manifest.rapidcsvHeaderSHA256, sha256(Buffer.from('header fixture')));
});
test('mod packaging needs only runtime files and notices and writes a single reproducible ZIP', () => {
  const inputs = createModPackagingInputs(path.join(workspace, 'mod-package'));
  const result = createModPackage(inputs);
  assert.deepEqual(fs.readdirSync(path.join(inputs.root, 'dist')), [`Windowsill-${release.version}.zip`]);
  const data = fs.readFileSync(result.filename);
  const entries = unzip(data);
  assert.equal(entries.get('SKSE/Plugins/Windowsill.dll').toString(), 'DLL fixture');
  assert.equal(entries.get('Docs/Windowsill/licenses/rapidcsv.txt').toString(), 'rapidcsv');
  createModPackage(inputs);
  assert.deepEqual(fs.readFileSync(result.filename), data);
});
