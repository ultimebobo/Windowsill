// Export the renderer's source-only material statistics and persist a reproducible training manifest.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import {execFile} from 'node:child_process';
import {promisify} from 'node:util';

const execute = promisify(execFile);
const corpus = JSON.parse(fs.readFileSync(process.argv[2] ?? 'build/aperture-corpus/variants.json', 'utf8'));
const variants = Array.isArray(corpus) ? corpus : corpus.variants;
const manifestFile = path.resolve(process.argv[3] ?? 'build/aperture-corpus/manifest.json');
const executable = path.resolve('build/Release/WindowsillApertureAnalysis.exe');
const fingerprint = crypto.createHash('sha256');
for (const source of ['src/windows/ApertureMaterialFeatures.h', 'src/windows/ApertureHeight.h',
                      'src/windows/EdgeAperture.h', 'tools/ApertureAnalysis.cpp'])
  fingerprint.update(fs.readFileSync(source));
const version = fingerprint.digest('hex');
for (let start = 0; start < variants.length; start += 3) {
  await Promise.all(variants.slice(start, start + 3).map(async material => {
    const destination = material.analysis + '.features', signature = destination + '.version';
    const captureHash = crypto.createHash('sha256').update(fs.readFileSync(material.analysis)).digest('hex');
    const identity = version + ':' + captureHash;
    if (!fs.existsSync(destination) || !fs.existsSync(signature) ||
        fs.readFileSync(signature, 'utf8') !== identity) {
      await execute(executable, [ material.analysis, destination, '--features' ],
                    {windowsHide : true, timeout : 180000});
      fs.writeFileSync(signature, identity);
    }
    material.features = destination;
    console.log(material.texture, material.index);
  }));
}
fs.mkdirSync(path.dirname(manifestFile), {recursive : true});
fs.writeFileSync(manifestFile, JSON.stringify({
  descriptorVersion : 1,
  descriptorSourceSHA256 : version,
  referenceProfiles : corpus.referenceProfiles,
  referenceProfilesSHA256 : corpus.referenceProfilesSHA256,
  variants
},
                                              null, 2) +
                                   '\n');
