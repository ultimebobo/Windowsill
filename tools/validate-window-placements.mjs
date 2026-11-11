// Compare a replayed Windowsill mapping snapshot with independent placement labels.
import fs from 'node:fs';
import {isMain} from './lib/project.mjs';
import {evaluateLabels, formId, readCapture, readLabels} from './placement-editor/model.mjs';

// Print a machine-readable report and signal disagreement to test runners.
async function main([captureFile, labelFile]) {
  if (!captureFile || !labelFile) {
    throw Error('Usage: node tools/validate-window-placements.mjs <mapping JSON> <placement labels JSON>');
  }
  const capture = await readCapture(JSON.parse(fs.readFileSync(captureFile, 'utf8')));
  const labels = readLabels(capture, JSON.parse(fs.readFileSync(labelFile, 'utf8')));
  if (!labels.size) throw Error('The label file has no reviewed openings.');
  const result = evaluateLabels(capture, labels);
  console.log(JSON.stringify({cell: formId(capture.snapshot.cell), algorithm: capture.snapshot.algorithm,
                              inputFingerprint: capture.fingerprint, ...result}, null, 2));
  if (result.labeled !== result.passed) process.exitCode = 1;
}

if (isMain(import.meta.url)) {
  try {
    await main(process.argv.slice(2));
  } catch (error) {
    console.error(error.message);
    process.exitCode = 2;
  }
}
