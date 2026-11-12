// Share the project location and release metadata across the build tools.
import path from 'node:path';
import {fileURLToPath} from 'node:url';

export const projectRoot = path.resolve(fileURLToPath(new URL('../..', import.meta.url)));
export const release =
    Object.freeze({version : '0.2.46', companionVersion : 246, commonLibVersion : '15.2.0'});
export const sourceArchiveName = `Windowsill-${release.version}-source.zip`;
export const modArchiveName = `Windowsill-${release.version}-experimental.zip`;
export const dependencyArchives = Object.freeze([
  'fmtlib-fmt-12.1.0.tar.gz',
  'gabime-spdlog-v1.17.0.tar.gz',
  'Microsoft-DirectXTK-oct2025.tar.gz',
]);
// Check whether Node launched this module as the command-line entry point.
export function isMain(moduleUrl) {
  return Boolean(process.argv[1]) && path.resolve(process.argv[1]) === fileURLToPath(moduleUrl);
}
