// Assemble the Windowsill mod ZIP with a Skyrim Data layout at the archive root.
import fs from 'node:fs';
import path from 'node:path';
import {makeESP} from './lib/esp.mjs';
import {makeZip} from './lib/zip.mjs';
import {addFile} from './lib/package-files.mjs';
import {projectRoot, modArchiveName, isMain} from './lib/project.mjs';

// Keep the public helpers used by existing package consumers.
export {makeESP} from './lib/esp.mjs';
export {makeZip, crc32} from './lib/zip.mjs';

// Include the distribution notices for Windowsill and the code linked into the DLL.
function addLicenses(entries, root, bundle, dependencies) {
  const notices = [ path.join(bundle, 'LICENSE'), path.join(root, 'licenses/CommonLibSSE-NG.txt') ];
  const commonLicense = notices.find(fs.existsSync);
  if (!commonLicense)
    throw Error('Missing CommonLibSSE-NG license; put it in licenses/CommonLibSSE-NG.txt');
  const licenses = [
    [ 'Windowsill.txt', path.join(root, 'LICENSE') ],
    [ 'CommonLibSSE-NG.txt', commonLicense ],
    [ 'CommonLibSSE-NG-MIT.txt', path.join(root, 'licenses/CommonLibSSE-NG-MIT.txt') ],
    [ 'CommonLibSSE-NG-EXCEPTIONS.md', path.join(root, 'licenses/CommonLibSSE-NG-EXCEPTIONS.md') ],
  ];
  for (const [dependency, name] of [
    [ 'spdlog', 'spdlog' ], [ 'fmt', 'fmt' ], [ 'directxtk', 'DirectXTK' ], [ 'rapidcsv', 'rapidcsv' ]
  ])
    licenses.push([ `${name}.txt`, path.join(dependencies, 'share', dependency, 'copyright') ]);
  for (const [name, file] of licenses)
    addFile(entries, `Docs/Windowsill/licenses/${name}`, file);
}
// Package the generated ESP, runtime files, and licenses as one installable archive.
export function createModPackage({dll, bundle, dependencies, root = projectRoot}) {
  const entries = new Map([ [ 'Windowsill.esp', makeESP() ] ]);
  addFile(entries, 'SKSE/Plugins/Windowsill.dll', dll);
  for (const name of ['Windowsill.ini', 'Windowsill.apertures'])
    addFile(entries, `SKSE/Plugins/${name}`, path.join(root, 'config', name));
  addLicenses(entries, root, bundle, dependencies);
  const directory = path.join(root, 'dist');
  fs.mkdirSync(directory, {recursive : true});
  const filename = path.join(directory, modArchiveName);
  const data = makeZip(entries);
  fs.writeFileSync(filename, data);
  return {filename, bytes : data.length, files : entries.size};
}
// Read the Release DLL and dependency locations from the command line.
function main(arguments_) {
  const [dll, bundle, dependencies] = arguments_;
  if (!dll || !bundle || !dependencies)
    throw Error('Usage: node tools/package.mjs <DLL> <CommonLib bundle> <vcpkg dependency tree>');
  const result = createModPackage({dll, bundle, dependencies});
  console.log(`Created ${result.filename} (${result.bytes} bytes; ${result.files} files)`);
}
if (isMain(import.meta.url))
  main(process.argv.slice(2));
