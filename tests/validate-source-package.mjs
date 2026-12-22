// Verify the standalone corresponding-source ZIP against the current checkout.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {dependencyArchives, projectRoot, sourceArchiveName} from '../tools/lib/project.mjs';
import {sha256} from '../tools/lib/package-files.mjs';
import {unzip} from './support/package-inspection.mjs';

// Compare an archived source tree to the files on disk.
function assertCurrentSource(entries, directory) {
  for (const item of fs.readdirSync(path.join(projectRoot, directory), {withFileTypes : true})) {
    const relative = `${directory}/${item.name}`;
    if (item.isDirectory())
      assertCurrentSource(entries, relative);
    else if (item.isFile())
      assert.deepEqual(entries.get(relative), fs.readFileSync(path.join(projectRoot, relative)),
                       `Stale packaged source: ${relative}`);
  }
}

test('standalone source ZIP contains current project and corresponding dependency sources', () => {
  const entries = unzip(fs.readFileSync(path.join(projectRoot, 'dist', sourceArchiveName)));
  for (const name of entries.keys())
    assert.doesNotMatch(name, /\.(bsa|nif|dds|esm)$/i);
  for (const directory of ['src', 'tests', 'tools', 'config', 'licenses'])
    assertCurrentSource(entries, directory);
  for (const name of ['ARCHITECTURE.md', 'Build.ps1', 'Build-Dependencies.ps1',
                      'CMakeLists.txt', 'README.md', 'THIRD_PARTY.md', '.clang-format'])
    assert.deepEqual(entries.get(name), fs.readFileSync(path.join(projectRoot, name)),
                     `Stale packaged source: ${name}`);
  for (const name of ['src/REL/IDDB.cpp', 'COPYING.txt', 'EXCEPTIONS.md'])
    assert.ok(entries.has(`external/CommonLibSSE-NG/${name}`), name);
  for (const name of ['LICENSE', 'headers/openvr.h', 'lib/win64/openvr_api.lib']) {
    const relative = `external/CommonLibSSE-NG/extern/openvr/${name}`;
    assert.deepEqual(entries.get(relative), fs.readFileSync(path.join(projectRoot, relative)), relative);
  }
  const manifest = JSON.parse(entries.get('SOURCE-MANIFEST.json'));
  assert.deepEqual(manifest.archives.map(archive => archive.file), dependencyArchives);
  for (const archive of manifest.archives)
    assert.equal(archive.sha256, sha256(entries.get(`third_party/dist/${archive.file}`)));
  assert.equal(manifest.rapidcsvHeaderSHA256, sha256(entries.get('third_party/rapidcsv/rapidcsv.h')));
});
