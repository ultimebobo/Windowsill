// Verify release metadata and the plugin's use of the Skyrim runtime version.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {projectRoot, release} from '../tools/lib/project.mjs';

const plugin = fs.readFileSync(path.join(projectRoot, 'src/plugin/Plugin.cpp'), 'utf8');

// Catch stale version declarations without requiring a compiled plugin.
test('release metadata agrees across the build, DLL, and packager', () => {
  const cmake = fs.readFileSync(path.join(projectRoot, 'CMakeLists.txt'), 'utf8');
  assert.equal(cmake.match(/project\(Windowsill VERSION (\S+)/)?.[1], release.version);
  const pluginVersion = plugin.match(/\.Version\s*=\s*\{([^}]+)\}/)?.[1];
  assert.ok(pluginVersion, 'SKSE metadata must declare the plugin version');
  assert.deepEqual(pluginVersion.split(',').map(part => Number(part.trim())),
                   [...release.version.split('.').map(Number), 0]);
  assert.ok(plugin.includes(`Windowsill ${release.version}; runtime {}`));
});

// Guard the load entry point against reintroducing a Skyrim version filter.
test('Windowsill uses the Skyrim runtime version only for diagnostics', () => {
  const startup = plugin.slice(plugin.indexOf('SKSEPluginLoad('));
  const startupWithoutDiagnostics = startup
      .replace(/const auto runtimeVersion = skse->RuntimeVersion\(\)\.string\(\);/, '')
      .replace(/spdlog::info\("Windowsill [\d.]+; runtime \{\}", runtimeVersion\);/, '')
      .replace(/const auto trace = ws::profiling::Start\(\*directory, ws::buildIdentifier, runtimeVersion\);/, '');
  assert.ok(startup.startsWith('SKSEPluginLoad('), 'Expected to inspect the SKSE load entry point');
  assert.ok(!/\b(?:CanLoadRuntime|RuntimeVersion|runtimeVersion|RUNTIME_(?:SE|AE|VR)_\w+)\b/.test(startupWithoutDiagnostics),
            'Plugin startup must delegate Skyrim version compatibility to its dependencies');
});
