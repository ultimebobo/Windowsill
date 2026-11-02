// Inspect local assets without modifying the source archive or packaging them.
import fs from 'node:fs';
import path from 'node:path';
import {BsaArchive} from './lib/bsa.mjs';
import {isMain} from './lib/project.mjs';

function extractAsset(output, name, body) {
  const root = path.resolve(output);
  const relative = name.replaceAll('\\', '/');
  if (relative.split('/').includes('..'))
    throw Error('Unsafe asset path');
  const destination = path.resolve(root, relative);
  const withinRoot = path.relative(root, destination);
  if (withinRoot.startsWith('..') || path.isAbsolute(withinRoot) || !withinRoot)
    throw Error('Asset output escapes destination');
  fs.mkdirSync(path.dirname(destination), {recursive : true});
  fs.writeFileSync(destination, body);
}
export function inspectBsa(filename, pattern, output, report = value => console.log(JSON.stringify(value))) {
  const archive = new BsaArchive(filename);
  try {
    const matching = new RegExp(pattern, 'i');
    for (const entry of archive.entries) {
      if (!matching.test(entry.name))
        continue;
      const body = archive.readEntry(entry);
      if (output)
        extractAsset(output, entry.name, body);
      const strings = [...body.toString('latin1').matchAll(/[\x20-\x7e]{5,}/g) ].map(match => match[0]);
      report({
        name : entry.name,
        bytes : body.length,
        strings : strings.filter(value => /texture|shader|\.dds|window|glass|shape|farm/i.test(value))
      });
    }
  } finally {
    archive.close();
  }
}
function main(arguments_) {
  const [archive, pattern, output] = arguments_;
  if (!archive || !pattern)
    throw Error('Usage: inspect-bsa.mjs <BSA> <pattern> [output directory]');
  inspectBsa(archive, pattern, output);
}
if (isMain(import.meta.url))
  main(process.argv.slice(2));
