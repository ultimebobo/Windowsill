// Connect the placement review workflow to the capture model and viewports.
import {
  evaluateLabels, facadePose, formId, labelDocument, openingTarget, readCapture, readLabels, reviewOpenings,
  transformPoint
} from './model.mjs';
import {captureSceneAnchors, readGeometry} from './geometry.mjs';
import {Viewport} from './viewport.mjs';

const ui = Object.fromEntries(Array.from(document.querySelectorAll('[id]'), node => [node.id, node]));
const launchOptions = new URLSearchParams(window.location.search);
ui['show-current'].checked = launchOptions.get('current') === '1';
const state = {capture: null, entries: [], labels: new Map(), selected: null, history: [], mode: 'opening',
               request: 0, draft: null, sceneLoads: {}, evaluations: new Map()};
const inside = new Viewport(ui['inside-view'], 'interior', opening => {
  if (opening) selectOpening(opening);
});
const outside = new Viewport(ui['outside-view'], 'exterior', pickDestination);
const scenePanels = {
  interior: {view: inside, caption: ui['inside-context'], empty: ui['inside-empty'], suggestion: ui['interior-suggestion']},
  exterior: {view: outside, caption: ui['outside-context'], empty: ui['outside-empty'], suggestion: ui['exterior-suggestion']}
};
const cameras = document.querySelectorAll('[data-camera]');
for (const view of [inside, outside]) view.preset('orbit');

// Display the outcome of a file operation or edit in the status region.
function feedback(message, error = false) {
  ui.feedback.textContent = message;
  ui.feedback.dataset.error = error;
}

// Return the base filename from a game model path.
function modelName(opening) {
  return opening.model?.split(/[\\/]/).at(-1) || (opening.frame ? 'Frame' : 'Window surface');
}

// Format positions to useful precision for the status panel and coordinate form.
const displayNumber = number => String(Number(number.toFixed(2)));

// Store each capture's validation labels independently of current matcher output.
function storageKey(capture) {
  return `windowsill-placement:${capture.fingerprint}`;
}

// Persist edits locally so they survive refreshes and capture switches.
function saveDraft() {
  try {
    localStorage.setItem(storageKey(state.capture), JSON.stringify(labelDocument(state.capture, state.labels)));
    return true;
  } catch {
    feedback('Browser autosave is unavailable. Export labels to keep your edits.', true);
    return false;
  }
}

// Load a file through the local server and report read errors at the call site.
async function localFile(url, format) {
  const response = await fetch(url);
  if (!response.ok) throw Error(`Could not load ${url.split('/').at(-1)}.`);
  return response[format]();
}

// List the recent live captures and select the newest on launch.
async function refreshLocal(autoSelect = false) {
  try {
    state.entries = await localFile('/api/captures', 'json');
    const current = ui['capture-list'].value;
    ui['capture-list'].replaceChildren(new Option('Choose a capture', ''));
    for (const entry of state.entries) {
      const date = new Date(entry.modified).toLocaleString([], {dateStyle: 'short', timeStyle: 'short'});
      const option = new Option(`${entry.title} · ${date}`, entry.file);
      option.title = `${entry.cell} · ${date}`;
      ui['capture-list'].add(option);
    }
    if (autoSelect && state.entries.length && !state.capture && state.request === 0) {
      const cell = launchOptions.get('cell')?.toUpperCase();
      const entry = state.entries.find(item => item.cell === cell) ?? state.entries[0];
      ui['capture-list'].value = entry.file;
      await openLocal(entry);
    } else if (current && state.entries.some(entry => entry.file === current)) {
      ui['capture-list'].value = current;
    } else if (!state.capture) {
      feedback('Open a Windowsill mapping JSON to begin.');
    }
  } catch (error) {
    feedback(error.message, true);
  }
}

// Open a capture selected from the local library.
async function openLocal(entry) {
  const request = ++state.request;
  try {
    const capture = await readCapture(await localFile(`/api/captures/${entry.file}`, 'json'));
    if (request !== state.request) return;
    await openCapture(capture, entry.file, request);
  } catch (error) {
    if (request === state.request) feedback(error.message, true);
  }
}

// Replace the working capture, restore its draft and look for scene context.
async function openCapture(capture, filename, request) {
  let labels = new Map(), draftError = '';
  try {
    const draft = localStorage.getItem(storageKey(capture));
    if (draft) labels = readLabels(capture, JSON.parse(draft));
  } catch (error) {
    draftError = error.message;
  }
  state.capture = capture;
  state.labels = labels;
  state.selected = null;
  state.history = [];
  state.sceneLoads = {};
  for (const {suggestion} of Object.values(scenePanels)) {
    suggestion.hidden = true;
    suggestion.disabled = false;
  }
  ui.search.value = ui['status-filter'].value = '';
  ui.alternative.checked = false;
  const entrance = capture.snapshot.entrance;
  const insideEntrance = transformPoint(capture.snapshot.doorPortal, entrance);
  inside.setScene(reviewOpenings(capture, labels), [], insideEntrance);
  outside.setScene(capture.exterior, capture.shells, entrance);
  populateLevels(ui.floor, inside.openings);
  populateLevels(ui['outside-floor'], capture.exterior);
  populateTargets();
  ui['inside-count'].textContent = `${inside.openings.length} openings`;
  ui['outside-count'].textContent = `${capture.exterior.length} openings / frames`;
  ui['inside-empty'].textContent = 'No interior openings in this capture';
  ui['outside-empty'].textContent = 'No exterior openings in this capture';
  ui['inside-empty'].hidden = Boolean(capture.interior.length);
  ui['outside-empty'].hidden = Boolean(capture.exterior.length || capture.shells.length);
  ui['inside-context'].textContent = 'Captured opening geometry';
  ui['outside-context'].textContent = 'Captured openings and shell outlines';
  ui['import-button'].querySelector('input').disabled = false;
  inside.band = outside.band = [-1e9, 1e9];
  recomputeEvaluation();
  setMode('opening');
  render();
  if (ui['show-current'].checked) outside.fit();
  const cell = formId(capture.snapshot.cell);
  feedback(draftError ? `Opened ${cell}. Could not restore autosave. ${draftError}` :
               `Opened ${filename}. Labels are for offline validation.`, Boolean(draftError));
  await findScenes(capture, request);
}

// Load exact matches and offer older context prepared for the same cell.
async function findScenes(capture, request) {
  const url = `/api/geometry/${formId(capture.snapshot.cell)}`;
  const {title, scenes} = await localFile(url, 'json');
  if (request !== state.request) return;
  const exactLoads = [];
  for (const {side, inputFingerprint} of scenes) {
    if (state.sceneLoads[side]) continue;
    // Fetch the large file only for an exact match or when the reviewer asks for it.
    const readScene = () => localFile(`${url}/${side}.glb`, 'arrayBuffer');
    if (inputFingerprint === capture.fingerprint) {
      exactLoads.push(loadScene(side, readScene));
    } else {
      const {caption, suggestion} = scenePanels[side];
      caption.textContent = `Suggested: ${title} · earlier export`;
      suggestion.onclick = () => loadScene(side, readScene, {
        suggestedTitle: title, successMessage: `Loaded suggested ${side} context for ${title}.`
      });
      suggestion.hidden = false;
    }
  }
  await Promise.all(exactLoads);
}

// Keep old responses from replacing newer context or a different capture.
function beginSceneLoad(side) {
  const request = state.request;
  const load = Symbol();
  state.sceneLoads[side] = load;
  return () => request === state.request && state.sceneLoads[side] === load;
}

// Load context from the library or a file without replacing a newer selection.
async function loadScene(side, readBytes, {suggestedTitle, successMessage} = {}) {
  const isCurrent = beginSceneLoad(side);
  const {suggestion} = scenePanels[side];
  suggestion.disabled = true;
  try {
    const bytes = await readBytes();
    if (!isCurrent()) return;
    attachScene(side, bytes, suggestedTitle);
    if (successMessage) feedback(successMessage);
  } catch (error) {
    if (isCurrent()) feedback(`Could not load the ${side} scene. ${error.message}`, true);
  } finally {
    if (isCurrent()) suggestion.disabled = false;
  }
}

// Attach a Navmesh Generator export in native coordinates to one viewport.
function attachScene(side, bytes, suggestedTitle) {
  const geometry = readGeometry(bytes);
  if (suggestedTitle && !captureSceneAnchors(geometry, state.capture.snapshot, side).size) {
    throw Error('No captured window reference lines up with this export.');
  }
  const {view, empty, caption, suggestion} = scenePanels[side];
  view.setGeometry(geometry);
  if (!view.openings.length) view.fit();
  empty.hidden = true;
  suggestion.hidden = true;
  caption.textContent = suggestedTitle ?
      `${suggestedTitle} · earlier export · ${geometry.triangleCount.toLocaleString()} triangles` :
      `Navmesh Generator scene · ${geometry.triangleCount.toLocaleString()} triangles`;
  if (side === 'exterior') updateInstructions();
}

// Populate each independent view's height bands from the recorded floor assignments.
function populateLevels(select, openings) {
  select.replaceChildren(new Option('All levels', ''));
  const levels = [...new Set(openings.map(opening => opening.floor).filter(Number.isInteger))].sort((a, b) => a - b);
  for (const level of levels) select.add(new Option(`Level ${level}`, String(level)));
}

// Clip context to the height band of a selected storey.
function setHeightBand(view, value) {
  const members = value ? view.openings.filter(opening => opening.floor === Number(value)) : [];
  view.band = members.length ? [
    Math.min(...members.map(opening => opening.center[2] - opening.height / 2)) - 45,
    Math.max(...members.map(opening => opening.center[2] + opening.height / 2)) + 45
  ] : [-1e9, 1e9];
  view.schedule();
}

// Offer a keyboard-accessible alternative to clicking an exterior marker.
function populateTargets() {
  const select = ui['target-choice'];
  select.replaceChildren(new Option('Choose opening…', ''));
  state.capture.exterior.forEach((opening, index) => {
    select.add(new Option(`${opening.name} · ${modelName(opening)} · Z ${Math.round(opening.center[2])}`, index));
  });
}

// Retrieve the saved review for this physical opening.
function labelFor(opening) {
  return opening && state.labels.get(opening.id);
}

// Return the visible review queue after search, level and label filters.
function filteredOpenings() {
  const query = ui.search.value.trim().toLowerCase();
  return inside.openings.filter(opening => {
    const label = labelFor(opening);
    const reviewed = Boolean(label && opening.keys.every(key => label.interior.includes(key)));
    const search = [opening.name, opening.model, opening.shape, formId(opening.owner ?? 0)].join(' ').toLowerCase();
    return search.includes(query) && (!ui.floor.value || opening.floor === Number(ui.floor.value)) &&
           (!ui['status-filter'].value || reviewed === (ui['status-filter'].value === 'reviewed'));
  });
}

// Build the scrollable list and mark reviewed openings.
function renderList() {
  const openings = filteredOpenings();
  const list = ui.openings;
  const scroll = list.scrollTop;
  const children = openings.map(opening => {
    const row = document.createElement('button');
    row.type = 'button';
    row.className = 'opening-row';
    row.setAttribute('aria-pressed', opening.id === state.selected?.id);
    const description = modelName(opening);
    row.title = [opening.name, opening.model, opening.shape, formId(opening.owner ?? 0)].filter(Boolean).join(' · ');
    for (const [className, content] of [['opening-id', opening.name], ['opening-description', description],
                                        ['review-mark', labelFor(opening) ? '✓' : '']]) {
      const part = document.createElement('span');
      part.className = className;
      part.textContent = content;
      row.append(part);
    }
    row.addEventListener('click', () => selectOpening(opening));
    row.addEventListener('dblclick', () => inside.focus(opening));
    return row;
  });
  if (!children.length) {
    const empty = document.createElement('p');
    empty.className = 'list-empty';
    empty.textContent = state.capture ? 'No openings match these filters.' : 'No capture selected.';
    children.push(empty);
  }
  list.replaceChildren(...children);
  list.scrollTop = scroll;
}

// Select the pane to review and clear any incomplete wall placement.
function selectOpening(opening) {
  state.selected = opening;
  state.draft = null;
  ui['target-choice'].value = '';
  for (const id of ['wall-x', 'wall-y', 'wall-z', 'wall-yaw']) ui[id].value = '';
  ui.note.value = labelFor(opening)?.note ?? '';
  render();
}

// Choose the next unreviewed opening in the current queue, wrapping at the end.
function nextOpening() {
  const allowed = new Set(filteredOpenings().map(opening => opening.id));
  const selected = inside.openings.findIndex(opening => opening.id === state.selected?.id);
  const ordered = [...inside.openings.slice(selected + 1), ...inside.openings.slice(0, selected + 1)];
  const next = ordered.find(opening => allowed.has(opening.id) && !labelFor(opening));
  if (!next) {
    feedback('All openings in this review queue have labels.');
    return;
  }
  selectOpening(next);
  ui.openings.querySelector('[aria-pressed=true]')?.scrollIntoView({block: 'nearest'});
}

// Build an independent comparison report after edits or a replay load.
function recomputeEvaluation() {
  const result = evaluateLabels(state.capture, state.labels);
  state.evaluations = new Map(result.rows.map(row => [JSON.stringify(row.interior), row]));
}

// Show recorded destinations for the review queue and highlight the selected opening.
function renderCurrentMatches() {
  outside.prediction = null;
  outside.predictions = [];
  if (state.capture && ui['show-current'].checked) {
    const pose = opening => facadePose(state.capture.snapshot.placements[opening.index], opening.center,
                                       opening.normal);
    outside.predictions = filteredOpenings().filter(opening => opening.id !== state.selected?.id)
                                           .map(pose).filter(Boolean);
    if (state.selected) outside.prediction = pose(state.selected);
  }
  outside.schedule();
}

// Update selection, progress and the optional current-placement overlay.
function render() {
  const opening = state.selected, label = labelFor(opening);
  const total = inside.openings.length;
  const reviewed = inside.openings.filter(labelFor).length;
  ui.progress.textContent = `${reviewed} / ${total}`;
  ui['review-progress'].max = Math.max(1, total);
  ui['review-progress'].value = reviewed;
  ui.export.disabled = !state.labels.size;
  ui.next.disabled = !total;
  ui.focus.disabled = !opening;
  ui['edit-controls'].disabled = !opening;
  ui.clear.disabled = !label;
  ui.undo.disabled = !state.history.length;
  ui['selected-heading'].textContent = opening ? `${opening.name} · ${modelName(opening)}` : 'Select an interior opening';
  ui.source.textContent = opening ? [
    opening.shape, `Ref ${formId(opening.owner ?? 0)}`, `Z ${Math.round(opening.center[2])}`,
    opening.members.length > 1 ? `${opening.members.length} pieces` : '',
    Number.isInteger(opening.floor) ? `Level ${opening.floor}` : ''
  ].filter(Boolean).join(' · ') : 'Pick an opening in the list or in the interior view.';
  inside.selected = opening;
  renderCurrentMatches();
  outside.targets = label?.targets ?? [];
  outside.previewSize = opening && {width: opening.width, height: opening.height};
  outside.draft = state.draft;
  inside.schedule();
  outside.schedule();
  renderTargets(label);
  renderList();
}

// Display accepted alternatives, review status and current agreement.
function renderTargets(label) {
  const chips = (label?.targets ?? []).map((target, index) => {
    const marker = target.keys && state.capture.exterior.find(opening =>
      target.keys.every(key => (opening.faceKeys ?? opening.keys).includes(key)));
    const name = target.kind === 'wall' ? `Wall · ${target.center.map(displayNumber).join(', ')}` :
        `${marker?.name ?? 'Captured opening'} · ${marker ? modelName(marker) : target.kind}`;
    const chip = document.createElement('span');
    chip.className = 'target-chip';
    const focus = document.createElement('button');
    focus.type = 'button';
    focus.textContent = name;
    focus.title = 'Focus on this expected destination';
    focus.addEventListener('click', () => outside.focus(target));
    const remove = document.createElement('button');
    remove.type = 'button';
    remove.textContent = '×';
    remove.setAttribute('aria-label', `Remove expected destination ${index + 1}`);
    remove.addEventListener('click', () => {
      const targets = label.targets.filter((_, targetIndex) => targetIndex !== index);
      editLabel(targets.length ? {...label, targets} : null, 'Removed expected destination.');
    });
    chip.append(focus, remove);
    return chip;
  });
  if (label?.status === 'none' || (label && ui['show-current'].checked)) {
    const status = document.createElement('span');
    status.className = 'target-chip';
    const evaluation = state.evaluations.get(JSON.stringify(label.interior));
    status.textContent = [label.status === 'none' ? 'No usable destination' : '',
                          ui['show-current'].checked ? (evaluation?.pass ? 'Current match agrees' :
                              'Current match differs') : ''].filter(Boolean).join(' · ');
    chips.push(status);
  }
  ui.targets.replaceChildren(...chips);
}

// Switch between selecting openings and authoring a wall position.
function setMode(mode) {
  state.mode = mode;
  ui['pick-opening'].setAttribute('aria-pressed', mode === 'opening');
  ui['pick-wall'].setAttribute('aria-pressed', mode === 'wall');
  ui['opening-fields'].hidden = mode !== 'opening';
  ui['wall-fields'].hidden = mode !== 'wall';
  outside.wallMode = mode === 'wall';
  outside.hover = null;
  outside.schedule();
  updateInstructions();
}

// Keep the instruction tied to the geometry available for the active action.
function updateInstructions() {
  ui.instructions.textContent = state.mode === 'opening' ? 'Click an exterior opening to save the expected placement.' :
      outside.geometry ? 'Click a wall from its exterior side, then review the point and outward yaw before saving.' :
      'Enter the Skyrim coordinates and outward yaw of the expected wall point.';
}

// Interpret an exterior click as an opening selection or a wall point.
function pickDestination(hit) {
  if (!state.selected) {
    if (state.capture) feedback('Select an interior opening first.');
    return;
  }
  if (state.mode === 'opening') {
    if (hit) addTarget(openingTarget(hit));
    return;
  }
  if (!hit || !outside.showContext || Math.hypot(hit.normal[0], hit.normal[1]) < 0.35) {
    feedback('Pick a visible wall in 3D or elevation, or enter its coordinates.', true);
    return;
  }
  ['wall-x', 'wall-y', 'wall-z'].forEach((id, axis) => { ui[id].value = displayNumber(hit.center[axis]); });
  ui['wall-yaw'].value = displayNumber(Math.atan2(hit.normal[1], hit.normal[0]) * 180 / Math.PI);
  previewWall();
  feedback('Wall point selected. Review the position and save it.');
}

// Read and preview the current wall center, heading and tolerances.
function previewWall() {
  const numbers = ['wall-x', 'wall-y', 'wall-z', 'wall-yaw', 'wall-radius', 'wall-height', 'wall-angle']
                      .map(id => ui[id].valueAsNumber);
  const [x, y, z, yaw, radius, heightTolerance, angleTolerance] = numbers;
  const angle = yaw * Math.PI / 180;
  state.draft = numbers.every(Number.isFinite) ? {
    kind: 'wall', center: [x, y, z], normal: [Math.cos(angle), Math.sin(angle), 0],
    radius, heightTolerance, angleTolerance
  } : null;
  outside.draft = state.draft;
  outside.schedule();
  return state.draft;
}

// Construct a hand-authored label for the selected opening.
function newLabel(status, targets) {
  const previous = labelFor(state.selected);
  return {interior: previous?.interior ?? state.selected.keys,
          center: previous?.center ?? state.selected.center, roomNormal: previous?.roomNormal ?? state.selected.normal,
          status, targets, note: ui.note.value.trim()};
}

// Save a destination, or append it to the author's accepted alternatives.
function addTarget(target) {
  const previous = labelFor(state.selected);
  const targets = ui.alternative.checked && previous ? [...previous.targets] : [];
  if (targets.some(item => JSON.stringify(item) === JSON.stringify(target))) {
    feedback('This destination is already saved.');
    return;
  }
  state.draft = null;
  editLabel(newLabel('destination', [...targets, target]), 'Saved expected placement.');
  if (ui['auto-next'].checked && !ui.alternative.checked) nextOpening();
}

// Save an edit and record the prior label for Undo.
function editLabel(label, message) {
  const previous = labelFor(state.selected);
  const key = JSON.stringify((label ?? previous).interior);
  state.history.push({key, previous, selected: state.selected});
  if (label) state.labels.set(key, label);
  else state.labels.delete(key);
  recomputeEvaluation();
  render();
  if (saveDraft()) feedback(message);
}

// Restore the most recent label edit in this editor session.
function undo() {
  const edit = state.history.pop();
  if (!edit) return;
  if (edit.previous) state.labels.set(edit.key, edit.previous);
  else state.labels.delete(edit.key);
  recomputeEvaluation();
  selectOpening(edit.selected);
  if (saveDraft()) feedback('Restored the previous label.');
}

// Export authored references for the offline comparison runner.
function exportLabels() {
  const json = JSON.stringify(labelDocument(state.capture, state.labels), null, 2) + '\n';
  const url = URL.createObjectURL(new Blob([json], {type: 'application/json'}));
  const link = document.createElement('a');
  link.href = url;
  link.download = `Windowsill-placement-${formId(state.capture.snapshot.cell)}-${state.capture.fingerprint.slice(0, 8)}.expected.json`;
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
  feedback(`Exported ${state.labels.size} validation labels.`);
}

// Read a user-selected local file and allow it to be selected again after an error.
function fileControl(input, action) {
  input.addEventListener('change', async () => {
    const file = input.files[0];
    input.value = '';
    if (!file) return;
    try {
      await action(file);
    } catch (error) {
      feedback(error.message, true);
    }
  });
}

ui.refresh.addEventListener('click', () => refreshLocal());
ui['capture-list'].addEventListener('change', () => {
  const entry = state.entries.find(item => item.file === ui['capture-list'].value);
  if (entry) openLocal(entry);
});
fileControl(ui['capture-file'], async file => {
  const request = ++state.request;
  const capture = await readCapture(JSON.parse(await file.text()));
  if (request !== state.request) return;
  ui['capture-list'].value = '';
  await openCapture(capture, file.name, request);
});
for (const side of Object.keys(scenePanels)) {
  fileControl(ui[`${side}-scene`], async file => {
    if (!state.capture) throw Error('Open a mapping capture first.');
    await loadScene(side, () => file.arrayBuffer(), {successMessage: `Loaded ${side} architectural context.`});
  });
}
ui['label-file'].disabled = true;
fileControl(ui['label-file'], async file => {
  const capture = state.capture;
  const labels = readLabels(capture, JSON.parse(await file.text()));
  if (capture !== state.capture) return;
  const claimed = new Set([...state.labels.values()].flatMap(label => label.interior));
  for (const [key, label] of labels) {
    if (label.interior.some(member => claimed.has(member)) &&
        JSON.stringify(state.labels.get(key)) !== JSON.stringify(label)) {
      throw Error('These labels conflict with the current draft. Export or clear the conflicting labels first.');
    }
  }
  for (const [key, label] of labels) state.labels.set(key, label);
  state.history = [];
  const selected = state.selected?.keys[0];
  inside.openings = reviewOpenings(capture, state.labels);
  ui['inside-count'].textContent = `${inside.openings.length} openings`;
  recomputeEvaluation();
  selectOpening(inside.openings.find(opening => opening.keys.includes(selected)) ?? null);
  if (saveDraft()) feedback(`Imported ${labels.size} validation labels.`);
});
for (const button of cameras) button.addEventListener('click', () => {
  for (const item of cameras) item.setAttribute('aria-pressed', item === button);
  inside.preset(button.dataset.camera);
  outside.preset(button.dataset.camera);
});
ui.fit.addEventListener('click', () => { inside.fit(); outside.fit(); });
ui.context.addEventListener('change', () => {
  for (const view of [inside, outside]) {
    view.showContext = ui.context.checked;
    view.schedule();
  }
});
ui['show-current'].addEventListener('change', render);
ui.floor.addEventListener('change', () => {
  setHeightBand(inside, ui.floor.value);
  renderList();
  renderCurrentMatches();
});
ui['outside-floor'].addEventListener('change', () => setHeightBand(outside, ui['outside-floor'].value));
ui.search.addEventListener('input', () => { renderList(); renderCurrentMatches(); });
ui['status-filter'].addEventListener('change', () => { renderList(); renderCurrentMatches(); });
ui['pick-opening'].addEventListener('click', () => setMode('opening'));
ui['pick-wall'].addEventListener('click', () => setMode('wall'));
ui['use-target'].addEventListener('click', () => {
  if (ui['target-choice'].value !== '') {
    const target = state.capture.exterior[Number(ui['target-choice'].value)];
    outside.focus(target);
    addTarget(openingTarget(target));
  }
});
ui['wall-fields'].addEventListener('input', previewWall);
ui['wall-fields'].addEventListener('submit', event => {
  event.preventDefault();
  const wall = previewWall();
  if (wall) addTarget(wall);
});
ui['mark-none'].addEventListener('click', () => {
  editLabel(newLabel('none', []), 'Marked as having no usable destination.');
  if (ui['auto-next'].checked) nextOpening();
});
ui.note.addEventListener('change', () => {
  const label = labelFor(state.selected);
  const note = ui.note.value.trim();
  if (label && label.note !== note) editLabel({...label, note}, 'Saved review note.');
});
ui.clear.addEventListener('click', () => { ui.note.value = ''; editLabel(null, 'Cleared the label.'); });
ui.undo.addEventListener('click', undo);
ui.next.addEventListener('click', nextOpening);
ui.focus.addEventListener('click', () => {
  inside.focus(state.selected);
  const target = labelFor(state.selected)?.targets[0] ?? outside.prediction;
  if (target) outside.focus(target);
});
ui.export.addEventListener('click', exportLabels);
refreshLocal(true);
