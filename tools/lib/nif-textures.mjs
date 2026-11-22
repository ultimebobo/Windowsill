// Discover authored NIF texture-set bindings without relying on companion filename conventions.
import fs from 'node:fs';
import path from 'node:path';
import {BsaArchive} from './bsa.mjs';

// Normalize an authored DDS path while rejecting malformed or non-texture strings.
function texturePath(value) {
  const normalized = value.toLowerCase().replaceAll('\\', '/');
  if (!normalized || /[\x00-\x1f]/.test(normalized) || !normalized.endsWith('.dds') ||
      normalized.split('/').some(part => part === '..'))
    return normalized ? null : '';
  return normalized.startsWith('textures/') ? normalized : 'textures/' + normalized;
}

// Read complete nine-slot shader texture-set records, rejecting partial strings and unrelated binary data.
export function nifTextureSets(bytes, targets) {
  const records = [], unique = new Set();
  for (let offset = 0; offset + 40 <= bytes.length; ++offset) {
    if (bytes.readUInt32LE(offset) !== 9)
      continue;
    let cursor = offset + 4;
    const textures = [];
    for (let slot = 0; slot < 9; ++slot) {
      if (cursor + 4 > bytes.length)
        break;
      const length = bytes.readUInt32LE(cursor);
      cursor += 4;
      if (length > 1024 || cursor + length > bytes.length)
        break;
      const value = texturePath(bytes.toString('utf8', cursor, cursor + length));
      cursor += length;
      if (value === null)
        break;
      textures.push(value);
    }
    if (textures.length !== 9 || !textures[0] || (targets && !targets.has(textures[0])))
      continue;
    const key = textures.join('|');
    if (!unique.has(key)) {
      unique.add(key);
      records.push(textures);
    }
    offset = cursor - 1;
  }
  return records;
}

// Enumerate supported local material sources without following symlinks or scanning dependency directories.
function sourceFiles(root) {
  const files = [];
  // Walk only ordinary source directories and tolerate inaccessible optional folders.
  function visit(directory) {
    let children;
    try {
      children = fs.readdirSync(directory, {withFileTypes : true});
    } catch {
      return;
    }
    for (const child of children) {
      const file = path.join(directory, child.name);
      if (child.isDirectory() && !child.name.startsWith('.') &&
          !['node_modules', 'SKSE'].includes(child.name))
        visit(file);
      else if (child.isFile() && /\.(?:bsa|dds|nif)$/i.test(child.name))
        files.push(file);
    }
  }
  visit(root);
  return files.sort((first, second) => first.localeCompare(second));
}

// Resolve every observed material variant from source mesh bindings; suffix maps remain caller-owned
// fallbacks.
export class MaterialBindings {
  // Limit the lazy source scan to relevant diffuse paths when the caller already knows its corpus.
  constructor(roots, targets) {
    this.roots = roots;
    this.targets = targets ? new Set(targets) : undefined;
    this.bindings = new Map();
    this.assets = new Map();
    this.scanned = false;
  }

  // Index DDS locations and mesh-authored texture slots once for the requested local source roots.
  scan() {
    if (this.scanned)
      return;
    this.scanned = true;
    for (const root of this.roots) {
      const files = sourceFiles(root);
      for (const file of files.filter(file => /\.dds$/i.test(file))) {
        const relative = path.relative(root, file).replaceAll('\\', '/');
        const at = relative.toLowerCase().lastIndexOf('textures/');
        const name = texturePath(at >= 0 ? relative.slice(at) : relative);
        if (name)
          this.addAsset(name, {root, file, texture : name});
      }
      for (const file of files.filter(file => /\.nif$/i.test(file)))
        this.addBindings(fs.readFileSync(file), root);
      for (const file of files.filter(file => /\.bsa$/i.test(file))) {
        let archive;
        try {
          archive = new BsaArchive(file);
          for (const entry of archive.entries) {
            const name = texturePath(entry.name);
            if (name)
              this.addAsset(name, {root, archive : file, entry : entry.name, texture : name});
            if (/\.nif$/i.test(entry.name))
              this.addBindings(archive.readEntry(entry), root);
          }
        } finally {
          archive?.close();
        }
      }
    }
  }

  // Retain all data-source variants so a selected diffuse never silently borrows an unrelated installation.
  addAsset(name, asset) {
    if (!this.assets.has(name))
      this.assets.set(name, []);
    this.assets.get(name).push(asset);
  }

  // Deduplicate complete material bindings independently of mesh names and placement identifiers.
  addBindings(bytes, root) {
    for (const textures of nifTextureSets(bytes, this.targets)) {
      if (!this.bindings.has(textures[0]))
        this.bindings.set(textures[0], []);
      const variants = this.bindings.get(textures[0]);
      if (!variants.some(variant =>
                             variant.root === root && variant.textures.join('|') === textures.join('|')))
        variants.push({root, textures});
    }
  }

  // Resolve actual normal, glow, and environment-mask slots for every material using this diffuse variant.
  variants(entry) {
    this.scan();
    const bindings = this.bindings.get(entry.texture) ?? [];
    const variants = [], unique = new Set();
    for (const binding of bindings.filter(binding => binding.root === entry.root)) {
      // Prefer a bound map from the diffuse archive before considering loose or other same-root assets.
      const resolve = name => {
        const candidates = (this.assets.get(name) ?? []).filter(asset => asset.root === entry.root);
        return candidates.find(asset => asset.archive === entry.archive && !!asset.archive) ??
               candidates.find(asset => asset.file) ?? candidates[0] ?? null;
      };
      const variant = {
        normal : resolve(binding.textures[1]),
        glow : resolve(binding.textures[2]),
        environmentMask : resolve(binding.textures[5])
      };
      const key = [ variant.normal, variant.glow, variant.environmentMask ]
                      .map(asset => asset ? `${asset.file ?? asset.archive}:${asset.entry ?? ''}` : '-')
                      .join('|');
      if (!unique.has(key)) {
        unique.add(key);
        variants.push(variant);
      }
    }
    return variants;
  }
}
