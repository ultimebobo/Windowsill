// Assemble the Windowsill mod ZIP with a Skyrim Data layout at the archive root.
import fs from 'node:fs';
import path from 'node:path';
import {makeESP} from './lib/esp.mjs';
import {makeZip} from './lib/zip.mjs';
import {addFile, sha256, jsonBuffer} from './lib/package-files.mjs';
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
  for (const [dependency, name] of [[ 'spdlog', 'spdlog' ], [ 'fmt', 'fmt' ], [ 'directxtk', 'DirectXTK' ],
                                    [ 'rapidcsv', 'rapidcsv' ]])
    licenses.push([ `${name}.txt`, path.join(dependencies, 'share', dependency, 'copyright') ]);
  for (const [name, file] of licenses)
    addFile(entries, `Docs/Windowsill/licenses/${name}`, file);
}
// Package the generated ESP, runtime files, and licenses as one installable archive.
export function createModPackage({dll, bundle, dependencies, root = projectRoot, profilingBuildId}) {
  const entries = new Map([ [ 'Windowsill.esp', makeESP() ] ]);
  addFile(entries, 'SKSE/Plugins/Windowsill.dll', dll);
  for (const name of ['Windowsill.ini', 'Windowsill.apertures'])
    addFile(entries, `SKSE/Plugins/${name}`, path.join(root, 'config', name));
  addLicenses(entries, root, bundle, dependencies);
  if (profilingBuildId) {
    if (!/^windowsill-source:[a-f0-9]{64}$/.test(profilingBuildId) ||
        !entries.get('SKSE/Plugins/Windowsill.dll').includes(Buffer.from(profilingBuildId)))
      throw Error('Profiling build identity does not match the packaged DLL');
    const iniName = 'SKSE/Plugins/Windowsill.ini';
    const ini = entries.get(iniName).toString('utf8');
    if ((ini.match(/^PerformanceProfiling\s*=/gm) ?? []).length !== 1)
      throw Error('Profiling package requires exactly one PerformanceProfiling setting');
    entries.set(iniName,
                Buffer.from(ini.replace(/^PerformanceProfiling\s*=[^\r\n]*/m, 'PerformanceProfiling=1')));
    entries.set('Docs/Windowsill/profiling-build.json', jsonBuffer({
                  schema : 1,
                  build_id : profilingBuildId,
                  dll_sha256 : sha256(entries.get('SKSE/Plugins/Windowsill.dll')),
                  profiling_enabled : true,
                  trace_schema : 1,
                }));
  }
  const directory = path.join(root, 'dist');
  fs.mkdirSync(directory, {recursive : true});
  const filename = path.join(directory, profilingBuildId ? modArchiveName.replace(/\.zip$/, '-profiling.zip')
                                                         : modArchiveName);
  const data = makeZip(entries);
  fs.writeFileSync(filename, data);
  return {filename, bytes : data.length, files : entries.size};
}
// Read the Release DLL and dependency locations from the command line.
function main(arguments_) {
  const [dll, bundle, dependencies, option, profilingBuildId] = arguments_;
  if (!dll || !bundle || !dependencies)
    throw Error(
        'Usage: node tools/package.mjs <DLL> <CommonLib bundle> <vcpkg dependency tree> [--profiling build-id]');
  if ((option && option !== '--profiling') || (option && !profilingBuildId))
    throw Error('Expected --profiling followed by the compiled source build identity');
  const result = createModPackage({dll, bundle, dependencies, profilingBuildId});
  console.log(`Created ${result.filename} (${result.bytes} bytes; ${result.files} files)`);
}
if (isMain(import.meta.url))
  main(process.argv.slice(2));
