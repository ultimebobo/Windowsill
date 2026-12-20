// Verify profiling attribution, callback grouping, partial traces, and opt-in instrumented packaging.
import test from 'node:test';
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import {inspectProfile, formatProfile} from '../tools/profile-capture-report.mjs';
import {createModPackage} from '../tools/package.mjs';
import {sha256} from '../tools/lib/package-files.mjs';
import {projectRoot} from '../tools/lib/project.mjs';
import {temporaryWorkspace, createModPackagingInputs} from './support/tool-fixtures.mjs';
import {unzip} from './support/package-inspection.mjs';

const workspace = temporaryWorkspace(projectRoot);
test.after(() => {
  const buildRoot = path.resolve(projectRoot, 'build');
  const target = path.resolve(workspace);
  assert.ok(target.startsWith(buildRoot + path.sep),
            'Fixture cleanup must stay inside the project build directory');
  fs.rmSync(target, {recursive : true, force : true});
});

// Construct a complete numeric observation using production schema defaults.
function event(type, phase, properties = {}) {
  return {
    type,
    phase,
    ts_ns : 0,
    duration_ns : 0,
    thread : 1,
    frame : 1,
    segment : 1,
    capture : 1,
    stage : 'structures',
    value : 0,
    maximum : 0,
    ...properties
  };
}
// Write a trace fixture with optional malformed final output, without relying on process timing.
function trace(name, events, tail = '') {
  const filename = path.join(workspace, name);
  fs.writeFileSync(filename, events.map(event => JSON.stringify(event)).join('\n') + '\n' + tail);
  return filename;
}

test('report sums complete callbacks per frame without adding nested phase durations', async () => {
  const filename = trace('nested.jsonl', [
    {type : 'session', schema : 1, build_id : 'fixture', module_path : 'fixture.dll'},
    event('span', 'game_update', {duration_ns : 12000000}),
    event('span', 'capture_slice', {duration_ns : 11000000}),
    event('span', 'texture_view_creation', {duration_ns : 10000000}),
    event('span', 'game_update', {ts_ns : 13000000, duration_ns : 3000000}),
    event('summary', 'texture_view_creation', {value : 20, duration_ns : 10400000, maximum : 10000000}),
    event('counter', 'texture_views_created', {value : 20}),
    event('frame', 'world_frame', {ts_ns : 18000000, duration_ns : 18000000}),
    {type : 'status', written_records : 7, dropped_records : 0, truncated : false, closed : true}
  ]);
  const report = await inspectProfile(filename);
  assert.equal(report.game_callbacks_per_frame.maximum_ms, 15);
  assert.equal(report.game_callback.maximum_ms, 12);
  assert.equal(report.phase_timings[0].maximum_ms, 10);
  assert.equal(report.counters.texture_views_created, 20);
  assert.equal(report.worst_world_frames[0].game_callback_ms, 15);
  assert.ok(report.worst_world_frames[0].overlapping_top_plugin_spans.some(span => span.phase ===
                                                                                   'texture_view_creation'));
  assert.match(formatProfile(report), /not DXGI Present/);
  assert.deepEqual(report.warnings, []);
  await assert.rejects(inspectProfile(filename, {expectedBuildId : 'another-build'}), /build identity/);
});

test(
    'report preserves drop/truncation evidence, tolerates only an interrupted final JSON line, and filters time',
    async () => {
      const filename =
          trace('partial.jsonl',
                [
                  {type : 'session', schema : 1, build_id : 'fixture'},
                  event('span', 'game_update', {ts_ns : 1000000000, duration_ns : 2000000}),
                  event('span', 'game_update', {ts_ns : 3000000000, duration_ns : 9000000}),
                  {type : 'status', dropped_records : 4, truncated : true, closed : false, recording : true}
                ],
                '{"type":');
      const report = await inspectProfile(filename, {fromSeconds : 2, toSeconds : 4});
      assert.equal(report.game_callback.count, 1);
      assert.equal(report.game_callback.maximum_ms, 9);
      assert.ok(report.warnings.some(warning => warning.includes('4 records')));
      assert.ok(report.warnings.some(warning => warning.includes('size limit')));
      assert.ok(report.warnings.some(warning => warning.includes('final JSON')));
      const corrupt =
          trace('corrupt.jsonl', [ {type : 'session', schema : 1, build_id : 'fixture'} ], 'invalid\n{}\n');
      await assert.rejects(inspectProfile(corrupt));
      await assert.rejects(inspectProfile(filename, {fromSeconds : -1}));
      await assert.rejects(inspectProfile(path.join(workspace, 'missing.jsonl')));
    });

test('profiling package enables timing only in its own INI and verifies the DLL source identity', () => {
  const inputs = createModPackagingInputs(workspace);
  const buildId = `windowsill-source:${'a'.repeat(64)}`;
  fs.appendFileSync(inputs.dll, buildId);
  const ini = path.join(inputs.root, 'config', 'Windowsill.ini');
  fs.appendFileSync(ini, '\n[Windowsill]\nPerformanceProfiling=0\n');
  const original = fs.readFileSync(ini);
  const normal = createModPackage(inputs);
  const profiled = createModPackage({...inputs, profilingBuildId : buildId});
  assert.notEqual(normal.filename, profiled.filename);
  const entries = unzip(fs.readFileSync(profiled.filename));
  assert.ok([...entries.keys()].every(name => !/\.(esp|esm|esl)$/i.test(name)));
  assert.match(entries.get('SKSE/Plugins/Windowsill.ini').toString(), /PerformanceProfiling=1/);
  assert.deepEqual(fs.readFileSync(ini), original);
  const identity = JSON.parse(entries.get('Docs/Windowsill/profiling-build.json'));
  assert.equal(identity.build_id, buildId);
  assert.equal(identity.dll_sha256, sha256(fs.readFileSync(inputs.dll)));
  assert.throws(() => createModPackage({...inputs, profilingBuildId : `windowsill-source:${'b'.repeat(64)}`}),
                /build identity/);
});
