// Capture native material evidence and independent manual labels for every available reference and binding.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import {execFile} from 'node:child_process';
import {promisify} from 'node:util';
import {EditorService, defaultHelper} from './aperture-editor/service.mjs';
import {steamDataFolders, readAsset} from './aperture-editor/assets.mjs';
import {readMask} from './aperture-editor/model.mjs';
import {apertureReferences, requiredMissingReferences} from './validate-apertures.mjs';
import {projectRoot} from './lib/project.mjs';

const execute = promisify(execFile);

// Fingerprint source contents and references without incorporating identities into detector inputs.
function digest(bytes) {
  return crypto.createHash('sha256').update(bytes).digest('hex');
}

// Export exact material bindings, bounded native captures, and manually authored expected pixels.
async function main() {
  const sources = [], argumentsList = process.argv.slice(2);
  let output = path.join(projectRoot, 'build/aperture-corpus'), profiles, helper = defaultHelper;
  for (let index = 0; index < argumentsList.length; ++index) {
    const argument = argumentsList[index];
    if (argument === '--source')
      sources.push(path.resolve(argumentsList[++index]));
    else if (argument === '--output')
      output = path.resolve(argumentsList[++index]);
    else if (argument === '--profiles')
      profiles = path.resolve(argumentsList[++index]);
    else if (argument === '--helper')
      helper = path.resolve(argumentsList[++index]);
    else
      throw Error(`Unknown argument: ${argument}`);
  }
  if (!sources.length)
    sources.push(...steamDataFolders());
  const editorProfiles =
      path.join(projectRoot, 'build/aperture-editor-output/SKSE/Plugins/Windowsill.apertures');
  profiles ??=
      fs.existsSync(editorProfiles) ? editorProfiles : path.join(projectRoot, 'config/Windowsill.apertures');
  const profileText = fs.readFileSync(profiles, 'utf8');
  const references = apertureReferences(profileText, path.join(projectRoot, 'tests/fixtures/apertures'));
  const service = new EditorService({sources, helper, output : path.join(output, 'profiles')});
  service.scan();
  fs.mkdirSync(output, {recursive : true});
  const variants = [], missing = [], fingerprints = new Map();
  const provenance =
      {referenceProfiles : profiles, referenceProfilesSHA256 : digest(profileText), variants, missing};
  for (const reference of references) {
    const entry = service.entries.find(candidate => {
      if (candidate.texture !== reference.texture)
        return false;
      if (!fingerprints.has(candidate.id))
        fingerprints.set(candidate.id, digest(readAsset(candidate)));
      return fingerprints.get(candidate.id) === reference.diffuseSHA256;
    });
    if (!entry) {
      missing.push(
          {texture : reference.texture, kind : reference.kind, diffuseSHA256 : reference.diffuseSHA256});
      continue;
    }
    const assets = await service.load(entry.id), bindings = service.materialBindings.variants(entry);
    for (const [index, binding] of (bindings.length ? bindings : [ undefined ]).entries()) {
      const stem = `${reference.kind}-${reference.diffuseSHA256}-${index}`;
      const channels = {
        diffuse : assets.diffuse,
        normal : binding ? (binding.normal ? readAsset(binding.normal) : null) : assets.normal,
        environment : binding?.environmentMask ? readAsset(binding.environmentMask) : assets.environmentMask,
        glow : binding?.glow ? readAsset(binding.glow) : assets.glow,
        material : assets.materialMask
      };
      const maps = {};
      for (const [name, bytes] of Object.entries(channels)) {
        if (!bytes)
          continue;
        const file = path.join(output, `${stem}-${name}.dds`);
        fs.writeFileSync(file, bytes);
        maps[name] = {file, sha256 : digest(bytes)};
      }
      const args = [
        'analyze',
        ...['diffuse', 'normal', 'environment', 'glow', 'material'].map(name => maps[name]?.file ?? '-')
      ];
      const {stdout} = await execute(
          helper, args,
          {encoding : 'buffer', windowsHide : true, timeout : 180000, maxBuffer : 24 * 1024 * 1024});
      const width = stdout.readUInt32LE(0), height = stdout.readUInt32LE(4), stride = stdout.readUInt32LE(12);
      if (stride !== 16 || stdout.length !== 24 + width * height * 17)
        throw Error('Invalid native capture');
      const analysis = path.join(output, stem + '.analysis');
      fs.writeFileSync(analysis, stdout);
      const section = reference.section ?? {
        text : `MaskSize=${reference.width},${reference.height}\n` +
                   reference.rows.map(([ row, ...runs ]) => `MaskRow=${row} ${runs.join(',')}`).join('\n')
      };
      const expected = path.join(output, stem + '.expected');
      fs.writeFileSync(expected, Uint8Array.from(readMask(section, width, height), value => value ? 255 : 0));
      variants.push({
        texture : reference.texture,
        hash : reference.diffuseSHA256,
        kind : reference.kind,
        index,
        width,
        height,
        maps,
        analysis,
        expected,
        captureSHA256 : digest(stdout)
      });
      fs.writeFileSync(path.join(output, 'variants.json'), JSON.stringify(provenance, null, 2) + '\n');
      console.log(reference.texture, index);
    }
  }
  if (requiredMissingReferences(missing, variants).length)
    throw Error('Required references are missing; see variants.json');
}

main().catch(error => {
  console.error(error.message);
  process.exitCode = 1;
});
