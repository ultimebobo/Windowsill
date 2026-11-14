// Read mapping captures, identify the main window faces and compare placement labels.

// Add vectors in the capture's native Skyrim coordinate system.
export const add = (a, b) => a.map((value, index) => value + b[index]);
// Subtract two points or directions.
export const subtract = (a, b) => a.map((value, index) => value - b[index]);
// Scale a vector.
export const scale = (vector, factor) => vector.map(value => value * factor);
// Measure projection onto another vector.
export const dot = (a, b) => a.reduce((sum, value, index) => sum + value * b[index], 0);
// Find a normal perpendicular to two directions.
export const cross = ([ax, ay, az], [bx, by, bz]) => [ay * bz - az * by, az * bx - ax * bz, ax * by - ay * bx];
// Normalize a direction, leaving a degenerate one at zero.
export function unit(vector) {
  const length = Math.hypot(...vector);
  return length > 0 ? scale(vector, 1 / length) : [0, 0, 0];
}

// Check that a position or direction contains three finite numbers.
function isVector(value) {
  return Array.isArray(value) && value.length === 3 && value.every(Number.isFinite);
}

// Invert the linear part of a row-major capture transform.
export function inversePoint(matrix, point) {
  if (!Array.isArray(matrix) || matrix.length !== 16 || !matrix.every(Number.isFinite)) return null;
  const rows = [matrix.slice(0, 3), matrix.slice(4, 7), matrix.slice(8, 11)];
  const cofactors = rows.map((_, index) => cross(rows[(index + 1) % 3], rows[(index + 2) % 3]));
  const determinant = dot(rows[0], cofactors[0]);
  if (Math.abs(determinant) < 1e-12) return null;
  const local = subtract(point, [matrix[3], matrix[7], matrix[11]]);
  return [0, 1, 2].map(axis => cofactors.reduce((sum, row, index) => sum + row[axis] * local[index], 0) /
                                    determinant);
}

// Apply a row-major capture transform to an entrance position.
export function transformPoint(matrix, point) {
  if (!Array.isArray(matrix) || matrix.length !== 16 || !matrix.every(Number.isFinite) || !isVector(point)) {
    return null;
  }
  return [0, 1, 2].map(row => dot(matrix.slice(row * 4, row * 4 + 3), point) + matrix[row * 4 + 3]);
}

// Recover the exterior position and outward heading of an existing portal.
export function portalPose(placement, center, roomNormal) {
  if (!placement?.valid) return null;
  const position = inversePoint(placement.portal, center);
  const tip = inversePoint(placement.portal, subtract(center, roomNormal));
  if (!position || !tip) return null;
  const normal = unit(subtract(tip, position));
  return {center: position, normal};
}

// Show the exterior anchor with the wall or slot adjustment, when available.
export function facadePose(placement, center, roomNormal) {
  const pose = portalPose(placement, center, roomNormal);
  return pose && isVector(placement.facadeOffset) ?
      {...pose, center: add(pose.center, placement.facadeOffset)} : pose;
}

// Format runtime FormIDs in the same form as the log and capture filenames.
export const formId = id => id.toString(16).padStart(8, '0').toUpperCase();

// Identify geometry by its captured coordinates and provenance, independently of traversal order.
function surfaceKey(surface) {
  return JSON.stringify([surface.owner ?? null, surface.model ?? '', surface.shape ?? '',
                         surface.center, surface.normal, surface.width, surface.height]);
}

// Preserve each captured surface and its original index for evaluating assignments.
function readSurfaces(surfaces, side) {
  return surfaces.map((surface, index) => {
    if (!isVector(surface?.center) || !isVector(surface.normal) ||
        ![surface.width, surface.height].every(value => Number.isFinite(value) && value > 0)) {
      throw Error(`Invalid ${side} surface ${index + 1}.`);
    }
    return {...surface, index, key: surfaceKey(surface)};
  });
}

// Reconstruct a display rectangle around the actual member surfaces.
function describeOpening(members) {
  const first = members[0];
  const normal = unit(first.normal);
  const tangent = unit(cross([0, 0, 1], normal));
  const span = members.map(surface => dot(subtract(surface.center, first.center), tangent));
  const left = Math.min(...span.map((value, index) => value - members[index].width / 2));
  const right = Math.max(...span.map((value, index) => value + members[index].width / 2));
  const low = Math.min(...members.map(surface => surface.center[2] - surface.height / 2));
  const high = Math.max(...members.map(surface => surface.center[2] + surface.height / 2));
  const center = add(first.center, scale(tangent, (left + right) / 2));
  center[2] = (low + high) / 2;
  const keys = [...new Set(members.map(surface => surface.key))].sort();
  return {...first, center, normal, width: right - left, height: high - low,
          members, keys, id: JSON.stringify(keys)};
}

// Use physical membership when the capture exports it and expose individual surfaces in older captures.
function readOpenings(surfaces, groups, hierarchy, excluded = new Set()) {
  const claimed = new Set();
  const openings = new Map();
  // Add a group only once, including identical duplicate surfaces in old snapshots.
  const append = indices => {
    const members = indices.map(index => surfaces[index]);
    const opening = describeOpening(members);
    const prior = openings.get(opening.id);
    if (prior) prior.members.push(...members);
    else openings.set(opening.id, opening);
    indices.forEach(index => claimed.add(index));
  };
  for (const group of groups ?? []) {
    if (!Array.isArray(group) || !group.length || new Set(group).size !== group.length ||
        group.some(index => !Number.isInteger(index) || !surfaces[index] || claimed.has(index))) {
      throw Error('Invalid physical opening membership.');
    }
    append(group);
  }
  surfaces.forEach((_, index) => {
    if (!claimed.has(index) && !excluded.has(index)) append([index]);
  });
  const floors = new Map();
  for (const row of hierarchy?.rows ?? []) {
    for (const piece of row.pieces) floors.set(piece, row.floor);
  }
  return [...openings.values()].map(opening => ({...opening, floor: floors.get(opening.index)}));
}

// Assign consecutive names for the review list and viewport.
function namedOpenings(openings, prefix) {
  return openings.map((opening, index) => ({...opening, name: `${prefix}${index + 1}`}));
}

// Use the placed reference to keep neighboring assets separate, even when they share a model.
function sameWindowReference(first, second) {
  return first !== second && first.owner > 0 && first.owner === second.owner && first.model === second.model;
}

// Measure how far two faces are separated along the first face's axes.
function faceOffset(face, other) {
  const delta = subtract(other.center, face.center);
  const tangent = unit(cross([0, 0, 1], face.normal));
  return {depth: Math.abs(dot(delta, face.normal)), lateral: Math.abs(dot(delta, tangent)),
          vertical: Math.abs(delta[2])};
}

// Identify a narrow return or bevel at the edge of a much wider face on the same reference.
function isWindowEdge(edge, face) {
  if (!sameWindowReference(edge, face) || edge.width > 0.5 * face.width) return false;
  const {depth, lateral, vertical} = faceOffset(face, edge);
  if (Math.abs(lateral - face.width / 2) > Math.min(14, 0.22 * face.width) ||
      vertical + edge.height / 2 > face.height / 2 + Math.min(10, 0.15 * edge.height)) return false;
  const alignment = Math.abs(dot(face.normal, edge.normal));
  if (alignment <= 0.25) return depth <= edge.width / 2 + 12;
  return alignment >= 0.975 && edge.width <= 0.25 * face.width &&
         lateral <= face.width / 2 + 4 && depth <= Math.min(26, 0.4 * face.width);
}

// Recognize a thin stack of overlapping front, back or inset faces of the same window.
function overlapsWindowFace(face, other) {
  if (!sameWindowReference(face, other)) return false;
  const alignment = dot(face.normal, other.normal);
  if (Math.abs(alignment) < 0.975) return false;
  const width = Math.min(face.width, other.width);
  if (width < 0.55 * Math.max(face.width, other.width)) return false;
  const {depth, lateral, vertical} = faceOffset(face, other);
  const depthLimit = alignment < 0 ? Math.min(40, 0.75 * width) : Math.min(26, 0.4 * width);
  return depth <= depthLimit &&
         lateral <= (face.width + other.width) / 2 - 0.75 * width &&
         vertical <= (face.height + other.height) / 2 - 0.65 * Math.min(face.height, other.height);
}

// Prefer the side supported by overlapping glazing, then use the room or building position.
function mainWindowFace(faces, towardVisibleSide) {
  const largest = faces[0];
  let frontArea = 0;
  let backArea = 0;
  for (const face of faces) {
    const area = face.width * face.height;
    if (dot(largest.normal, face.normal) > 0) frontArea += area;
    else backArea += area;
  }
  if (backArea === 0) return largest;
  const back = faces.find(face => dot(largest.normal, face.normal) < 0);
  if (Math.abs(frontArea - backArea) > 0.15 * (frontArea + backArea)) {
    return frontArea > backArea ? largest : back;
  }
  if (largest.width * largest.height > 1.12 * back.width * back.height) return largest;
  const direction = towardVisibleSide(largest);
  return direction && dot(direction, back.normal) > dot(direction, largest.normal) ? back : largest;
}

// Keep one reviewable face per window while retaining the glazing identities on its selected side.
function displayWindowFaces(openings, towardVisibleSide) {
  const largestFirst = openings.filter(edge => !openings.some(face => isWindowEdge(edge, face)))
      .sort((first, second) => second.width * second.height - first.width * first.height || first.index - second.index);
  const claimed = new Set();
  const displayed = [];
  for (const opening of largestFirst) {
    if (claimed.has(opening)) continue;
    const faces = [opening, ...largestFirst.filter(face => !claimed.has(face) && overlapsWindowFace(opening, face))];
    for (const face of faces) claimed.add(face);
    const main = mainWindowFace(faces, towardVisibleSide);
    const front = faces.filter(face => dot(main.normal, face.normal) > 0);
    const faceKeys = [...new Set(front.flatMap(face => face.keys))].sort();
    displayed.push({...main, faceKeys});
  }
  return displayed.sort((first, second) => first.index - second.index);
}

// Recognize a frame and a glazing surface on the same opening, allowing for recess depth.
function sameFramedOpening(frame, surface) {
  const delta = subtract(surface.center, frame.center);
  const normal = unit(frame.normal);
  const tangent = unit(cross([0, 0, 1], normal));
  const height = Math.min(frame.height, surface.height);
  const width = Math.min(frame.width, surface.width);
  return Math.abs(dot(normal, unit(surface.normal))) >= 0.97 &&
         Math.abs(dot(delta, normal)) <= Math.min(32, 0.3 * height) &&
         Math.abs(dot(delta, tangent)) <= 0.4 * width &&
         Math.abs(delta[2]) <= 0.25 * height;
}

// Show structural candidates only where no captured glazing or earlier frame marks the opening.
function readFrameOpenings(circles, outside) {
  const raw = readSurfaces(circles.flatMap(circle =>
    circle.openings.map(index => circle.surfaces[index])), 'frame');
  const unique = [];
  for (const frame of raw) {
    if (!outside.some(surface => sameFramedOpening(frame, surface)) &&
        !unique.some(surface => sameFramedOpening(frame, surface))) {
      unique.push(frame);
    }
  }
  return namedOpenings(readOpenings(unique), 'F').map(frame => ({...frame, frame: true}));
}

// Decode the shell outlines used when optional architectural context has not been loaded.
function shellOutlines(snapshot) {
  const shells = snapshot.buildingSelection?.shells ?? [];
  const owners = snapshot.buildingSelection?.owners ?? [];
  const selected = shells.filter(shell => shell.valid && owners.includes(shell.owner));
  return (selected.length ? selected : [snapshot.hostVolume]).flatMap(shell => {
    if (!shell?.valid) return [];
    const points = Array.from({length: 8}, (_, index) =>
      inversePoint(shell.worldToBox, [index & 1 ? 1 : -1, index & 2 ? 1 : -1, index & 4 ? 1 : -1]));
    return points.every(Boolean) ? [points] : [];
  });
}

// Parse the capture and fingerprint its geometry, excluding decisions and surface order.
export async function readCapture(snapshot) {
  if (snapshot?.schema !== 1 || !Number.isInteger(snapshot.cell) ||
      !Array.isArray(snapshot.interior) || !Array.isArray(snapshot.exterior) ||
      !Array.isArray(snapshot.placements) || snapshot.placements.length !== snapshot.interior.length) {
    throw Error('Choose a Windowsill mapping snapshot (schema 1).');
  }
  const inside = readSurfaces(snapshot.interior, 'interior');
  const outside = readSurfaces(snapshot.exterior, 'exterior');
  const roomEntrance = transformPoint(snapshot.doorPortal, snapshot.entrance);
  const shellCenters = new Map((snapshot.buildingSelection?.shells ?? []).filter(shell => shell.valid)
      .map(shell => [shell.owner, inversePoint(shell.worldToBox, [0, 0, 0])]));
  const hostCenter = snapshot.hostVolume?.valid ? inversePoint(snapshot.hostVolume.worldToBox, [0, 0, 0]) : null;
  const overlays = new Set(snapshot.placements.flatMap((placement, index) =>
      placement?.method === 'overlay' && placement.valid === false ? [index] : []));
  const interior = displayWindowFaces(
      readOpenings(inside, snapshot.interiorOpenings, snapshot.interiorHierarchy, overlays),
      face => roomEntrance && subtract(roomEntrance, face.center));
  const exterior = displayWindowFaces(
      readOpenings(outside, snapshot.exteriorOpenings, snapshot.exteriorHierarchy),
      face => {
        const center = shellCenters.get(face.owner) ?? hostCenter;
        return center && subtract(face.center, center);
      });
  const frames = readFrameOpenings(snapshot.framedCircles ?? [], outside);
  const signature = JSON.stringify([snapshot.cell, snapshot.host, snapshot.doorPortal, snapshot.entrance,
                                    inside.map(surface => surface.key).sort(),
                                    outside.map(surface => surface.key).sort()]);
  const digest = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(signature));
  const fingerprint = Array.from(new Uint8Array(digest), byte => byte.toString(16).padStart(2, '0')).join('');
  return {snapshot, inside, outside, interior: namedOpenings(interior, 'I'),
          exterior: [...namedOpenings(exterior, 'E'), ...frames],
          fingerprint, shells: shellOutlines(snapshot)};
}

// Create an exact opening or frame destination with a geometric reference for replay.
export function openingTarget(opening) {
  return {kind: opening.frame ? 'frame' : 'opening', keys: opening.faceKeys ?? opening.keys, center: opening.center,
          normal: unit(opening.normal), radius: Math.max(8, Math.min(opening.width, opening.height) / 4),
          heightTolerance: Math.max(8, opening.height / 4), angleTolerance: 15};
}

// Create a portable, validation-only document.
export function labelDocument(capture, labels) {
  return {schema: 1, kind: 'windowsill-placement-labels', cell: capture.snapshot.cell,
          inputFingerprint: capture.fingerprint, labels: [...labels.values()]};
}

// Preserve authored opening membership when a replay groups the same surfaces differently.
export function reviewOpenings(capture, labels) {
  if (!labels.size) return capture.interior;
  const authored = new Map();
  for (const label of labels.values()) {
    for (const key of label.interior) authored.set(key, label);
  }
  const emitted = new Set();
  const openings = [];
  for (const opening of capture.interior) {
    const unreviewed = opening.members.filter(member => !authored.has(member.key));
    if (labels.has(opening.id)) {
      openings.push(opening);
      continue;
    }
    if (unreviewed.length === opening.members.length) {
      const frontReview = opening.faceKeys.map(key => authored.get(key)).find(
          label => label && !emitted.has(label) && label.interior.every(key => opening.faceKeys.includes(key)));
      if (frontReview) {
        emitted.add(frontReview);
        const members = capture.inside.filter(member => frontReview.interior.includes(member.key));
        openings.push({...describeOpening(members), floor: opening.floor});
      } else {
        openings.push(opening);
      }
      continue;
    }
    for (const key of opening.keys) {
      const label = authored.get(key);
      if (!label || emitted.has(label)) continue;
      emitted.add(label);
      const members = capture.inside.filter(member => label.interior.includes(member.key));
      openings.push({...describeOpening(members), floor: opening.floor});
    }
    if (unreviewed.length) openings.push({...describeOpening(unreviewed), floor: opening.floor});
  }
  return namedOpenings(openings, 'I');
}

// Reject incompatible datasets and malformed labels before replacing any authored work.
export function readLabels(capture, document) {
  if (document?.schema !== 1 || document.kind !== 'windowsill-placement-labels' ||
      document.cell !== capture.snapshot.cell || document.inputFingerprint !== capture.fingerprint ||
      !Array.isArray(document.labels)) {
    throw Error('Labels must come from this capture’s geometry.');
  }
  const known = new Set(capture.inside.map(surface => surface.key));
  const claimed = new Set();
  const labels = new Map();
  for (const label of document.labels) {
    if (!Array.isArray(label?.interior) || !label.interior.length ||
        label.interior.some(key => !known.has(key) || claimed.has(key)) ||
        new Set(label.interior).size !== label.interior.length ||
        !isVector(label.center) || !isVector(label.roomNormal) || !Array.isArray(label.targets) ||
        (label.status === 'destination' ? !label.targets.length :
         label.status !== 'none' || label.targets.length) ||
        label.targets.some(target => !validTarget(target)) ||
        (label.note !== undefined && typeof label.note !== 'string')) {
      throw Error('Invalid placement label.');
    }
    const keys = [...label.interior].sort();
    keys.forEach(key => claimed.add(key));
    labels.set(JSON.stringify(keys), {...label, interior: keys});
  }
  return labels;
}

// Validate each accepted alternative and its explicit evaluation tolerances.
function validTarget(target) {
  return target && ['opening', 'frame', 'wall'].includes(target.kind) &&
         isVector(target.center) && isVector(target.normal) && Math.hypot(...target.normal) > 0 &&
         [target.radius, target.heightTolerance, target.angleTolerance].every(
             value => Number.isFinite(value) && value > 0) &&
         (target.kind === 'wall' || (Array.isArray(target.keys) && target.keys.length > 0 &&
                                     target.keys.every(key => typeof key === 'string')));
}

// Score a replay against every labeled alternative and include failures at member level.
export function evaluateLabels(capture, labels) {
  const rows = [];
  const byKey = new Map();
  for (const surface of capture.inside) {
    if (!byKey.has(surface.key)) byKey.set(surface.key, []);
    byKey.get(surface.key).push(surface);
  }
  for (const label of labels.values()) {
    const members = label.interior.flatMap(key => byKey.get(key)).map(surface => {
      const placement = capture.snapshot.placements[surface.index];
      const pose = portalPose(placement, label.center, label.roomNormal);
      const counterpart = placement?.matched ? capture.outside[placement.exterior] : null;
      const alternatives = label.targets.map(target => {
        if (!pose) return {pass: false};
        const delta = subtract(pose.center, target.center);
        const horizontal = Math.hypot(delta[0], delta[1]);
        const vertical = Math.abs(delta[2]);
        const cosine = Math.max(-1, Math.min(1, dot(unit(target.normal), pose.normal)));
        const degrees = Math.acos(cosine) * 180 / Math.PI;
        const identity = target.kind !== 'opening' || !placement.matched ||
                         Boolean(counterpart && target.keys.includes(counterpart.key));
        return {pass: identity && horizontal <= target.radius && vertical <= target.heightTolerance &&
                      degrees <= target.angleTolerance, horizontal, vertical, degrees, identity};
      });
      return {surface: surface.index, pass: label.status === 'none' ? !pose :
                  alternatives.some(alternative => alternative.pass), pose, alternatives};
    });
    rows.push({interior: label.interior, note: label.note, pass: members.every(member => member.pass), members});
  }
  return {labeled: rows.length, passed: rows.filter(row => row.pass).length, rows};
}
