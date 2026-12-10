// Inspect the GPU inputs recorded by a diagnostic Windowsill build without starting Skyrim.
import { readFile, writeFile } from 'node:fs/promises';
import { parseSceneryReplay, inspectSceneryReplay } from './lib/scenery-replay.mjs';

const [input, output] = process.argv.slice(2);
if (!input) throw new Error('Usage: node tools/inspect-scenery.mjs Windowsill.scenery [report.json]');
const report = inspectSceneryReplay(parseSceneryReplay(await readFile(input)));
const content = `${JSON.stringify(report, null, 2)}\n`;
if (output) await writeFile(output, content);
else process.stdout.write(content);
