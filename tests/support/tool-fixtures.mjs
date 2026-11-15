// Create local binary and packaging fixtures for the Node tool tests.
import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';

// Create an isolated workspace under the ignored build directory.
export function temporaryWorkspace(root) {
  const build = path.join(root, 'build');
  fs.mkdirSync(build, {recursive : true});
  return fs.mkdtempSync(path.join(build, 'tool-tests-'));
}
// Write a fixture file and create its parent directories.
export function writeFixture(root, relative, data) {
  const filename = path.join(root, relative);
  fs.mkdirSync(path.dirname(filename), {recursive : true});
  fs.writeFileSync(filename, data);
  return filename;
}
// Encode a sequence of little-endian 32-bit integers.
export function integers(values) {
  const data = Buffer.alloc(values.length * 4);
  values.forEach((value, index) => data.writeUInt32LE(value, index * 4));
  return data;
}
// Build a small Address Library file with the requested header format.
export function addressLibrary(format) {
  const header = integers([ format, 1, 6, 1170, 0 ]);
  if (format === 5)
    return Buffer.concat([ header, Buffer.alloc(64), integers([ 8, 0, 2, 0x100, 0x200 ]) ]);
  return Buffer.concat([
    header, integers([ 0, 8, 2 ]), Buffer.from([ 0x77 ]), integers([ 10, 0x1234 ]), Buffer.from([ 0x91 ])
  ]);
}
// Build a one-file BSA with optional compression.
export function singleAssetBsa({version = 105, compressed = false, name = 'window.dds'} = {}) {
  const body = Buffer.from('glass.dds');
  const directory = Buffer.from('textures\\windows\0');
  const filename = Buffer.from(name + '\0');
  const folderStride = version === 105 ? 24 : 16;
  const payload = compressed ? Buffer.concat([
    integers([ body.length ]),
    version === 105 ? Buffer.concat([ Buffer.from([ body.length << 4 ]), body ]) : zlib.deflateSync(body)
  ])
                             : body;
  const offset = 36 + folderStride + 1 + directory.length + 16 + filename.length;
  const header = Buffer.alloc(36);
  header.write('BSA\0');
  header.writeUInt32LE(version, 4);
  header.writeUInt32LE(36, 8);
  header.writeUInt32LE(compressed ? 4 : 0, 12);
  header.writeUInt32LE(1, 16);
  header.writeUInt32LE(1, 20);
  header.writeUInt32LE(directory.length, 24);
  header.writeUInt32LE(filename.length, 28);
  const folder = Buffer.alloc(folderStride);
  folder.writeUInt32LE(1, 8);
  const file = Buffer.alloc(16);
  file.writeUInt32LE(payload.length, 8);
  file.writeUInt32LE(offset, 12);
  return {
    archive : Buffer.concat(
        [ header, folder, Buffer.from([ directory.length ]), directory, file, filename, payload ]),
    body
  };
}
// Create only the files needed to package an installable mod ZIP.
export function createModPackagingInputs(root) {
  writeFixture(root, 'LICENSE', 'Windowsill license fixture');
  for (const name of ['Windowsill.ini', 'Windowsill.apertures'])
    writeFixture(root, 'config/' + name, name);
  for (const name of ['CommonLibSSE-NG.txt', 'CommonLibSSE-NG-MIT.txt', 'CommonLibSSE-NG-EXCEPTIONS.md'])
    writeFixture(root, 'licenses/' + name, name);
  const dependencies = path.join(root, 'dependencies');
  for (const name of ['fmt', 'spdlog', 'directxtk', 'rapidcsv'])
    writeFixture(dependencies, `share/${name}/copyright`, name);
  const bundle = path.join(root, 'commonlib');
  return {root, bundle, dependencies, dll : writeFixture(root, 'fixture.dll', 'DLL fixture')};
}

// Add source trees and upstream dependency inputs for the source distribution.
export function createSourcePackagingInputs(root) {
  const {bundle : commonlib, dependencies} = createModPackagingInputs(root);
  for (const directory of ['tests', 'tools'])
    fs.mkdirSync(path.join(root, directory), {recursive : true});
  for (const name of ['CMakeLists.txt', 'Build.ps1', 'Build-Dependencies.ps1', 'README.md', 'ARCHITECTURE.md',
                      'VALIDATION.md', 'IMPLEMENTATION_PLAN.md', 'THIRD_PARTY.md', '.gitignore', '.clang-format'])
    writeFixture(root, name, name);
  writeFixture(root, 'src/example.cpp', 'source fixture');
  writeFixture(commonlib, 'example.cpp', 'CommonLib fixture');
  writeFixture(dependencies, 'include/rapidcsv.h', 'header fixture');
  for (const archive of ['fmtlib-fmt-12.1.0.tar.gz', 'gabime-spdlog-v1.17.0.tar.gz',
                         'Microsoft-DirectXTK-oct2025.tar.gz'])
    writeFixture(root, 'third_party/dist/' + archive, archive);
  return {root, commonlib, dependencies};
}
