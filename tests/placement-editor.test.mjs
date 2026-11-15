// Verify placement review, replay comparison, and local architectural context.
import assert from 'node:assert/strict';
import {once} from 'node:events';
import path from 'node:path';
import {test} from 'node:test';
import {projectRoot} from '../tools/lib/project.mjs';
import {createPlacementServer} from '../tools/placement-editor.mjs';
import {
  evaluateLabels, formId, labelDocument, openingTarget, readCapture, readLabels, reviewOpenings
} from '../tools/placement-editor/model.mjs';
import {captureSceneAnchors, pickGeometry, readGeometry} from '../tools/placement-editor/geometry.mjs';
import {compactScene, prepareSceneGeometry} from '../tools/placement-scene.mjs';
import {temporaryWorkspace, writeFixture} from './support/tool-fixtures.mjs';

// Produce two pieces of one opening and two competing exterior windows.
function fixture() {
  const transform = [1, 0, 0, -100, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
  const left = {owner: 1, model: 'inside', center: [0, -10, 0], normal: [-1, 0, 0], width: 20, height: 20};
  const exterior = {owner: 2, model: 'outside', center: [100, 0, 0], normal: [1, 0, 0], width: 40, height: 20};
  const assignment = {valid: true, matched: true, exterior: 0, portal: transform};
  return {schema: 1, cell: 123, host: 2, doorPortal: transform, entrance: [100, 0, 0],
          interior: [left, {...left, center: [0, 10, 0]}], interiorOpenings: [[0, 1]],
          exterior: [exterior, {...exterior, owner: 3}],
          placements: [assignment, {...assignment}]};
}

// Construct a reviewed opening using the browser's portable label schema.
function author(capture, opening, status, targets) {
  const label = {interior: opening.keys, center: opening.center, roomNormal: opening.normal, status, targets};
  return labelDocument(capture, new Map([[opening.id, label]]));
}

test('the same labels evaluate reordered inputs and distinguish wrong exterior identity', async () => {
  const original = await readCapture(fixture());
  const expected = author(original, original.interior[0], 'destination', [openingTarget(original.exterior[0])]);
  const replay = fixture();
  replay.interior.reverse();
  replay.exterior.reverse();
  replay.placements[0].exterior = 1;
  replay.placements[1].exterior = 0;
  const capture = await readCapture(replay);
  const result = evaluateLabels(capture, readLabels(capture, expected));
  assert.deepEqual(result.rows[0].members.map(member => member.pass), [false, true]);
  assert.equal(result.passed, 0);
  replay.placements[1].exterior = 1;
  assert.equal(evaluateLabels(capture, readLabels(capture, expected)).passed, 1);
});

test('wall alternatives and no destination have independent acceptance criteria', async () => {
  const capture = await readCapture(fixture());
  const wall = {kind: 'wall', center: [101, 0, 0], normal: [1, 0, 0], radius: 3,
                heightTolerance: 5, angleTolerance: 10};
  const opening = capture.interior[0];
  const alternatives = [{...wall, normal: [-1, 0, 0]}, wall];
  const expected = author(capture, opening, 'destination', alternatives);
  assert.equal(evaluateLabels(capture, readLabels(capture, expected)).passed, 1);
  const none = readLabels(capture, author(capture, opening, 'none', []));
  assert.equal(evaluateLabels(capture, none).passed, 0);
  capture.snapshot.placements.forEach(placement => { placement.valid = false; });
  assert.equal(evaluateLabels(capture, none).passed, 1);
  assert.throws(() => readLabels(capture, {...expected, inputFingerprint: 'other'}), /capture’s geometry/);
});

test('excluded overlays stay in the capture without appearing as reviewable windows', async () => {
  const snapshot = fixture();
  const [pane] = snapshot.interior;
  snapshot.interior.push({...pane, owner: 5, width: 50}, {...pane, owner: 6, center: [0, 90, 0]});
  snapshot.placements.push({valid: false}, {valid: false});
  const baseline = await readCapture(snapshot);
  snapshot.placements[2].method = 'overlay';
  const filtered = await readCapture(snapshot);
  assert.equal(filtered.fingerprint, baseline.fingerprint);
  assert.deepEqual(filtered.inside.map(surface => surface.owner), [1, 1, 5, 6]);
  assert.deepEqual(filtered.interior.map(opening => opening.owner), [1, 6]);
});

test('a new opening grouping preserves a review of an individual surface from a legacy capture', async () => {
  const original = fixture();
  delete original.interiorOpenings;
  const legacy = await readCapture(original);
  const modern = await readCapture(fixture());
  const target = {...openingTarget(legacy.exterior[0]), radius: 15};
  const expected = author(legacy, legacy.interior[0], 'destination', [target]);
  const labels = readLabels(modern, expected);
  const reviewed = reviewOpenings(modern, labels);
  assert.deepEqual(reviewed.map(opening => opening.members.length), [1, 1]);
  assert.ok(labels.has(reviewed[0].id));
  assert.equal(evaluateLabels(modern, labels).passed, 1);
});

test('glazing and overlapping frame layers show one exterior marker per bay', async () => {
  const snapshot = fixture();
  const [glass] = snapshot.exterior;
  snapshot.exterior = [glass];
  snapshot.framedCircles = [
    {openings: [0, 1], surfaces: [{...glass, center: [104, 0, 0]}, {...glass, center: [100, 50, 0]}]},
    {openings: [0, 1], surfaces: [{...glass, center: [98, 2, 1]}, {...glass, center: [102, 51, 1]}]}
  ];
  const capture = await readCapture(snapshot);
  assert.deepEqual(capture.exterior.map(opening => opening.center), [[100, 0, 0], [100, 50, 0]]);
  assert.equal(capture.exterior[1].frame, true);
});

test('a window with front, back, inset and return faces appears once on each side of the editor', async () => {
  const snapshot = fixture();
  const front = {owner: 4, model: 'dormer.nif', shape: 'face', center: [0, 0, 0],
                 normal: [1, 0, 0], width: 84, height: 188};
  const back = {...front, center: [-24, 0, 0], normal: [-1, 0, 0]};
  const inset = {...front, shape: 'glass', center: [5, 0, -5], width: 66, height: 178};
  const returnFace = {...front, shape: 'edge', center: [-12, 42, -24],
                      normal: [0, 1, 0], width: 24, height: 140};
  const oppositeReturn = {...returnFace, center: [-12, -42, -24], normal: [0, -1, 0]};
  const neighboringWindow = {...front, center: [0, 110, 0]};
  const cornerWindow = {...front, center: [-55, 42, 0], normal: [0, 1, 0]};
  const slitWindow = {...returnFace, center: [-55, 65, -24]};
  const faces = [back, returnFace, oppositeReturn, front, inset, neighboringWindow, cornerWindow, slitWindow];
  snapshot.interior = faces;
  delete snapshot.interiorOpenings;
  snapshot.exterior = faces.map(face => ({...face, center: [face.center[0] + 100, ...face.center.slice(1)]}));
  snapshot.placements = faces.map(() => ({valid: false}));

  const capture = await readCapture(snapshot);
  assert.deepEqual(capture.interior.map(opening => opening.index), [3, 5, 6, 7]);
  assert.deepEqual(capture.exterior.map(opening => opening.index), [3, 5, 6, 7]);
  assert.deepEqual(capture.interior[0].normal, front.normal);
  assert.equal(capture.inside.length, faces.length);
  assert.deepEqual(openingTarget(capture.exterior[0]).keys, [capture.outside[3].key, capture.outside[4].key].sort());

  const oldInset = capture.inside[4];
  const oldLabel = {interior: [oldInset.key], center: oldInset.center, roomNormal: oldInset.normal,
                    status: 'none', targets: []};
  const labels = readLabels(capture, labelDocument(capture, new Map([[oldInset.key, oldLabel]])));
  assert.deepEqual(reviewOpenings(capture, labels).map(opening => opening.index), [4, 5, 6, 7]);
  assert.equal(evaluateLabels(capture, labels).passed, 1);
});

test('equally sized faces use the room-facing and outdoor-facing directions', async () => {
  const snapshot = fixture();
  const inward = {owner: 1, model: 'inside', center: [20, 0, 0], normal: [-1, 0, 0], width: 60, height: 80};
  const outward = {owner: 2, model: 'outside', center: [100, 0, 0], normal: [1, 0, 0], width: 60, height: 80};
  snapshot.interior = [{...inward, center: [30, 0, 0], normal: [1, 0, 0]}, inward];
  delete snapshot.interiorOpenings;
  snapshot.exterior = [{...outward, center: [90, 0, 0], normal: [-1, 0, 0]}, outward];
  snapshot.hostVolume = {valid: true, worldToBox: [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]};

  const capture = await readCapture(snapshot);
  assert.deepEqual(capture.interior.map(opening => opening.center), [inward.center]);
  assert.deepEqual(capture.exterior.map(opening => opening.center), [outward.center]);
});

test('compact scene retains architecture and supports a wall pick in unshifted Skyrim coordinates', () => {
  const wall = {positions: new Float32Array([100, 0, 0, 100, 20, 0, 100, 0, 30]),
                indices: new Uint32Array([0, 1, 2]), low: [100, 0, 0], high: [100, 20, 30],
                layer: 'Render fallback', provenance: {formId: '00000002', model: 'Custom/Wall.nif'}};
  const clutter = {...wall, provenance: {formId: '00000003', model: 'Clutter/Plate.nif'}};
  const buffer = compactScene({meshes: [wall, clutter]}, new Set());
  const geometry = readGeometry(buffer.buffer.slice(buffer.byteOffset, buffer.byteOffset + buffer.byteLength));
  assert.equal(geometry.triangleCount, 1);
  const hit = pickGeometry(geometry, [200, 5, 6], [-1, 0, 0], z => z >= 0);
  assert.deepEqual(hit.center, [100, 5, 6]);
  assert.deepEqual(hit.normal, [1, 0, 0]);
  assert.equal(pickGeometry(geometry, [200, 5, 6], [-1, 0, 0], z => z < 0), null);
});

test('an earlier scene needs a captured reference with the same model at the same location', () => {
  const geometry = {meshes: [
    {provenance: {formId: '00000002', model: 'Custom/Wall.nif'}, low: [100, 0, 0], high: [100, 20, 30]}
  ]};
  const surface = {owner: 2, model: 'Meshes\\custom\\wall.nif', center: [101, 10, 15]};
  assert.equal(captureSceneAnchors(geometry, {interior: [surface]}, 'interior').size, 1);
  for (const incompatible of [
    {...surface, owner: 3},
    {...surface, model: 'Custom/OtherWall.nif'},
    {...surface, center: [150, 10, 15]}
  ]) {
    assert.equal(captureSceneAnchors(geometry, {interior: [incompatible]}, 'interior').size, 0);
  }
});

test('scene preparation retains a light reference only when its local ID, model and position align', () => {
  const window = {
    positions: new Float32Array([100, 0, 0, 100, 20, 0, 100, 0, 30]),
    indices: new Uint16Array([0, 1, 2]),
    low: [100, 0, 0], high: [100, 20, 30], layer: 'Render fallback',
    provenance: {formId: 'FE012834', model: 'Custom/Glazing.nif'}
  };
  const surface = {owner: 0xfe056834, model: 'Meshes\\custom\\glazing.nif', center: [100, 10, 15]};
  const geometry = {meshes: [window]};
  const packed = prepareSceneGeometry(geometry, {interior: [surface]}, 'interior');
  const prepared = readGeometry(packed.buffer.slice(packed.byteOffset, packed.byteOffset + packed.byteLength));
  assert.equal(prepared.triangleCount, 1);
  assert.equal(captureSceneAnchors(prepared, {interior: [surface]}, 'interior').size, 1);

  for (const incompatible of [
    {...surface, owner: 0xfe056835},
    {...surface, model: 'Custom/Different.nif'},
    {...surface, center: [150, 10, 15]}
  ]) {
    assert.throws(() => prepareSceneGeometry(geometry, {interior: [incompatible]}, 'interior'),
                  /No captured window reference lines up/);
  }
});

// Make a vertical, pickable scene triangle centered on a captured surface.
function sceneTriangle({center: [x, y, z], owner, model}) {
  return {positions: new Float32Array([x, y - 20, z - 20, x, y + 20, z - 20, x, y, z + 20]),
          indices: new Uint16Array([0, 1, 2]), low: [x, y - 20, z - 20], high: [x, y + 20, z + 20],
          layer: 'Render fallback', provenance: {formId: formId(owner), model}};
}

test('a different exterior host reference needs two captured windows on matching triangles', () => {
  const {host, exterior: [window]} = fixture();
  const secondWindow = {...window, center: [100, 60, 0]};
  const firstTriangle = sceneTriangle({...window, owner: 4});
  const secondTriangle = sceneTriangle(secondWindow);
  const hostMesh = {...firstTriangle,
                    positions: new Float32Array([...firstTriangle.positions, ...secondTriangle.positions]),
                    indices: new Uint16Array([0, 1, 2, 3, 4, 5]), high: secondTriangle.high};
  const geometry = {meshes: [hostMesh]};
  const exterior = [window, secondWindow];

  const packed = prepareSceneGeometry(geometry, {host, exterior}, 'exterior');
  const prepared = readGeometry(packed.buffer.slice(packed.byteOffset, packed.byteOffset + packed.byteLength));
  assert.equal(prepared.triangleCount, 2);
  assert.equal(prepared.meshes[0].provenance.formId, '00000004');
  assert.throws(() => prepareSceneGeometry(geometry, {host, interior: exterior}, 'interior'), /No captured window/);
  for (const incompatible of [
    [window, {...window}],
    [window, {...secondWindow, center: [100, 30, 0]}],
    [window, {...secondWindow, owner: 3}],
    [window, {...secondWindow, model: 'another.nif'}]
  ]) {
    assert.throws(() => prepareSceneGeometry(geometry, {host, exterior: incompatible}, 'exterior'), /No captured window/);
  }
});

test('the local editor serves both sides of each capture for placement review', async t => {
  const workspace = temporaryWorkspace(projectRoot);
  const secondBuilding = {...fixture(), cell: 124};
  secondBuilding.interior = secondBuilding.interior.map(pane => ({...pane, center: [50, ...pane.center.slice(1)]}));
  secondBuilding.exterior = secondBuilding.exterior.map(pane => ({...pane, center: [150, ...pane.center.slice(1)]}));
  const entries = [
    {title: 'First building', snapshot: fixture()},
    {title: 'Second building', snapshot: secondBuilding}
  ];
  for (const {title, snapshot} of entries) {
    const cell = formId(snapshot.cell);
    const {fingerprint} = await readCapture(snapshot);
    const file = `Windowsill-mapping-${cell}.json`;
    writeFixture(workspace, `captures/${file}`, JSON.stringify(snapshot));
    for (const side of ['interior', 'exterior']) {
      const packed = prepareSceneGeometry({meshes: [sceneTriangle(snapshot[side][0])]}, snapshot, side);
      writeFixture(workspace, `geometry/${cell}/${side}.json`, JSON.stringify({title, inputFingerprint: fingerprint}));
      writeFixture(workspace, `geometry/${cell}/${side}.glb`, packed);
    }
  }

  const server = createPlacementServer({captureDirectory: path.join(workspace, 'captures'),
                                        geometryDirectory: path.join(workspace, 'geometry')});
  server.listen(0, '127.0.0.1');
  await once(server, 'listening');
  t.after(() => new Promise(resolve => server.close(resolve)));
  const base = `http://127.0.0.1:${server.address().port}/api`;
  const captures = await (await fetch(`${base}/captures`)).json();
  for (const {title, snapshot} of entries) {
    const cell = formId(snapshot.cell);
    const entry = captures.find(capture => capture.cell === cell);
    assert.equal(entry?.title, title);
    const capture = await readCapture(await (await fetch(`${base}/captures/${entry.file}`)).json());
    const url = `${base}/geometry/${cell}`;
    const {scenes} = await (await fetch(url)).json();
    assert.deepEqual(scenes.map(scene => scene.side), ['interior', 'exterior']);
    for (const {side, inputFingerprint} of scenes) {
      assert.equal(inputFingerprint, capture.fingerprint);
      const geometry = readGeometry(await (await fetch(`${url}/${side}.glb`)).arrayBuffer());
      const [x, y, z] = capture.snapshot[side][0].center;
      const hit = pickGeometry(geometry, [x + 50, y, z], [-1, 0, 0], () => true);
      assert.deepEqual(hit?.center, [x, y, z]);
    }
  }
});
