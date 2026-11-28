// Verify that build, runtime, and companion metadata share the release version.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {projectRoot, release} from '../tools/lib/project.mjs';
import {makeESP} from '../tools/lib/esp.mjs';
import {records, subs} from './support/package-inspection.mjs';

// Catch stale version declarations without requiring a compiled plugin.
test('release metadata agrees across build, runtime, and companion plugin', () => {
  const cmake = fs.readFileSync(path.join(projectRoot, 'CMakeLists.txt'), 'utf8');
  const plugin = fs.readFileSync(path.join(projectRoot, 'src/plugin/Plugin.cpp'), 'utf8');
  assert.equal(cmake.match(/project\(Windowsill VERSION (\S+)/)?.[1], release.version);
  const pluginVersion = plugin.match(/\.Version\s*=\s*\{([^}]+)\}/)?.[1];
  assert.ok(pluginVersion, 'SKSE metadata must declare the plugin version');
  assert.deepEqual(pluginVersion.split(',').map(part => Number(part.trim())),
                   [...release.version.split('.').map(Number), 0]);
  assert.ok(plugin.includes(`Windowsill ${release.version}; runtime {}`));
  const [major, minor, patch] = release.version.split('.').map(Number);
  const companion = records(makeESP()).find(record => record.type === 'GLOB');
  assert.equal(subs(companion.body).get('FLTV').readFloatLE(),
               major * 10000 + minor * 100 + patch);
});
