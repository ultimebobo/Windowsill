// Package project sources and the corresponding sources of linked dependencies.
import fs from 'node:fs';
import path from 'node:path';
import {execFileSync} from 'node:child_process';
import {makeZip} from './lib/zip.mjs';
import {addFile, addTree, jsonBuffer, sha256} from './lib/package-files.mjs';
import {projectRoot, release, dependencyArchives, sourceArchiveName, isMain} from './lib/project.mjs';

// Collect source trees and the maintained build, usage, and licensing documents.
function addProjectSources(entries, root) {
  for (const name of ['src', 'tests', 'tools', 'config', 'licenses'])
    addTree(entries, path.join(root, name), name);
  for (const name of ['CMakeLists.txt', 'Build.ps1', 'Build-Dependencies.ps1', 'README.md', 'ARCHITECTURE.md',
                      'THIRD_PARTY.md', 'LICENSE', '.gitignore',
                      '.clang-format'])
    addFile(entries, name, path.join(root, name));
}
// Include the dependency checkout and record its revision when Git is available.
function addCommonLibSources(entries, commonlib) {
  const prefix = 'external/CommonLibSSE-NG';
  if (!fs.existsSync(path.join(commonlib, '.git'))) {
    addTree(entries, commonlib, prefix, name => name !== '.git');
    return 'see SOURCE-MANIFEST.json from original distribution';
  }
  const git = arguments_ => execFileSync('git', arguments_, {cwd : commonlib, encoding : 'utf8'});
  const revision = git([ 'rev-parse', 'HEAD' ]).trim();
  const files = git([ 'ls-files', '-z' ]).split('\0').filter(Boolean);
  for (const file of files) {
    const fullPath = path.join(commonlib, file);
    if (fs.statSync(fullPath).isFile())
      addFile(entries, `${prefix}/${file}`, fullPath);
  }
  // The CommonLib Git tree contains only a gitlink for the OpenVR SDK.
  for (const file of ['LICENSE', 'headers/openvr.h', 'lib/win64/openvr_api.lib']) {
    const relative = `extern/openvr/${file}`;
    addFile(entries, `${prefix}/${relative}`, path.join(commonlib, relative));
  }
  return revision;
}
// Include upstream archives and record hashes for their source manifest.
function addDependencyArchives(entries, root, downloads) {
  const manifest = [];
  for (const archive of dependencyArchives) {
    const candidates =
        [ path.join(root, 'third_party/dist', archive), downloads ? path.join(downloads, archive) : '' ];
    const file = candidates.find(candidate => candidate && fs.existsSync(candidate));
    if (!file)
      throw Error('Missing corresponding source: ' + archive);
    const body = fs.readFileSync(file);
    entries.set('third_party/dist/' + archive, body);
    manifest.push({file : archive, sha256 : sha256(body)});
  }
  return manifest;
}
// Include dependency port files, notices, and the installed header-only source.
function addDependencyNotices(entries, root, dependencies, vcpkg) {
  for (const dependency of ['fmt', 'spdlog', 'directxtk', 'rapidcsv']) {
    const local = path.join(root, 'third_party/vcpkg-ports', dependency);
    const original = vcpkg ? path.join(vcpkg, 'ports', dependency) : '';
    const prefix = 'third_party/vcpkg-ports/' + dependency;
    if (fs.existsSync(local))
      addTree(entries, local, prefix);
    else if (original && fs.existsSync(original))
      addTree(entries, original, prefix);
    for (const name of ['copyright', 'vcpkg.spdx.json']) {
      const notice = path.join(dependencies, 'share', dependency, name);
      if (fs.existsSync(notice))
        addFile(entries, `third_party/notices/${dependency}/${name}`, notice);
    }
  }
  addFile(entries, 'third_party/rapidcsv/rapidcsv.h', path.join(dependencies, 'include/rapidcsv.h'));
}
// Write a corresponding-source ZIP from explicit project and dependency inputs.
export function createSourcePackage({commonlib, dependencies, downloads, vcpkg, root = projectRoot}) {
  const entries = new Map();
  addProjectSources(entries, root);
  const revision = addCommonLibSources(entries, commonlib);
  const archives = addDependencyArchives(entries, root, downloads);
  addDependencyNotices(entries, root, dependencies, vcpkg);
  entries.set('SOURCE-MANIFEST.json', jsonBuffer({
                commonlib : {
                  version : release.commonLibVersion,
                  revision,
                  source : 'https://github.com/alandtse/CommonLibSSE-NG'
                },
                archives,
                rapidcsvHeaderSHA256 : sha256(entries.get('third_party/rapidcsv/rapidcsv.h')),
              }));
  const directory = path.join(root, 'dist');
  fs.mkdirSync(directory, {recursive : true});
  const filename = path.join(directory, sourceArchiveName);
  fs.writeFileSync(filename, makeZip(entries));
  return {filename, files : entries.size, revision};
}
// Parse command-line inputs and report the generated source distribution.
function main(arguments_) {
  const [commonlib, dependencies, downloads, vcpkg] = arguments_;
  if (!commonlib || !dependencies)
    throw Error(
        'Usage: source-package.mjs <CommonLib source> <installed dependencies> [vcpkg downloads] [vcpkg root]');
  const result = createSourcePackage({commonlib, dependencies, downloads, vcpkg});
  console.log(`Created source distribution: ${result.files} files, CommonLib ${result.revision}`);
}
if (isMain(import.meta.url))
  main(process.argv.slice(2));
