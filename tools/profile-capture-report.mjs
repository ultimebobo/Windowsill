// Summarize bounded gameplay profiling traces without confusing nested CPU scopes with frame presentation.
import fs from 'node:fs';
import readline from 'node:readline';
import {finished} from 'node:stream/promises';
import {parseArgs} from 'node:util';
import {isMain} from './lib/project.mjs';

// Compute nearest-rank percentiles from complete observations, without estimating unrecorded fast spans.
function distribution(values) {
  if (!values.length)
    return {count : 0, p50_ms : 0, p95_ms : 0, p99_ms : 0, p999_ms : 0, maximum_ms : 0};
  const sorted = [...values ].sort((a, b) => a - b);
  const percentile = fraction => sorted[Math.max(0, Math.ceil(sorted.length * fraction) - 1)] / 1e6;
  return {
    count : sorted.length,
    p50_ms : percentile(.5),
    p95_ms : percentile(.95),
    p99_ms : percentile(.99),
    p999_ms : percentile(.999),
    maximum_ms : sorted.at(-1) / 1e6
  };
}

// Reject malformed or ambiguous records instead of treating absent measurements as zero-cost work.
function validateRecord(record, line) {
  const types = [ 'span', 'summary', 'instant', 'frame', 'counter' ];
  if (!types.includes(record.type) || typeof record.phase !== 'string')
    throw Error(`Invalid profiling record at line ${line}`);
  for (const field of ['ts_ns', 'duration_ns', 'frame', 'segment', 'capture', 'value', 'maximum'])
    if (!Number.isSafeInteger(record[field]) || record[field] < 0)
      throw Error(`Invalid ${field} at line ${line}`);
}

// Stream a trace, preserve evidence of data loss, and correlate long world intervals with plugin spans.
export async function inspectProfile(filename,
                                     {fromSeconds = 0, toSeconds = Infinity, expectedBuildId} = {}) {
  if (!Number.isFinite(fromSeconds) || fromSeconds < 0 || toSeconds < fromSeconds || Number.isNaN(toSeconds))
    throw Error('Profiling time range must be nonnegative and ordered');
  let session, status, incompleteTail = false, parsedRecords = 0;
  const phases = new Map(), counters = new Map(), perFrame = new Map(), cancellations = new Map();
  const callbacks = [], renderCallbacks = [], intervals = [], worstWorldFrames = [], slowSpans = [];

  // Process one parsed line; metadata and output-health status remain visible outside a selected time range.
  function observe(record, line) {
    if (record.type === 'session') {
      if (session || record.schema !== 1 || typeof record.build_id !== 'string')
        throw Error('Expected exactly one supported profiling session');
      if (expectedBuildId && record.build_id !== expectedBuildId)
        throw Error('Trace build identity does not match the expected profiling build');
      session = record;
      return;
    }
    if (!session)
      throw Error('Profiling session metadata must precede observations');
    if (record.type === 'status') {
      status = record;
      return;
    }
    validateRecord(record, line);
    ++parsedRecords;
    if (record.ts_ns < fromSeconds * 1e9 || record.ts_ns > toSeconds * 1e9)
      return;
    if (record.type === 'span') {
      slowSpans.push(record);
      slowSpans.sort((a, b) => b.duration_ns - a.duration_ns);
      slowSpans.length = Math.min(slowSpans.length, 32);
      if (record.phase === 'game_update') {
        callbacks.push(record.duration_ns);
        const key = `${record.segment}:${record.frame}`;
        perFrame.set(key, (perFrame.get(key) ?? 0) + record.duration_ns);
      }
      if (record.phase === 'render_callback')
        renderCallbacks.push(record.duration_ns);
    }
    if (record.type === 'summary') {
      const total =
          phases.get(record.phase) ?? {phase : record.phase, calls : 0, total_ns : 0, maximum_ns : 0};
      total.calls += record.value;
      total.total_ns += record.duration_ns;
      total.maximum_ns = Math.max(total.maximum_ns, record.maximum);
      phases.set(record.phase, total);
    }
    if (record.type === 'counter')
      counters.set(record.phase, (counters.get(record.phase) ?? 0) + record.value);
    if (record.type === 'frame' && record.phase === 'world_frame' && record.duration_ns) {
      intervals.push(record.duration_ns);
      worstWorldFrames.push(record);
      worstWorldFrames.sort((a, b) => b.duration_ns - a.duration_ns);
      worstWorldFrames.length = Math.min(worstWorldFrames.length, 12);
    }
    if (record.type === 'instant' && record.phase === 'capture_cancelled')
      cancellations.set(record.value, (cancellations.get(record.value) ?? 0) + 1);
  }

  // Delay one line so a crash-truncated final JSON record can be distinguished from corruption in the middle.
  let previous, previousLine = 0, lineNumber = 0;
  const input = fs.createReadStream(filename);
  const closed = finished(input).catch(() => {});
  const lines = readline.createInterface({input, crlfDelay : Infinity});
  try {
    for await (const line of lines) {
      ++lineNumber;
      if (!line.trim())
        continue;
      if (previous !== undefined)
        observe(JSON.parse(previous), previousLine);
      previous = line;
      previousLine = lineNumber;
    }
  } finally {
    lines.close();
    input.destroy();
    await closed;
  }
  if (previous !== undefined) {
    let record;
    try {
      record = JSON.parse(previous);
    } catch {
      incompleteTail = true;
    }
    if (record)
      observe(record, previousLine);
  }
  if (!session)
    throw Error('No profiling session metadata found');
  const warnings = [];
  if (!status)
    warnings.push('No exporter status was flushed; record-loss information is unavailable.');
  if (status?.dropped_records)
    warnings.push(`${status.dropped_records} records were dropped; counts and attribution are incomplete.`);
  if (status?.truncated)
    warnings.push('The output size limit was reached; the end of the reproduction may be missing.');
  if (incompleteTail)
    warnings.push('The final JSON line was interrupted; it was excluded.');
  if (status && !status.closed && status.recording !== false)
    warnings.push(
        'The last exporter status was still recording; buffered final observations may be missing.');
  const phaseTimings =
      [...phases.values() ].sort((a, b) => b.maximum_ns - a.maximum_ns).map(item => ({
                                                                              phase : item.phase,
                                                                              calls : item.calls,
                                                                              total_ms : item.total_ns / 1e6,
                                                                              maximum_ms :
                                                                                  item.maximum_ns / 1e6
                                                                            }));
  return {
    session,
    status,
    parsed_records : parsedRecords,
    selected_range_seconds : [ fromSeconds, Number.isFinite(toSeconds) ? toSeconds : null ],
    warnings,
    game_callback : distribution(callbacks),
    game_callbacks_per_frame : distribution([...perFrame.values() ]),
    render_callback : distribution(renderCallbacks),
    world_callback_intervals : distribution(intervals),
    phase_timings : phaseTimings,
    counters : Object.fromEntries(counters),
    cancellations : Object.fromEntries(cancellations),
    slow_spans : slowSpans,
    worst_world_frames : worstWorldFrames.map(
        frame => ({
          ...frame,
          game_callback_ms : (perFrame.get(`${frame.segment}:${frame.frame}`) ?? 0) / 1e6,
          overlapping_top_plugin_spans :
              slowSpans.filter(span => span.segment === frame.segment && span.ts_ns < frame.ts_ns &&
                                       span.ts_ns + span.duration_ns > frame.ts_ns - frame.duration_ns)
        }))
  };
}

// Print the largest measured costs while explicitly distinguishing world cadence from DXGI Present.
export function formatProfile(report) {
  const lines = [
    `Build: ${report.session.build_id}`, `Module: ${report.session.module_path ?? 'unknown'}`,
    'Timing source: world-to-post-processing callback cadence; not DXGI Present or GPU execution time.',
    'Phase times are inclusive and overlap. Only complete game-update callbacks are summed per frame.'
  ];
  for (const [label, stats] of [[ 'Game callback', report.game_callback ],
                                [ 'Game callbacks per frame', report.game_callbacks_per_frame ],
                                [ 'World callback interval', report.world_callback_intervals ]])
    lines.push(`${label}: n=${stats.count}, p99=${stats.p99_ms.toFixed(3)} ms, p99.9=${
        stats.p999_ms.toFixed(3)} ms, max=${stats.maximum_ms.toFixed(3)} ms`);
  lines.push('Largest synchronous phase calls:');
  for (const phase of report.phase_timings.slice(0, 12))
    lines.push(`  ${phase.phase}: max=${phase.maximum_ms.toFixed(3)} ms, calls=${
        phase.calls}, inclusive total=${phase.total_ms.toFixed(3)} ms`);
  const reasonNames = [
    'unspecified', 'save_reset', 'settings_changed', 'unstable_scene', 'cell_changed', 'disabled', 'failure'
  ];
  const reasons = Object.fromEntries(
      Object.entries(report.cancellations)
          .map(([ reason, count ]) => [reasonNames[Number(reason)] ?? `reason_${reason}`, count]));
  lines.push(`Counters: ${JSON.stringify(report.counters)}`,
             `Cancellation reasons: ${JSON.stringify(reasons)}`);
  for (const warning of report.warnings)
    lines.push(`Trace quality: ${warning}`);
  return lines.join('\n');
}

// Read one trace and optionally restrict the report to an elapsed session-time window.
async function main(arguments_) {
  const {values, positionals} = parseArgs({
    args : arguments_,
    allowPositionals : true,
    options : {
      json : {type : 'boolean'},
      from : {type : 'string'},
      to : {type : 'string'},
      manifest : {type : 'string'}
    }
  });
  if (positionals.length !== 1)
    throw Error(
        'Usage: node tools/profile-capture-report.mjs <trace.jsonl> [--from seconds] [--to seconds] [--manifest profiling-build.json] [--json]');
  const report = await inspectProfile(positionals[0], {
    fromSeconds : Number(values.from ?? 0),
    toSeconds : Number(values.to ?? Infinity),
    expectedBuildId : values.manifest ? JSON.parse(fs.readFileSync(values.manifest, 'utf8')).build_id
                                      : undefined
  });
  console.log(values.json ? JSON.stringify(report, null, 2) : formatProfile(report));
}
if (isMain(import.meta.url))
  await main(process.argv.slice(2));
