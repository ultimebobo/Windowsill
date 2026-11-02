import fs from 'node:fs';
import {PEImage} from './lib/pe-image.mjs';
import {isMain} from './lib/project.mjs';

// Read exported SKSEPluginVersionData without loading or executing the DLL.
export function readSKSEMetadata(data) {
  const image = new PEImage(data);
  const exported = image.findExport('SKSEPlugin_Version');
  const version = image.u32(exported + 4);
  const flagsEx = image.u32(exported + 0x304), flags = image.u32(exported + 0x308);
  return {
    dataVersion : image.u32(exported),
    name : image.stringAt(exported + 8),
    version : [ version >>> 24, (version >>> 16) & 255, (version >>> 4) & 4095, version & 15 ].join('.'),
    flags,
    flagsEx,
    addressLibrary : Boolean(flags & 1),
    addressLibraryV5 : Boolean(flagsEx & 2),
    // SKSE's post-629 gate accepts updated layouts or the NG multi-layout flag.
    passesPost629StructGate : !(flags & 3) || Boolean(flags & 4) || Boolean(flagsEx & 1),
  };
}
function main(arguments_) {
  if (!arguments_[0])
    throw Error('Usage: skse-metadata.mjs <DLL>');
  console.log(JSON.stringify(readSKSEMetadata(fs.readFileSync(arguments_[0])), null, 2));
}
if (isMain(import.meta.url))
  main(process.argv.slice(2));
