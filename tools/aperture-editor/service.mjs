// Discover and decode textures, then validate and save authored profiles.
import fs from 'node:fs';
import path from 'node:path';
import os from 'node:os';
import crypto from 'node:crypto';
import {execFile} from 'node:child_process';
import {promisify} from 'node:util';
import {projectRoot} from '../lib/project.mjs';
import {discoverTextures, readAsset, findCompanion, isAuxiliaryApertureTexture, steamDataFolders} from './assets.mjs';
import {sections, findProfile, readMask, mergeMask, decodeRows, encodeRows} from './model.mjs';
import {MaterialBindings} from '../lib/nif-textures.mjs';

const execute = promisify(execFile);
export const defaultHelper = path.join(projectRoot, 'build/bin/Release/WindowsillTextureTool.exe');
// Fingerprint the source assets and authored revision used for a saved label.
const hash = buffer => crypto.createHash('sha256').update(buffer).digest('hex');
const detector = 'src/windows/TextureAperture.hlsl';
const detectorSources = [detector, 'src/windows/TextureAperture.h', 'src/windows/EdgeAperture.h',
                         'src/windows/ApertureContour.h', 'src/windows/RectangularAperture.h',
                         'src/windows/ApertureMaterialModel.h', 'src/windows/ApertureMaterialModel.hlsl',
                         'src/windows/ApertureMaterialWeights.h', 'src/windows/ApertureMaterialFeatures.h',
                         'src/windows/ApertureHeight.h', 'src/windows/ApertureEvidence.h'];
// Fingerprint both GPU classification and the shared CPU boundary fitting implementation.
function detectorHash() {
  const parts = [];
  for (const source of detectorSources) {
    parts.push(Buffer.from(source + '\0'), fs.readFileSync(path.join(projectRoot, source)));
  }
  return hash(Buffer.concat(parts));
}

// Decode one DDS or run the shared in-game detector in the native helper.
export async function textureOperation(helper, mode, diffuse, normal, signal, environmentMask, glow, materialMask) {
  signal?.throwIfAborted();
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), 'windowsill-texture-'));
  const diffuseFile = path.join(directory, 'diffuse.dds');
  const normalFile = path.join(directory, 'normal.dds');
  const environmentMaskFile = path.join(directory, 'environment-mask.dds');
  const glowFile = path.join(directory, 'glow.dds');
  const materialMaskFile = path.join(directory, 'material-mask.dds');
  const companionFiles = [[normalFile, normal], [environmentMaskFile, environmentMask],
                          [glowFile, glow], [materialMaskFile, materialMask]];
  try {
    fs.writeFileSync(diffuseFile, diffuse);
    const args = [ mode, diffuseFile ];
    if (mode === 'auto' || mode === 'classify') {
      for (const [file, bytes] of companionFiles) {
        if (bytes)
          fs.writeFileSync(file, bytes);
        args.push(bytes ? file : '-');
      }
    }
    const {stdout} = await execute(
        helper, args,
        {encoding : 'buffer', windowsHide : true, maxBuffer : 280 * 1024 * 1024, timeout : 180000, signal});
    const width = stdout.readUInt32LE(0), height = stdout.readUInt32LE(4);
    const channels = mode === 'auto' ? 1 : 4;
    if (stdout.length !== 8 + width * height * channels)
      throw Error('Invalid texture helper output');
    return {width, height, pixels : stdout.subarray(8)};
  } catch (error) {
    if (error.code === 'ENOENT')
      throw Error(
          'Build WindowsillTextureTool first: cmake --build build --config Release --target WindowsillTextureTool');
    throw Error(error.stderr?.toString().trim() || error.message);
  } finally {
    for (const file of [diffuseFile, ...companionFiles.map(([file]) => file)])
      fs.rmSync(file, {force : true});
    fs.rmdirSync(directory);
  }
}
export class EditorService {
  // Configure the local source folders, output, and native helper.
  constructor({
    sources = steamDataFolders(),
    output = path.join(projectRoot, 'build/aperture-editor-output'),
    helper = defaultHelper,
    previewOnOpen = false
  } = {}) {
    this.sources = sources.map(p => path.resolve(p));
    this.output = path.resolve(output);
    this.helper = helper;
    this.previewOnOpen = previewOnOpen;
    this.entries = [];
    this.warnings = [];
    this.cache = null;
    this.materialBindings = null;
    this.automaticPreviews = new Map();
  }
  // Locate the editable aperture file within the output mod.
  get apertureFile() {
    return path.join(this.output, 'SKSE/Plugins/Windowsill.apertures');
  }
  // Use shipped profiles until the user creates an output override.
  get profileText() {
    return fs.existsSync(this.apertureFile)
               ? fs.readFileSync(this.apertureFile, 'utf8')
               : fs.readFileSync(path.join(projectRoot, 'config/Windowsill.apertures'), 'utf8');
  }
  // Refresh the texture list and invalidate the last decoded asset.
  scan(sources = this.sources) {
    if (!Array.isArray(sources) || sources.length > 32 ||
        sources.some(p => typeof p !== 'string' || !fs.existsSync(p) || !fs.statSync(p).isDirectory()))
      throw Error('Select existing Data or mod directories (up to 32)');
    this.sources = sources.map(p => path.resolve(p));
    const result = discoverTextures(this.sources, sections(this.profileText).map(s => s.name));
    this.entries = result.entries;
    this.materialBindings = new MaterialBindings(this.sources, this.entries.map(entry => entry.texture));
    this.warnings = result.warnings;
    this.cache = null;
    this.automaticPreviews.clear();
    return this.state();
  }
  // Describe the library without including raw asset data.
  state() {
    return {
      sources : this.sources,
      output : this.output,
      apertureFile : this.apertureFile,
      helperReady : fs.existsSync(this.helper),
      previewOnOpen : this.previewOnOpen,
      warnings : this.warnings,
      entries : this.entries.map(({id, texture, source, root, candidate}) =>
                                     ({id, texture, source, root, candidate}))
    };
  }
  // Load and cache the selected texture and its auxiliary maps.
  async load(id) {
    if (this.cache?.id === id)
      return this.cache;
    const entry = this.entries.find(e => e.id === id);
    if (!entry)
      throw Error('Select a texture from the scanned list');
    const diffuse = readAsset(entry), preview = await textureOperation(this.helper, 'preview', diffuse);
    const binding = this.materialBindings?.variants(entry)[0];
    const normalEntry = binding ? binding.normal : findCompanion(entry, '_n');
    const environmentMaskEntry = binding?.environmentMask ?? findCompanion(entry, '_em');
    const glowEntry = binding?.glow ?? findCompanion(entry, '_g');
    const materialMaskEntry = findCompanion(entry, '_m');
    const normal = normalEntry ? readAsset(normalEntry) : null;
    const environmentMask = environmentMaskEntry ? readAsset(environmentMaskEntry) : null;
    const glow = glowEntry ? readAsset(glowEntry) : null;
    const materialMask = materialMaskEntry ? readAsset(materialMaskEntry) : null;
    this.cache = {id, entry, diffuse, diffuseSHA256 : hash(diffuse), normal, environmentMask, glow, materialMask,
                  preview};
    return this.cache;
  }
  // Reuse a bounded set of previews until scanning or a helper rebuild invalidates them.
  async automatic(id, signal) {
    const current = await this.load(id);
    if (isAuxiliaryApertureTexture(current.entry.texture)) {
      signal?.throwIfAborted();
      // Discovery excludes these textures, so preview zero automatic coverage.
      const {width, height} = current.preview;
      const scale = Math.min(1, 1024 / Math.sqrt(width * height));
      const w = Math.max(1, Math.floor(width * scale)), h = Math.max(1, Math.floor(height * scale));
      return {width : w, height : h, pixels : Buffer.alloc(w * h)};
    }
    const info = fs.statSync(this.helper), version = `${info.size}:${info.mtimeMs}`;
    const key = `${id}:${version}`, cached = this.automaticPreviews.get(key);
    const mask = cached ?? await textureOperation(this.helper, 'auto', current.diffuse, current.normal, signal,
                                                  current.environmentMask, current.glow, current.materialMask);
    signal?.throwIfAborted();
    this.automaticPreviews.delete(key);
    this.automaticPreviews.set(key, mask);
    // Each mask is capped at 1,048,576 texels. Retain at most 16 MiB of preview pixels.
    if (this.automaticPreviews.size > 16)
      this.automaticPreviews.delete(this.automaticPreviews.keys().next().value);
    return mask;
  }
  // Validate and save a scoped mask only against the revision the user loaded.
  async save({id, width, height, rows, model = '', shape = '', expectedRevision}) {
    const current = await this.load(id);
    if (width !== current.preview.width || height !== current.preview.height)
      throw Error('Mask size does not match texture');
    const previous = this.profileText;
    if (expectedRevision !== hash(previous))
      throw Error('Aperture file changed on disk. Reload the texture before saving.');
    const pixels = decodeRows(rows, width, height);
    const profile = {
      texture : current.entry.texture,
      diffuseSHA256 : current.diffuseSHA256,
      diffuseBytes : current.diffuse.length,
      width,
      height,
      rows : encodeRows(pixels, width, height),
      model,
      shape
    };
    const text = mergeMask(previous, profile);
    const temporary = fs.mkdtempSync(path.join(os.tmpdir(), 'windowsill-validate-'));
    try {
      const file = path.join(temporary, 'Windowsill.apertures');
      fs.writeFileSync(file, text);
      await execute(this.helper, [ 'validate', file ], {windowsHide : true});
    } finally {
      fs.rmSync(path.join(temporary, 'Windowsill.apertures'), {force : true});
      fs.rmdirSync(temporary);
    }
    if (hash(this.profileText) !== hash(previous))
      throw Error('Aperture file changed during validation; reload before saving.');
    fs.mkdirSync(path.dirname(this.apertureFile), {recursive : true});
    if (fs.existsSync(this.apertureFile))
      fs.copyFileSync(this.apertureFile, this.apertureFile + '.bak');
    const pending = this.apertureFile + '.tmp';
    fs.writeFileSync(pending, text);
    fs.renameSync(pending, this.apertureFile);
    // Portable labels contain no texture pixels, only hashes and authored masks.
    const labelDir = path.join(this.output, 'Windowsill-labels');
    fs.mkdirSync(labelDir, {recursive : true});
    const label = {
      ...profile,
      schema : 1,
      normalSHA256 : current.normal ? hash(current.normal) : null,
      environmentMaskSHA256 : current.environmentMask ? hash(current.environmentMask) : null,
      glowSHA256 : current.glow ? hash(current.glow) : null,
      materialMaskSHA256 : current.materialMask ? hash(current.materialMask) : null,
      detector,
      detectorSources,
      detectorSHA256 : detectorHash()
    };
    const labelFile = path.join(labelDir, hash(profile.diffuseSHA256 + '\n' + model + '\n' + shape).slice(0, 20) +
                                              '.expected.json');
    fs.writeFileSync(labelFile, JSON.stringify(label, null, 2) + '\n');
    return {file : this.apertureFile, label : labelFile, revision : hash(text)};
  }
  // Return the authored scope and optionally raw pixels for the browser's binary transport.
  async texture(id, model = '', shape = '', {binary = false} = {}) {
    const current = await this.load(id), {width, height, pixels} = current.preview;
    const text = this.profileText;
    const profile = findProfile(text, current.diffuseSHA256, model, shape);
    return {
      width,
      height,
      rgba : binary ? pixels : pixels.toString('base64'),
      hasProfile : !!profile,
      normal : !!current.normal,
      environmentMask : !!current.environmentMask,
      glow : !!current.glow,
      materialMask : !!current.materialMask,
      rows : encodeRows(readMask(profile, width, height), width, height),
      revision : hash(text)
    };
  }
}
