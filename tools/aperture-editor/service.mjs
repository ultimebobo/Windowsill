// Discover and decode textures, then validate and save authored profiles.
import fs from 'node:fs';
import path from 'node:path';
import os from 'node:os';
import crypto from 'node:crypto';
import {execFile} from 'node:child_process';
import {promisify} from 'node:util';
import {projectRoot} from '../lib/project.mjs';
import {discoverTextures, readAsset, findNormal, steamDataFolders} from './assets.mjs';
import {sections, readMask, mergeMask, decodeRows, encodeRows} from './model.mjs';

const execute = promisify(execFile);
export const defaultHelper = path.join(projectRoot, 'build/bin/Release/WindowsillTextureTool.exe');
const hash = buffer => crypto.createHash('sha256').update(buffer).digest('hex');
const detector = 'src/windows/TextureAperture.h';
const detectorHash = () => hash(fs.readFileSync(path.join(projectRoot, detector)));

export async function textureOperation(helper, mode, diffuse, normal) {
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), 'windowsill-texture-'));
  try {
    const file = path.join(directory, 'diffuse.dds');
    fs.writeFileSync(file, diffuse);
    const args = [ mode, file ];
    if (normal) {
      const n = path.join(directory, 'normal.dds');
      fs.writeFileSync(n, normal);
      args.push(n);
    }
    const {stdout} = await execute(
        helper, args,
        {encoding : 'buffer', windowsHide : true, maxBuffer : 280 * 1024 * 1024, timeout : 180000});
    const width = stdout.readUInt32LE(0), height = stdout.readUInt32LE(4);
    const channels = mode === 'preview' ? 4 : 1;
    if (stdout.length !== 8 + width * height * channels)
      throw Error('Invalid texture helper output');
    return {width, height, pixels : stdout.subarray(8)};
  } catch (error) {
    if (error.code === 'ENOENT')
      throw Error(
          'Build WindowsillTextureTool first: cmake --build build --config Release --target WindowsillTextureTool');
    throw Error(error.stderr?.toString().trim() || error.message);
  } finally {
    fs.rmSync(path.join(directory, 'diffuse.dds'), {force : true});
    fs.rmSync(path.join(directory, 'normal.dds'), {force : true});
    fs.rmdirSync(directory);
  }
}
export class EditorService {
  constructor({
    sources = steamDataFolders(),
    output = path.join(projectRoot, 'build/aperture-editor-output'),
    helper = defaultHelper
  } = {}) {
    this.sources = sources.map(p => path.resolve(p));
    this.output = path.resolve(output);
    this.helper = helper;
    this.entries = [];
    this.warnings = [];
    this.cache = null;
  }
  get apertureFile() {
    return path.join(this.output, 'SKSE/Plugins/Windowsill.apertures');
  }
  get profileText() {
    return fs.existsSync(this.apertureFile)
               ? fs.readFileSync(this.apertureFile, 'utf8')
               : fs.readFileSync(path.join(projectRoot, 'config/Windowsill.apertures'), 'utf8');
  }
  scan(sources = this.sources) {
    if (!Array.isArray(sources) || sources.length > 32 ||
        sources.some(p => typeof p !== 'string' || !fs.existsSync(p) || !fs.statSync(p).isDirectory()))
      throw Error('Select existing Data or mod directories (up to 32)');
    this.sources = sources.map(p => path.resolve(p));
    const result = discoverTextures(this.sources, sections(this.profileText).map(s => s.name));
    this.entries = result.entries;
    this.warnings = result.warnings;
    this.cache = null;
    return this.state();
  }
  state() {
    return {
      sources : this.sources,
      output : this.output,
      apertureFile : this.apertureFile,
      helperReady : fs.existsSync(this.helper),
      warnings : this.warnings,
      entries : this.entries.map(({id, texture, source, root, candidate}) =>
                                     ({id, texture, source, root, candidate}))
    };
  }
  async load(id) {
    if (this.cache?.id === id)
      return this.cache;
    const entry = this.entries.find(e => e.id === id);
    if (!entry)
      throw Error('Select a texture from the scanned list');
    const diffuse = readAsset(entry), preview = await textureOperation(this.helper, 'preview', diffuse);
    const normalEntry = findNormal(entry), normal = normalEntry ? readAsset(normalEntry) : null;
    this.cache = {id, entry, diffuse, normal, preview, auto : null};
    return this.cache;
  }
  async automatic(id) {
    const current = await this.load(id);
    const info = fs.statSync(this.helper), version = `${info.size}:${info.mtimeMs}`;
    if (!current.auto || current.autoVersion !== version) {
      current.auto = await textureOperation(this.helper, 'auto', current.diffuse, current.normal);
      current.autoVersion = version;
    }
    return current.auto;
  }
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
      diffuseSHA256 : hash(current.diffuse),
      normalSHA256 : current.normal ? hash(current.normal) : null,
      detector,
      detectorSHA256 : detectorHash()
    };
    const labelFile = path.join(labelDir, hash(profile.texture + '\n' + model + '\n' + shape).slice(0, 20) +
                                              '.expected.json');
    fs.writeFileSync(labelFile, JSON.stringify(label, null, 2) + '\n');
    return {file : this.apertureFile, label : labelFile, revision : hash(text)};
  }
  async texture(id, model = '', shape = '') {
    const current = await this.load(id), {width, height, pixels} = current.preview;
    const text = this.profileText;
    return {
      width,
      height,
      rgba : pixels.toString('base64'),
      normal : !!current.normal,
      rows : encodeRows(readMask(text, current.entry.texture, width, height, model, shape), width, height),
      revision : hash(text)
    };
  }
}
