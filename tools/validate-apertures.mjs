// Compare the renderer's automatic apertures with every available independent manual mask.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import {EditorService, textureOperation} from './aperture-editor/service.mjs';
import {steamDataFolders, readAsset} from './aperture-editor/assets.mjs';
import {sections, readMask, compareMasks, scope} from './aperture-editor/model.mjs';
import {projectRoot, isMain} from './lib/project.mjs';
import {reviewedApertureCoverage} from '../tests/fixtures/ReviewedApertureCoverage.mjs';

// Load shipped masks and finalized fixtures; never use detector output as a reference.
export function apertureReferences(profileText, fixtureDirectory) {
  const references = sections(profileText)
                         .filter(section => {
                           const restrictions = scope(section.text);
                           return !restrictions.model && !restrictions.shape;
                         })
                         .map(section => ({
                                texture : section.name,
                                diffuseSHA256 : section.diffuseSHA256,
                                section,
                                kind : 'shipped'
                              }));
  for (const name of fs.readdirSync(fixtureDirectory).filter(name => name.endsWith('.expected.json'))) {
    references.push(
        {...JSON.parse(fs.readFileSync(path.join(fixtureDirectory, name), 'utf8')), kind : 'fixture'});
  }
  return references;
}

// Measure excess contour length, which exposes ragged edges hidden by area overlap scores.
export function boundaryLength(pixels, width, height) {
  let length = 0;
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      const index = y * width + x, glass = pixels[index] >= 128;
      if (x + 1 < width)
        length += glass !== (pixels[index + 1] >= 128);
      if (y + 1 < height)
        length += glass !== (pixels[index + width] >= 128);
    }
  }
  return length;
}

// Apply independent acceptance criteria, including zero leakage for explicitly opaque textures.
export function apertureAcceptance(metrics, hasGlass, minimum = {
  iou : .95,
  precision : .98,
  recall : .97
}) {
  if (!hasGlass)
    return {passed : metrics.falseGlass === 0, minimum : {falseGlass : 0}};
  return {
    passed : metrics.iou >= minimum.iou && metrics.precision >= minimum.precision &&
                 metrics.recall >= minimum.recall,
    minimum : {iou : minimum.iou, precision : minimum.precision, recall : minimum.recall}
  };
}

// Enforce the requested coverage on each vanilla texture independently, including explicitly opaque inputs.
export function vanillaApertureAcceptance(metrics, hasGlass, pixels) {
  const coverage = hasGlass ? metrics.iou : 1 - metrics.falseGlass / pixels;
  return {
    coverage,
    passed : coverage > .9,
    minimum : {coverage : .9, comparison : 'strictly greater', metric : hasGlass ? 'iou' : 'opaque agreement'}
  };
}

// Require every named texture and fixture while reporting unavailable alternate identities separately.
export function requiredMissingReferences(missing, results) {
  return missing.filter(reference => reference.kind === 'fixture' ||
                                     !results.some(result => result.kind === reference.kind &&
                                                             result.texture === reference.texture));
}

// Exercise the renderer's generator even when discovery policy suppresses an auxiliary preview.
export async function nativeValidationMask(service, id, binding) {
  const assets = await service.load(id);
  const normal = binding ? (binding.normal ? readAsset(binding.normal) : null) : assets.normal;
  const glow = binding?.glow ? readAsset(binding.glow) : assets.glow;
  const environmentMask =
      binding?.environmentMask ? readAsset(binding.environmentMask) : assets.environmentMask;
  return textureOperation(service.helper, 'auto', assets.diffuse, normal, undefined, environmentMask, glow,
                          assets.materialMask);
}

// Evaluate every reference with exact DDS identity and preserve masks for visual review.
export async function validateApertures(
    {sources, output, helper, profiles, requireAll = true, reuseMasks = false, reportOnly = false}) {
  fs.mkdirSync(output, {recursive : true});
  const service = new EditorService({sources, helper, output : path.join(output, 'profiles')});
  const editorProfiles =
      path.join(projectRoot, 'build/aperture-editor-output/SKSE/Plugins/Windowsill.apertures');
  const profileFile =
      profiles ?? (fs.existsSync(editorProfiles) ? editorProfiles
                                                 : path.join(projectRoot, 'config/Windowsill.apertures'));
  const profileText = fs.readFileSync(profileFile, 'utf8');
  const references = apertureReferences(profileText, path.join(projectRoot, 'tests/fixtures/apertures'));
  service.scan();
  const materials = service.materialBindings;
  const results = [], missing = [], digests = new Map();
  for (const reference of references) {
    const entry = service.entries.find(candidate => {
      if (candidate.texture !== reference.texture)
        return false;
      if (!digests.has(candidate.id))
        digests.set(candidate.id, crypto.createHash('sha256').update(readAsset(candidate)).digest('hex'));
      return digests.get(candidate.id) === reference.diffuseSHA256;
    });
    if (!entry) {
      missing.push(
          {texture : reference.texture, diffuseSHA256 : reference.diffuseSHA256, kind : reference.kind});
      continue;
    }
    const materialVariants = materials.variants(entry);
    for (const [materialIndex, binding] of (materialVariants.length ? materialVariants : [
           undefined
         ]).entries()) {
      const started = performance.now();
      const stem = `${reference.kind}-${reference.diffuseSHA256}`;
      const variantStem = `${stem}-material-${materialIndex}`;
      const cached = path.join(output, `${variantStem}.mask`);
      let mask;
      if (reuseMasks && fs.existsSync(cached)) {
        const {preview} = await service.load(entry.id);
        const scale = Math.min(1, 1024 / Math.sqrt(preview.width * preview.height));
        mask = {
          width : Math.max(1, Math.floor(preview.width * scale)),
          height : Math.max(1, Math.floor(preview.height * scale)),
          pixels : fs.readFileSync(cached)
        };
        if (mask.pixels.length !== mask.width * mask.height)
          throw Error(`Invalid cached mask: ${cached}`);
      } else
        mask = await nativeValidationMask(service, entry.id, binding);
      const expected =
          reference.section
              ? readMask(reference.section, mask.width, mask.height)
              : readMask({
                  text :
                      `MaskSize=${reference.width},${reference.height}\n` +
                          reference.rows.map(([ y, ...runs ]) => `MaskRow=${y} ${runs.join(',')}`).join('\n')
                },
                         mask.width, mask.height);
      const metrics = compareMasks(expected, mask.width, mask.height, mask.pixels, mask.width, mask.height);
      const expectedPixels = Uint8Array.from(expected, value => value ? 255 : 0);
      const result = {
        texture : reference.texture,
        diffuseSHA256 : reference.diffuseSHA256,
        kind : reference.kind,
        materialIndex,
        boundMaps : binding ? Object.fromEntries(Object.entries(binding).map(
                                  ([ name, asset ]) => [name, asset?.texture ?? null]))
                            : null,
        width : mask.width,
        height : mask.height,
        ...metrics,
        boundaryLength : boundaryLength(mask.pixels, mask.width, mask.height),
        expectedBoundaryLength : boundaryLength(expectedPixels, mask.width, mask.height),
        ...(reference.kind === 'shipped'
                ? vanillaApertureAcceptance(metrics, expected.some(Boolean), mask.width * mask.height)
                : apertureAcceptance(metrics, expected.some(Boolean),
                                     reviewedApertureCoverage.get(reference.diffuseSHA256))),
        milliseconds : Math.round(performance.now() - started)
      };
      results.push(result);
      fs.writeFileSync(cached, mask.pixels);
      fs.writeFileSync(path.join(output, `${variantStem}.expected`), expectedPixels);
      console.log(
          `${reference.kind} ${reference.texture} material ${materialIndex}: IoU=${metrics.iou.toFixed(4)} ` +
          `precision=${metrics.precision.toFixed(4)} recall=${metrics.recall.toFixed(4)}`);
      fs.writeFileSync(path.join(output, 'report.json'), JSON.stringify({results, missing}, null, 2) + '\n');
    }
  }
  const failures = results.filter(result => !result.passed);
  const requiredMissing = requiredMissingReferences(missing, results);
  const report = {
    passed : failures.length === 0 && (!requireAll || requiredMissing.length === 0),
    minimumVanillaCoverage :
        Math.min(...results.filter(result => result.kind === 'shipped').map(result => result.coverage)),
    vanillaTextures :
        new Set(results.filter(result => result.kind === 'shipped').map(result => result.texture)).size,
    referenceProfiles : profileFile,
    referenceProfilesSHA256 : crypto.createHash('sha256').update(profileText).digest('hex'),
    results,
    missing,
    requiredMissing,
    failures : failures.map(({texture, diffuseSHA256, kind}) => ({texture, diffuseSHA256, kind}))
  };
  fs.writeFileSync(path.join(output, 'report.json'), JSON.stringify(report, null, 2) + '\n');
  if (requireAll && requiredMissing.length)
    throw Error(`Missing ${requiredMissing.length} validation textures; see report.json`);
  if (!reportOnly && failures.length)
    throw Error(`${failures.length} masks fail coverage acceptance; see report.json`);
  return report;
}

// Accept repeatable local source roots and an artifact directory for reproducible offline checks.
async function main() {
  const sources = [], args = process.argv.slice(2);
  let output = path.join(projectRoot, 'build/aperture-validation'), helper, profiles, requireAll = true,
      reuseMasks = false;
  let reportOnly = false;
  for (let index = 0; index < args.length; ++index) {
    const argument = args[index];
    if (argument === '--source')
      sources.push(path.resolve(args[++index]));
    else if (argument === '--output')
      output = path.resolve(args[++index]);
    else if (argument === '--helper')
      helper = path.resolve(args[++index]);
    else if (argument === '--profiles')
      profiles = path.resolve(args[++index]);
    else if (argument === '--allow-missing')
      requireAll = false;
    else if (argument === '--reuse-masks')
      reuseMasks = true;
    else if (argument === '--report-only')
      reportOnly = true;
    else
      throw Error(`Unknown argument: ${argument}`);
  }
  if (!sources.length)
    sources.push(...steamDataFolders());
  await validateApertures({sources, output, helper, profiles, requireAll, reuseMasks, reportOnly});
}

if (isMain(import.meta.url))
  main().catch(error => {
    console.error(error.message);
    process.exitCode = 1;
  });
