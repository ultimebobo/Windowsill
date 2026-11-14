// Index loose and archived DDS assets without extracting an entire Skyrim installation.
import fs from 'node:fs';
import path from 'node:path';
import {BsaArchive} from '../lib/bsa.mjs';
import {assetPath} from './model.mjs';

// Mirror automatic scene discovery for auxiliary textures used by overlay meshes.
export function isAuxiliaryApertureTexture(texture) {
  return /(?:_g|_mask|_em|_m)\.dds$/i.test(texture);
}

// Enumerate diffuse textures and textures that already have authored profiles.
export function discoverTextures(roots, known = []) {
  const entries = [], warnings = [], knownNames = new Set(known);
  function add(name, location) {
    try {
      name = assetPath(name);
    } catch {
      return;
    }
    const hasProfile = knownNames.has(name);
    if (!hasProfile && /(?:_n|_s|_g|_m|_sk|_em)\.dds$/i.test(name))
      return;
    entries.push({
      id : entries.length,
      texture : name,
      ...location,
      candidate : hasProfile || /window|win0|winglass/i.test(name)
    });
  }
  for (const root of roots) {
    const loose = [], archives = [];
    function walk(directory) {
      let items;
      try {
        items =
            fs.readdirSync(directory, {withFileTypes : true}).sort((a, b) => a.name.localeCompare(b.name));
      } catch (error) {
        warnings.push(`${directory}: ${error.message}`);
        return;
      }
      for (const item of items) {
        const file = path.join(directory, item.name);
        // Junctions and symlinks are intentionally not followed during scanning.
        if (item.isDirectory() && !item.name.startsWith('.') && !['node_modules', 'SKSE'].includes(item.name))
          walk(file);
        else if (item.isFile() && /\.bsa$/i.test(item.name))
          archives.push(file);
        else if (item.isFile() && /\.dds$/i.test(item.name)) {
          const relative = path.relative(root, file).replaceAll('\\', '/');
          const at = relative.toLowerCase().lastIndexOf('textures/');
          if (at >= 0)
            loose.push({texture : relative.slice(at), file});
          else if (path.basename(root).toLowerCase() === 'textures')
            loose.push({texture : 'textures/' + relative, file});
        }
      }
    }
    walk(root);
    for (const file of archives) {
      let archive;
      try {
        archive = new BsaArchive(file);
        for (const entry of archive.entries)
          add(entry.name, {root, archive : file, entry : entry.name, source : path.basename(file)});
      } catch (error) {
        warnings.push(`${file}: ${error.message}`);
      } finally {
        archive?.close();
      }
    }
    for (const entry of loose)
      add(entry.texture, {root, file : entry.file, source : path.relative(root, entry.file)});
  }
  return {entries, warnings};
}
export function readAsset(entry) {
  if (entry.file)
    return fs.readFileSync(entry.file);
  const archive = new BsaArchive(entry.archive);
  try {
    const found = archive.entries.find(e => e.name === entry.entry);
    if (!found)
      throw Error('Texture no longer exists in archive; rescan the sources');
    return archive.readEntry(found);
  } finally {
    archive.close();
  }
}
// Find a companion from the selected loose or archived texture variant.
export function findCompanion(entry, suffix) {
  const texture = entry.texture.replace(/\.dds$/, suffix + '.dds');
  if (entry.file) {
    const names = fs.readdirSync(path.dirname(entry.file));
    const base = path.basename(texture).toLowerCase();
    const name = names.find(n => n.toLowerCase() === base);
    if (name)
      return {file : path.join(path.dirname(entry.file), name), texture};
  } else {
    const archive = new BsaArchive(entry.archive);
    try {
      const found = archive.entries.find(e => e.name.replaceAll('\\', '/').toLowerCase() === texture);
      if (found)
        return {...entry, entry : found.name, texture};
    } finally {
      archive.close();
    }
  }
  return null;
}
export function steamDataFolders() {
  const steamRoots = [ process.env['ProgramFiles(x86)'], process.env.ProgramFiles ].filter(Boolean).map(
      p => path.join(p, 'Steam'));
  const libraries = new Set(steamRoots);
  for (const root of steamRoots) {
    const vdf = path.join(root, 'steamapps/libraryfolders.vdf');
    if (fs.existsSync(vdf))
      for (const m of fs.readFileSync(vdf, 'utf8').matchAll(/"path"\s+"([^"]+)"/g))
        libraries.add(m[1].replaceAll('\\\\', '\\'));
  }
  const folders = [...libraries ].map(p => path.join(p, 'steamapps/common/Skyrim Special Edition/Data'));
  return [...new Set(
      [ process.env.SKYRIM_DATA_DIR, ...folders ].filter(folder => folder && fs.existsSync(folder))) ];
}
