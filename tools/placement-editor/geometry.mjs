// Read scene geometry and match or pick surfaces in Skyrim coordinates.
import {add, cross, dot, formId, scale, subtract, unit} from './model.mjs';

const positionType = 5126;
const indexTypes = new Map([[5121, Uint8Array], [5123, Uint16Array], [5125, Uint32Array]]);
const sceneLayers = new Set(['Terrain', 'Collision', 'Render fallback']);

// Validate the binary container before making typed views into its mesh data.
function readGlb(bytes) {
  const view = new DataView(bytes);
  if (view.byteLength < 28 || view.getUint32(0, true) !== 0x46546c67 ||
      view.getUint32(4, true) !== 2 || view.getUint32(8, true) !== view.byteLength ||
      view.getUint32(16, true) !== 0x4e4f534a) {
    throw Error('Choose a Navmesh Generator scene.glb.');
  }
  const length = view.getUint32(12, true);
  const header = 20 + length;
  if (header + 8 > view.byteLength || view.getUint32(header + 4, true) !== 0x004e4942 ||
      view.getUint32(header, true) !== view.byteLength - header - 8) {
    throw Error('The scene is missing its embedded geometry.');
  }
  const document = JSON.parse(new TextDecoder().decode(new Uint8Array(bytes, 20, length)));
  if (!['navmesh-generator', 'windowsill-placement'].includes(document.asset?.generator)) {
    throw Error('The scene must be a Navmesh Generator export in Skyrim coordinates.');
  }
  return {document, start: header + 8};
}

// Decode a packed accessor from Navmesh Generator's single embedded buffer.
function accessor(bytes, start, document, index, Type, components) {
  const entry = document.accessors?.[index];
  const buffer = document.bufferViews?.[entry?.bufferView];
  const size = Type.BYTES_PER_ELEMENT;
  const offset = entry?.byteOffset ?? 0;
  const base = buffer?.byteOffset ?? 0;
  const count = entry?.count * components;
  if (!buffer || buffer.buffer !== 0 || buffer.byteStride || entry.sparse ||
      !Number.isSafeInteger(count) || count < 0 || !Number.isSafeInteger(offset) || offset < 0 ||
      !Number.isSafeInteger(base) || base < 0 || (start + base + offset) % size !== 0 ||
      count * size + offset > buffer.byteLength || start + base + offset + count * size > bytes.byteLength) {
    throw Error('Unsupported or invalid scene geometry accessor.');
  }
  return new Type(bytes, start + base + offset, count);
}

// Load only visible architectural context and terrain, excluding navigation overlays.
export function readGeometry(bytes) {
  const {document, start} = readGlb(bytes);
  const meshes = [];
  const roots = document.scenes?.[document.scene ?? 0]?.nodes ?? [];
  let triangleCount = 0;
  for (const rootIndex of roots) {
    const root = document.nodes?.[rootIndex];
    const layer = root?.extras?.layer ?? root?.name;
    if (!sceneLayers.has(layer)) continue;
    for (const nodeIndex of root.children ?? []) {
      const node = document.nodes[nodeIndex];
      if (node.matrix || node.translation || node.rotation || node.scale) {
        throw Error('The scene must contain pretransformed Skyrim coordinates.');
      }
      for (const primitive of document.meshes?.[node.mesh]?.primitives ?? []) {
        const entry = document.accessors?.[primitive.attributes?.POSITION];
        const indexEntry = document.accessors?.[primitive.indices];
        const IndexArray = indexTypes.get(indexEntry?.componentType);
        if ((primitive.mode ?? 4) !== 4 || entry?.componentType !== positionType ||
            entry.type !== 'VEC3' || indexEntry?.type !== 'SCALAR' || !IndexArray) {
          throw Error('The scene contains unsupported triangle data.');
        }
        const positions = accessor(bytes, start, document, primitive.attributes.POSITION, Float32Array, 3);
        const indices = accessor(bytes, start, document, primitive.indices, IndexArray, 1);
        if (indices.length % 3 !== 0 || indices.some(index => index >= entry.count) ||
            !positions.every(Number.isFinite) || !entry.min?.every(Number.isFinite) ||
            !entry.max?.every(Number.isFinite) || entry.min.length !== 3 || entry.max.length !== 3) {
          throw Error('The scene contains invalid triangle geometry.');
        }
        meshes.push({positions, indices, low: entry.min, high: entry.max, layer, name: node.name,
                     provenance: node.extras?.provenance});
        triangleCount += indices.length / 3;
      }
    }
  }
  if (!triangleCount) throw Error('The scene has no render, collision or terrain geometry.');
  return {meshes, triangleCount};
}

// Normalize export and capture model paths for comparison.
function modelPath(path) {
  return typeof path === 'string' ? path.toLowerCase().replaceAll('\\', '/').replace(/^meshes\//, '') : '';
}

// Ignore the load-order slot of a light reference while retaining its local record ID.
function sceneReferenceKey(reference) {
  return /^FE[0-9A-F]{6}$/.test(reference) ? `FE:${reference.slice(-3)}` : reference;
}

// Find meshes anchored by reference, model and position even when light slots differ between loaders.
export function sceneAnchorMeshes(geometry, surfaces) {
  const meshesByReference = new Map();
  for (const mesh of geometry.meshes) {
    const reference = mesh.provenance?.formId;
    if (typeof reference !== 'string') continue;
    const key = sceneReferenceKey(reference.toUpperCase());
    if (!meshesByReference.has(key)) meshesByReference.set(key, []);
    meshesByReference.get(key).push(mesh);
  }
  const tolerance = 8; // Allow small differences between export and render bounds.
  const anchors = new Set();
  for (const surface of surfaces) {
    const model = modelPath(surface.model);
    if (!model || !Number.isInteger(surface.owner)) continue;
    const candidates = meshesByReference.get(sceneReferenceKey(formId(surface.owner))) ?? [];
    for (const mesh of candidates) {
      if (model === modelPath(mesh.provenance.model) &&
          surface.center.every((value, axis) => value >= mesh.low[axis] - tolerance &&
                                                value <= mesh.high[axis] + tolerance)) {
        anchors.add(mesh);
      }
    }
  }
  return anchors;
}

// Match a scene to the captured references or to a geometrically identical exterior host.
export function captureSceneAnchors(geometry, snapshot, side) {
  const anchors = sceneAnchorMeshes(geometry, snapshot[side]);
  return anchors.size || side !== 'exterior' ? anchors : sceneHostMeshes(geometry, snapshot.exterior, snapshot.host);
}

// Recognize a replacement host reference when its model and window geometry coincide.
function sceneHostMeshes(geometry, surfaces, host) {
  const tolerance = 2;
  const anchors = new Set();
  if (!Number.isInteger(host)) return anchors;
  const hostSurfaces = surfaces.filter(surface => surface.owner === host && modelPath(surface.model));
  if (hostSurfaces.length < 2) return anchors;
  for (const mesh of geometry.meshes) {
    if (typeof mesh.provenance?.formId !== 'string') continue;
    const model = modelPath(mesh.provenance?.model);
    let firstCenter;
    for (const surface of hostSurfaces) {
      if (model !== modelPath(surface.model)) continue;
      const normal = unit(surface.normal);
      const origin = add(surface.center, scale(normal, tolerance));
      const hit = pickGeometry({meshes: [mesh]}, origin, scale(normal, -1), () => true);
      if (!hit || hit.distance > 2 * tolerance || dot(hit.normal, normal) < 0.95) continue;
      if (firstCenter && Math.hypot(...subtract(surface.center, firstCenter)) > 2 * tolerance) {
        anchors.add(mesh);
        break;
      }
      firstCenter ??= surface.center;
    }
  }
  return anchors;
}

// Reject mesh bounds that a picking ray cannot intersect.
function crossesBounds(mesh, origin, direction, limit) {
  let near = 0, far = limit;
  for (let axis = 0; axis < 3; axis++) {
    if (Math.abs(direction[axis]) < 1e-9) {
      if (origin[axis] < mesh.low[axis] || origin[axis] > mesh.high[axis]) return false;
      continue;
    }
    const a = (mesh.low[axis] - origin[axis]) / direction[axis];
    const b = (mesh.high[axis] - origin[axis]) / direction[axis];
    near = Math.max(near, Math.min(a, b));
    far = Math.min(far, Math.max(a, b));
    if (near > far) return false;
  }
  return true;
}

// Intersect a ray with a triangle and return the position and view-facing normal.
function triangleHit(a, b, c, origin, direction) {
  const ab = subtract(b, a), ac = subtract(c, a);
  const p = cross(direction, ac);
  const determinant = dot(ab, p);
  if (Math.abs(determinant) < 1e-7) return null;
  const delta = subtract(origin, a);
  const u = dot(delta, p) / determinant;
  if (u < 0 || u > 1) return null;
  const q = cross(delta, ab);
  const v = dot(direction, q) / determinant;
  if (v < 0 || u + v > 1) return null;
  const distance = dot(ac, q) / determinant;
  if (distance < 0) return null;
  const normal = unit(cross(ab, ac));
  return {distance, center: add(origin, scale(direction, distance)),
          normal: dot(normal, direction) > 0 ? scale(normal, -1) : normal};
}

// Pick the frontmost visible scene surface and leave classification to the author.
export function pickGeometry(geometry, origin, direction, visibleHeight) {
  let closest = null;
  for (const mesh of geometry?.meshes ?? []) {
    if (!crossesBounds(mesh, origin, direction, closest?.distance ?? Infinity)) continue;
    const point = index => mesh.positions.subarray(index * 3, index * 3 + 3);
    for (let i = 0; i < mesh.indices.length; i += 3) {
      const hit = triangleHit(point(mesh.indices[i]), point(mesh.indices[i + 1]), point(mesh.indices[i + 2]),
                              origin, direction);
      if (hit && visibleHeight(hit.center[2]) && (!closest || hit.distance < closest.distance)) closest = hit;
    }
  }
  return closest;
}
