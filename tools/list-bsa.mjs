import {BsaArchive} from './lib/bsa.mjs';
import {isMain} from './lib/project.mjs';

export function summarizeBsa(filename) {
  const archive = new BsaArchive(filename);
  try {
    return {
      version : archive.version,
      folders : archive.folderCount,
      files : archive.fileCount,
      windowNames : archive.entries.map(entry => entry.basename).filter(name => /window/i.test(name)),
      windowDirs : archive.directories.filter(name => /window/i.test(name)),
    };
  } finally {
    archive.close();
  }
}
function main(arguments_) {
  if (!arguments_[0])
    throw Error('Usage: list-bsa.mjs <BSA>');
  console.log(JSON.stringify(summarizeBsa(arguments_[0]), null, 2));
}
if (isMain(import.meta.url))
  main(process.argv.slice(2));
