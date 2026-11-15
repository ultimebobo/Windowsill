// Prepare compact architectural context from a local Navmesh Generator scene.
import fs from 'node:fs';
import path from 'node:path';
import {isMain} from './lib/project.mjs';
import {captureSceneAnchors, readGeometry} from './placement-editor/geometry.mjs';
import {formId, readCapture} from './placement-editor/model.mjs';

// Preserve relevant architecture, including custom models used by captured references.
function architecture(mesh, owners) {
  const {formId: owner = '', model = ''} = mesh.provenance ?? {};
  return mesh.layer === 'Terrain' || owners.has(owner.toUpperCase()) ||
         /(?:^|[\\/])architecture(?:[\\/]|$)|(?:wall|tower|archway|ceiling|roof|floor|stair|facade|column|pillar|bridge|gate|window|entrance)/i.test(model);
}

// Copy only selected triangle data to a packed GLB that retains Skyrim coordinates.
export function compactScene(geometry, owners) {
  const meshes = geometry.meshes.filter(mesh => architecture(mesh, owners));
  if (!meshes.length) throw Error('No architectural geometry was found in this scene.');
  const layers = new Map();
  const nodes = [], meshList = [], bufferViews = [], accessors = [], binary = [];
  let byteOffset = 0;

  // Add an aligned buffer view and its typed glTF accessor.
  const pack = (values, componentType, count, type, bounds) => {
    const bytes = Buffer.from(values.buffer, values.byteOffset, values.byteLength);
    const padding = Buffer.alloc((4 - bytes.byteLength % 4) % 4);
    bufferViews.push({buffer: 0, byteOffset, byteLength: bytes.byteLength});
    accessors.push({bufferView: bufferViews.length - 1, componentType, count, type, ...bounds});
    binary.push(bytes, padding);
    byteOffset += bytes.byteLength + padding.byteLength;
    return accessors.length - 1;
  };
  for (const mesh of meshes) {
    const position = pack(mesh.positions, 5126, mesh.positions.length / 3, 'VEC3',
                          {min: mesh.low, max: mesh.high});
    const small = mesh.positions.length / 3 <= 65536;
    const indexData = small ? Uint16Array.from(mesh.indices) : Uint32Array.from(mesh.indices);
    const indices = pack(indexData, small ? 5123 : 5125, indexData.length, 'SCALAR');
    meshList.push({primitives: [{attributes: {POSITION: position}, indices}]});
    if (!layers.has(mesh.layer)) layers.set(mesh.layer, []);
    layers.get(mesh.layer).push(nodes.length);
    nodes.push({name: mesh.name, mesh: meshList.length - 1, extras: {provenance: mesh.provenance}});
  }
  const roots = [];
  for (const [name, children] of layers) {
    roots.push(nodes.length);
    nodes.push({name, children, extras: {layer: name}});
  }
  const json = Buffer.from(JSON.stringify({
    asset: {version: '2.0', generator: 'windowsill-placement'}, scene: 0, scenes: [{nodes: roots}],
    nodes, meshes: meshList, bufferViews, accessors, buffers: [{byteLength: byteOffset}]
  }));
  const jsonPadding = Buffer.alloc((4 - json.length % 4) % 4, 0x20);
  const jsonLength = json.length + jsonPadding.length;
  const header = Buffer.alloc(20), chunk = Buffer.alloc(8);
  header.writeUInt32LE(0x46546c67, 0);
  header.writeUInt32LE(2, 4);
  header.writeUInt32LE(28 + jsonLength + byteOffset, 8);
  header.writeUInt32LE(jsonLength, 12);
  header.writeUInt32LE(0x4e4f534a, 16);
  chunk.writeUInt32LE(byteOffset, 0);
  chunk.writeUInt32LE(0x004e4942, 4);
  return Buffer.concat([header, json, jsonPadding, chunk, ...binary]);
}

// Verify that an export aligns with the capture before marking it for automatic loading.
export function prepareSceneGeometry(geometry, snapshot, side) {
  const surfaces = snapshot[side];
  const owners = new Set(surfaces.map(surface => surface.owner).filter(Number.isInteger).map(formId));
  if (side === 'exterior') {
    for (const owner of snapshot.buildingSelection?.owners ?? []) {
      if (Number.isInteger(owner)) owners.add(formId(owner));
    }
  }
  if (surfaces.some(surface => surface.model && Number.isInteger(surface.owner))) {
    const anchors = captureSceneAnchors(geometry, snapshot, side);
    if (!anchors.size) {
      throw Error('No captured window reference lines up with this export. Check the exported cell and mod profile.');
    }
    for (const mesh of anchors) owners.add(mesh.provenance.formId.toUpperCase());
  } else if (owners.size && !geometry.meshes.some(mesh => owners.has(mesh.provenance?.formId?.toUpperCase()))) {
    throw Error('No reference IDs overlap this capture. Check the exported cell and mod profile.');
  }
  return compactScene(geometry, owners);
}

// Prepare one interior or exterior context for the editor's local capture library.
async function main([captureFile, inputFile, side, directory = 'build/placement-editor/geometry', title]) {
  if (!captureFile || !inputFile || !['interior', 'exterior'].includes(side)) {
    throw Error('Usage: node tools/placement-scene.mjs <mapping JSON> <scene.glb> <interior|exterior> [geometry directory] [title]');
  }
  const capture = await readCapture(JSON.parse(fs.readFileSync(captureFile, 'utf8')));
  const bytes = fs.readFileSync(inputFile);
  const geometry = readGeometry(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength));
  const output = prepareSceneGeometry(geometry, capture.snapshot, side);
  const folder = path.join(directory, formId(capture.snapshot.cell));
  fs.mkdirSync(folder, {recursive: true});
  const file = path.join(folder, `${side}.glb`);
  fs.writeFileSync(file + '.tmp', output);
  fs.renameSync(file + '.tmp', file);
  const metadataPath = inputFile + '.metadata.json';
  const metadata = fs.existsSync(metadataPath) ? JSON.parse(fs.readFileSync(metadataPath, 'utf8')) : null;
  const scene = metadata?.metadata?.selected_cell;
  const manifest = {inputFingerprint: capture.fingerprint, editorId: scene?.editor_id, title: title?.trim()};
  const manifestPath = path.join(folder, `${side}.json`);
  fs.writeFileSync(manifestPath + '.tmp', JSON.stringify(manifest) + '\n');
  fs.renameSync(manifestPath + '.tmp', manifestPath);
  console.log(`Prepared ${file} (${(output.length / 1024 ** 2).toFixed(1)} MiB).`);
}

if (isMain(import.meta.url)) await main(process.argv.slice(2));
