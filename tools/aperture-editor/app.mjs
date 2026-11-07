// Render the texture editor and handle painting, navigation, and save actions.
import {MaskHistory, decodeRows, encodeRows, compareMasks, paintBounds, pasteBounds} from './model.mjs';
const $ = id => document.getElementById(id);
const token = [
  document.querySelector('meta[name="windowsill-editor-token"]')?.content, location.hash.slice(1),
  sessionStorage.getItem('windowsill-token')
].find(value => /^[a-f0-9]{48}$/.test(value));
if (token)
  sessionStorage.setItem('windowsill-token', token);
history.replaceState(null, '', location.pathname);
let state, current, editor, automatic, revision, dirty = false, busy = false, zoom = 1, ox = 0, oy = 0;
let mode = 1, drag = null, space = false, frame = false, overlayDirty = true,
    savedScope = {model : '', shape : ''};
const canvas = $('canvas'), ctx = canvas.getContext('2d');
const brush = $('brush');
const brushRadii = [ 0, 1, 3, 7, 15 ];
let pointer = null;
let selecting = false, selection = null, clipboard = null, placingPaste = false;
let clipboardPreview = null;
const brushRadius = () => brushRadii[brush.valueAsNumber];
const image = document.createElement('canvas'), imageCtx = image.getContext('2d');
const maskCanvas = document.createElement('canvas'), maskCtx = maskCanvas.getContext('2d');
let maskImage, outline;
let activeView = 'edit';
let normalAvailable = false, detecting = false, generationSerial = 0;
function status(message, error = false) {
  $('status').textContent = message;
  $('status').classList.toggle('error', error);
}
async function api(route, data = {}) {
  if (!token)
    throw Error('Editor session is unavailable. Restart the editor launcher, then reopen its local URL.');
  const response = await fetch('/api/' + route, {
    method : 'POST',
    headers : {'Content-Type' : 'application/json', 'X-Editor-Token' : token},
    body : JSON.stringify(data)
  });
  const body = await response.text();
  let result;
  try {
    result = JSON.parse(body);
  } catch {
    throw Error(`The editor returned an invalid response (HTTP ${
        response.status}). Check that its console is still running, then reload the page.`);
  }
  if (!response.ok)
    throw Error(result.error || `Editor request failed (HTTP ${response.status}).`);
  return result;
}
async function task(message, fn) {
  if (busy)
    return;
  busy = true;
  controls();
  status(message);
  try {
    await fn();
  } catch (error) {
    status(error.message, true);
  } finally {
    busy = false;
    controls();
  }
}
function controls() {
  $('save').disabled = busy || !editor || !!drag;
  $('detect').disabled = busy || !editor || detecting || !!drag;
  $('use-auto').disabled = busy || !editor || detecting || !!drag;
  $('clear').disabled = busy || !editor;
  $('undo').disabled = busy || !editor?.undoStack.length;
  $('redo').disabled = busy || !editor?.redoStack.length;
  const canEdit = editor && !busy && !drag && $('view').value === 'edit';
  $('select-area').disabled = !canEdit;
  $('copy-area').disabled = !canEdit || !selection;
  $('paste-area').disabled = !canEdit || !clipboard;
  $('select-area').setAttribute('aria-pressed', String(selecting));
  $('paste-area').setAttribute('aria-pressed', String(placingPaste));
  const painting = !selecting && !placingPaste;
  $('add').classList.toggle('active', painting && mode === 1);
  $('erase').classList.toggle('active', painting && mode === 0);
  for (const id of ['add', 'erase', 'rectangle'])
    $(id).disabled = busy || !!drag;
  for (const id of ['scan', 'browse', 'output-browse', 'scope', 'output', 'sources'])
    $(id).disabled = busy;
}
function unchanged() {
  return !dirty || confirm('Discard unsaved aperture edits?');
}
function library() {
  const query = $('search').value.toLowerCase(), all = $('all').checked;
  const entries = state.entries.filter(
      e => (all || e.candidate) && `${e.texture} ${e.source} ${e.root}`.toLowerCase().includes(query));
  $('count').textContent = entries.length;
  $('library').replaceChildren();
  for (const entry of entries.slice(0, 1000)) {
    const button = document.createElement('button');
    button.className = 'texture';
    button.classList.toggle('active', current?.id === entry.id);
    const name = document.createElement('strong'), source = document.createElement('small');
    name.textContent = entry.texture.slice(9);
    source.textContent = `${entry.source} · ${entry.root}`;
    button.append(name, source);
    button.onclick = () => load(entry);
    $('library').append(button);
  }
  if (!entries.length) {
    const p = document.createElement('p');
    p.className = 'empty';
    p.textContent = 'No matching textures. Add a source, or show all diffuse textures.';
    $('library').append(p);
  }
  if (entries.length > 1000) {
    const p = document.createElement('p');
    p.textContent = 'Showing 1,000 results. Refine your search.';
    $('library').append(p);
  }
}
function bytes(base64) {
  return Uint8Array.from(atob(base64), c => c.charCodeAt(0));
}
async function load(entry, scope = {
  model : '',
  shape : ''
}) {
  if (busy || drag || !unchanged())
    return;
  cancelDetection();
  let loaded = false;
  await task('Decoding texture…', async () => {
    const result = await api('texture', {id : entry.id, ...scope});
    current = entry;
    savedScope = scope;
    revision = result.revision;
    automatic = null;
    dirty = false;
    normalAvailable = result.normal;
    $('model').value = scope.model;
    $('shape').value = scope.shape;
    editor =
        new MaskHistory(result.width, result.height, decodeRows(result.rows, result.width, result.height));
    clearAreaTools();
    image.width = maskCanvas.width = result.width;
    image.height = maskCanvas.height = result.height;
    imageCtx.putImageData(
        new ImageData(new Uint8ClampedArray(bytes(result.rgba)), result.width, result.height), 0, 0);
    maskImage = maskCtx.createImageData(result.width, result.height);
    $('texture-name').textContent = entry.texture.split('/').at(-1);
    $('texture-source').textContent = `${entry.texture} · ${entry.source}`;
    $('dimensions').textContent = `${result.width} × ${result.height}`;
    $('pixel').textContent = 'Hover to inspect pixels';
    $('welcome').hidden = true;
    $('welcome').style.display = 'none';
    $('view').value = 'edit';
    $('detection-status').textContent = `In-game detector: ${
        result.normal ? 'diffuse + normal map' : 'diffuse only; no normal map found in this source'}.`;
    $('metrics').textContent =
        'Previewing does not change the authored mask. Use the preview when ready, then refine it.';
    library();
    fit();
    changed(false);
    status(
        'Texture loaded. Paint glass, use Frame to erase, and right drag to pan. Save after reviewing the mask.');
    loaded = true;
  });
  if (loaded && $('live-preview').checked)
    await runDetection();
}
function cancelDetection() {
  generationSerial++;
  detecting = false;
}
async function runDetection({showPreview = true} = {}) {
  if (!editor || busy || drag) {
    detecting = false;
    controls();
    return false;
  }
  cancelDetection();
  const job = generationSerial, entry = current.id;
  detecting = true;
  controls();
  $('detection-status').textContent = 'Running the Windowsill automatic aperture detector…';
  status($('detection-status').textContent);
  try {
    const response = await api('auto', {id : entry});
    const result = {...response, pixels : bytes(response.pixels)};
    if (job !== generationSerial || current?.id !== entry)
      return false;
    automatic = result;
    if (showPreview && !drag && $('view').value !== 'difference')
      $('view').value = 'auto';
    $('detection-status').textContent = `In-game automatic apertures · ${result.width} × ${result.height} · ${
        normalAvailable ? 'diffuse + normal map' : 'diffuse only (normal map missing in this source)'}`;
    changed(false);
    const selectedPixels = result.pixels.reduce((sum, value) => sum + (value ? 1 : 0), 0);
    status(`Automatic aperture preview ready: ${
        selectedPixels.toLocaleString()} glass pixels. Use detection as starting point to edit it.`);
    return true;
  } catch (error) {
    if (job === generationSerial) {
      $('detection-status').textContent = 'Automatic preview failed. Retry or check the helper build.';
      status(error.message, true);
    }
    return false;
  } finally {
    if (job === generationSerial) {
      detecting = false;
      controls();
    }
  }
}
function fit() {
  if (!editor)
    return;
  zoom = Math.min((canvas.width - 50) / editor.width, (canvas.height - 50) / editor.height);
  ox = (canvas.width - editor.width * zoom) / 2;
  oy = (canvas.height - editor.height * zoom) / 2;
  redraw();
}
function redraw() {
  if (!frame) {
    frame = true;
    requestAnimationFrame(render);
  }
}
function changed(mark = true) {
  if (mark)
    dirty = true;
  overlayDirty = true;
  controls();
  redraw();
  if (automatic && !editor.stroke) {
    const m = compareMasks(editor.pixels, editor.width, editor.height, automatic.pixels, automatic.width,
                           automatic.height);
    $('metrics').textContent =
        `Authored glass covered ${(m.recall * 100).toFixed(1)}% · Additional automatic ${
            m.falseGlass.toLocaleString()} px · Missed authored ${m.missedGlass.toLocaleString()} px`;
  }
}
function actualAt(x, y) {
  return automatic &&
         !!automatic.pixels[Math.floor((y + .5) * automatic.height / editor.height) * automatic.width +
                            Math.floor((x + .5) * automatic.width / editor.width)];
}
function selected(x, y) {
  if (x < 0 || y < 0 || x >= editor.width || y >= editor.height)
    return false;
  return activeView === 'auto' ? actualAt(x, y) : !!editor.pixels[y * editor.width + x];
}
function updateOverlay() {
  const {width : w, height : h} = editor, data = maskImage.data, view = activeView,
                             tint = $('overlay').checked;
  const contour = new Path2D();
  let edges = 0;
  function edge(x0, y0, x1, y1) {
    if (++edges <= 200000) {
      contour.moveTo(x0, y0);
      contour.lineTo(x1, y1);
    }
  }
  let count = 0;
  for (let y = 0; y < h; y++)
    for (let x = 0; x < w; x++) {
      const i = y * w + x, p = i * 4, e = !!editor.pixels[i], a = actualAt(x, y);
      if (e)
        count++;
      data[p] = 83;
      data[p + 1] = 228;
      data[p + 2] = 172;
      data[p + 3] = 0;
      if (view === 'texture')
        continue;
      const s = view === 'auto' ? a : e;
      if (s && tint)
        data[p + 3] = 73;
      if (s) {
        const left = !selected(x - 1, y), right = !selected(x + 1, y), top = !selected(x, y - 1),
              bottom = !selected(x, y + 1);
        if (left || right || top || bottom) {
          data[p] = 125;
          data[p + 1] = 255;
          data[p + 2] = 212;
          data[p + 3] = 240;
          if (left)
            edge(x, y, x, y + 1);
          if (right)
            edge(x + 1, y, x + 1, y + 1);
          if (top)
            edge(x, y, x + 1, y);
          if (bottom)
            edge(x, y + 1, x + 1, y + 1);
        }
      }
      if (view === 'difference' && automatic && a !== e) {
        data[p] = a ? 255 : 158;
        data[p + 1] = a ? 112 : 133;
        data[p + 2] = a ? 100 : 255;
        data[p + 3] = 180;
      }
    }
  maskCtx.putImageData(maskImage, 0, 0);
  overlayDirty = false;
  outline = edges <= 200000 ? contour : null;
  $('coverage').textContent = `${count.toLocaleString()} glass pixels · ${
      (count / (w * h) * 100).toFixed(1)}%${dirty ? ' · Unsaved' : ''}`;
}
function render() {
  frame = false;
  ctx.clearRect(0, 0, canvas.width, canvas.height);
  if (!editor)
    return;
  activeView = $('view').value;
  if (overlayDirty)
    updateOverlay();
  ctx.imageSmoothingEnabled = false;
  ctx.drawImage(image, ox, oy, editor.width * zoom, editor.height * zoom);
  ctx.drawImage(maskCanvas, ox, oy, editor.width * zoom, editor.height * zoom);
  if (outline && zoom < 4 && activeView !== 'texture') {
    ctx.save();
    ctx.translate(ox, oy);
    ctx.scale(zoom, zoom);
    ctx.strokeStyle = '#a1ffda';
    ctx.lineWidth = 1.25 / zoom;
    ctx.stroke(outline);
    ctx.restore();
  }
  const x0 = Math.max(0, Math.floor(-ox / zoom)),
        x1 = Math.min(editor.width, Math.ceil((canvas.width - ox) / zoom));
  const y0 = Math.max(0, Math.floor(-oy / zoom)),
        y1 = Math.min(editor.height, Math.ceil((canvas.height - oy) / zoom));
  if (zoom >= 6 && $('grid').checked) {
    ctx.strokeStyle = '#ffffff26';
    ctx.lineWidth = 1;
    ctx.beginPath();
    for (let x = x0; x <= x1; x++) {
      ctx.moveTo(ox + x * zoom, Math.max(0, oy));
      ctx.lineTo(ox + x * zoom, Math.min(canvas.height, oy + editor.height * zoom));
    }
    for (let y = y0; y <= y1; y++) {
      ctx.moveTo(Math.max(0, ox), oy + y * zoom);
      ctx.lineTo(Math.min(canvas.width, ox + editor.width * zoom), oy + y * zoom);
    }
    ctx.stroke();
  }
  if (zoom >= 4 && $('view').value !== 'texture') {
    ctx.strokeStyle = '#a1ffda';
    ctx.lineWidth = 1.5;
    ctx.beginPath();
    for (let y = y0; y < y1; y++)
      for (let x = x0; x < x1; x++)
        if (selected(x, y)) {
          const l = ox + x * zoom, t = oy + y * zoom;
          if (!selected(x - 1, y)) {
            ctx.moveTo(l, t);
            ctx.lineTo(l, t + zoom);
          }
          if (!selected(x + 1, y)) {
            ctx.moveTo(l + zoom, t);
            ctx.lineTo(l + zoom, t + zoom);
          }
          if (!selected(x, y - 1)) {
            ctx.moveTo(l, t);
            ctx.lineTo(l + zoom, t);
          }
          if (!selected(x, y + 1)) {
            ctx.moveTo(l, t + zoom);
            ctx.lineTo(l + zoom, t + zoom);
          }
        }
    ctx.stroke();
  }
  const canvasPosition = pointer && canvasPoint(pointer);
  const insideCanvas = canvasPosition && canvasPosition.x >= 0 && canvasPosition.x < canvas.width &&
                       canvasPosition.y >= 0 && canvasPosition.y < canvas.height;
  const point = insideCanvas ? texturePoint(canvasPosition) : null;
  $('pixel').textContent = point && onTexture(point) ? `Pixel ${point.x}, ${point.y}` : 'Outside texture';
  drawEditPreview(point);
  $('zoom').textContent = `${Math.round(zoom * 100)}%`;
}
function drawAreaOutline(bounds, color, tint) {
  const left = ox + bounds.left * zoom, top = oy + bounds.top * zoom;
  const width = (bounds.right - bounds.left) * zoom, height = (bounds.bottom - bounds.top) * zoom;
  ctx.save();
  if (tint) {
    ctx.fillStyle = tint;
    ctx.fillRect(left, top, width, height);
  }
  ctx.strokeStyle = color;
  ctx.lineWidth = 1;
  ctx.setLineDash([ 4, 3 ]);
  ctx.strokeRect(left, top, width, height);
  ctx.restore();
}
function makeClipboardPreview({width, height, pixels}) {
  const preview = document.createElement('canvas');
  preview.width = width;
  preview.height = height;
  const previewContext = preview.getContext('2d');
  const glassTint = [ 110, 255, 189, 165 ];
  const frameTint = [ 255, 130, 108, 84 ];
  // Build once per copy, using a small row buffer even for a full atlas.
  const strip = previewContext.createImageData(width, Math.min(32, height));
  for (let top = 0; top < height; top += strip.height) {
    const rows = Math.min(strip.height, height - top);
    for (let index = 0; index < rows * width; index++) {
      const tint = pixels[top * width + index] ? glassTint : frameTint;
      strip.data.set(tint, index * 4);
    }
    previewContext.putImageData(strip, 0, top, 0, 0, width, rows);
  }
  return preview;
}
function drawPastePreview(point) {
  const bounds = pasteBounds(editor.width, editor.height, point, clipboard);
  const {left, top, right, bottom} = bounds;
  const width = right - left, height = bottom - top;
  ctx.drawImage(clipboardPreview, left - point.x, top - point.y, width, height, ox + left * zoom,
                oy + top * zoom, width * zoom, height * zoom);
  drawAreaOutline(bounds, '#ffdb8e');
}
function drawEditPreview(point) {
  if (busy || space || activeView !== 'edit' || drag?.kind === 'pan' || drag?.kind === 'brush')
    return;
  const hasHover = point && onTexture(point);
  if (selecting) {
    const bounds = drag ? paintBounds(editor.width, editor.height, drag.start, drag.last)
                        : selection ?? (hasHover ? paintBounds(editor.width, editor.height, point) : null);
    if (bounds)
      drawAreaOutline(bounds, '#a5ccff', '#82b6ff38');
  } else if (placingPaste) {
    if (hasHover)
      drawPastePreview(point);
  } else if (drag || hasHover) {
    drawPaintPreview(point);
  }
}
function drawPaintPreview(point) {

  const start = drag?.start ?? point;
  const end = drag?.last ?? point;
  const radius = drag || $('rectangle').checked ? 0 : brushRadius();
  const bounds = paintBounds(editor.width, editor.height, start, end, radius);
  const value = drag?.value ?? mode;
  ctx.fillStyle = value ? '#6effbda6' : '#ff826ca6';
  if (drag?.kind === 'rectangle') {
    // A pending rectangle can cover the entire texture. Draw its footprint in one pass.
    ctx.fillRect(ox + bounds.left * zoom, oy + bounds.top * zoom, (bounds.right - bounds.left) * zoom,
                 (bounds.bottom - bounds.top) * zoom);
  } else {
    // Preview only pixels the next click will change, including at atlas edges.
    for (let y = bounds.top; y < bounds.bottom; y++) {
      for (let x = bounds.left; x < bounds.right; x++) {
        if (editor.pixels[y * editor.width + x] !== value) {
          ctx.fillRect(ox + x * zoom, oy + y * zoom, zoom, zoom);
        }
      }
    }
  }
  ctx.strokeStyle = value ? '#a1ffda' : '#ffad9a';
  ctx.lineWidth = 1;
  ctx.strokeRect(ox + bounds.left * zoom, oy + bounds.top * zoom, (bounds.right - bounds.left) * zoom,
                 (bounds.bottom - bounds.top) * zoom);
}
function canvasPoint(event) {
  const rect = canvas.getBoundingClientRect();
  return {
    x : (event.clientX - rect.left) * canvas.width / rect.width,
    y : (event.clientY - rect.top) * canvas.height / rect.height
  };
}
function texturePoint(point) {
  return {x : Math.floor((point.x - ox) / zoom), y : Math.floor((point.y - oy) / zoom)};
}
function onTexture(point) {
  return point.x >= 0 && point.y >= 0 && point.x < editor.width && point.y < editor.height;
}
function zoomAt(factor, x = canvas.width / 2, y = canvas.height / 2) {
  const next = Math.max(.03, Math.min(64, zoom * factor)), ratio = next / zoom;
  ox = x - (x - ox) * ratio;
  oy = y - (y - oy) * ratio;
  zoom = next;
  redraw();
}
canvas.oncontextmenu = e => e.preventDefault();
canvas.onpointerdown = event => {
  if (!editor || busy || drag || event.button > 2)
    return;
  canvas.focus({preventScroll : true});
  trackPointer(event);
  const canvasPosition = canvasPoint(event);
  const point = texturePoint(canvasPosition);
  const pan = space || event.button === 1 || event.button === 2;
  if (!pan && !onTexture(point))
    return;
  if (!pan && $('view').value !== 'edit') {
    status('Switch to Authored aperture to edit.');
    return;
  }
  event.preventDefault();
  if (!pan && placingPaste) {
    placingPaste = false;
    const pasted = editor.pasteArea(point, clipboard);
    changed(pasted);
    status(pasted ? 'Area pasted. Undo reverses the whole paste.'
                  : 'The destination already matches the copied area.');
    return;
  }
  const kind = pan ? 'pan' : selecting ? 'select' : $('rectangle').checked ? 'rectangle' : 'brush';
  canvas.setPointerCapture(event.pointerId);
  drag = {
    id : event.pointerId,
    kind,
    start : point,
    last : point,
    canvasPosition,
    value : mode,
    radius : brushRadius()
  };
  if (pan)
    canvas.style.cursor = 'grabbing';
  if (kind === 'brush') {
    editor.begin();
    editor.paint(point.x, point.y, drag.value, drag.radius);
    changed();
  }
  controls();
  redraw();
};
canvas.onpointermove = event => {
  if (!editor || (drag && drag.id !== event.pointerId))
    return;
  trackPointer(event);
  if (!drag)
    return;
  const canvasPosition = canvasPoint(event);
  if (drag.kind === 'pan') {
    ox += canvasPosition.x - drag.canvasPosition.x;
    oy += canvasPosition.y - drag.canvasPosition.y;
    drag.canvasPosition = canvasPosition;
    return;
  }
  const point = texturePoint(canvasPosition);
  if (drag.kind === 'brush' && (point.x !== drag.last.x || point.y !== drag.last.y)) {
    editor.line(drag.last, point, drag.value, drag.radius);
    changed();
  }
  drag.last = point;
};
function trackPointer(event) {
  pointer = event;
  redraw();
}
canvas.onpointerenter = trackPointer;
canvas.onpointerleave = () => trackPointer(null);
brush.oninput = () => {
  const size = brushRadius() * 2 + 1;
  $('brush-size').value = `${size} px`;
  brush.setAttribute('aria-valuetext', `${size} pixels`);
  redraw();
};
$('brush-control').addEventListener('wheel', event => {
  if (!event.deltaY)
    return;
  event.preventDefault();
  if (event.deltaY < 0)
    brush.stepUp();
  else
    brush.stepDown();
  brush.oninput();
}, {passive : false});
$('rectangle').onchange = () => {
  clearAreaTools();
  controls();
  redraw();
};
function endDrag(commit) {
  if (!drag)
    return;
  if (drag.kind === 'brush') {
    editor.end();
    changed();
  } else if (commit && drag.kind === 'rectangle') {
    changed(editor.rectangle(drag.start, drag.last, drag.value));
  } else if (commit && drag.kind === 'select') {
    selection = paintBounds(editor.width, editor.height, drag.start, drag.last);
    status('Area selected. Click Copy or press Ctrl+C.');
  }
  drag = null;
  canvas.style.cursor = '';
  controls();
  redraw();
}
canvas.onpointerup = event => {
  if (drag?.id === event.pointerId) {
    canvas.onpointermove(event);
    endDrag(true);
  }
};
canvas.onpointercancel = canvas.onlostpointercapture = event => {
  if (drag?.id === event.pointerId) {
    endDrag(false);
    trackPointer(null);
  }
};
canvas.onwheel = event => {
  if (!editor)
    return;
  event.preventDefault();
  // Wheel events can round client coordinates that PointerEvents report precisely.
  pointer ??= event;
  const point = canvasPoint(pointer);
  zoomAt(Math.exp(-event.deltaY * .0015), point.x, point.y);
};
function clearAreaTools() {
  selecting = false;
  selection = null;
  placingPaste = false;
}
$('select-area').onclick = () => {
  const enabled = !selecting;
  clearAreaTools();
  selecting = enabled;
  if (selecting)
    status('Drag a rectangle around the aperture area to copy.');
  controls();
  redraw();
};
$('copy-area').onclick = () => {
  clipboard = editor.copyArea(selection);
  clipboardPreview = null;
  status(`Copied ${clipboard.width} × ${clipboard.height} pixels. Click Paste or press Ctrl+V.`);
  controls();
};
$('paste-area').onclick = () => {
  clipboardPreview ??= makeClipboardPreview(clipboard);
  clearAreaTools();
  placingPaste = true;
  status('Line up the copied glass and frame, then click to paste. Esc cancels placement.');
  controls();
  redraw();
};
$('add').onclick = () => {
  clearAreaTools();
  mode = 1;
  controls();
  redraw();
};
$('erase').onclick = () => {
  clearAreaTools();
  mode = 0;
  controls();
  redraw();
};
$('undo').onclick = () => {
  if (editor && !busy && !drag) {
    editor.undo();
    changed();
  }
};
$('redo').onclick = () => {
  if (editor && !busy && !drag) {
    editor.redo();
    changed();
  }
};
$('fit').onclick = fit;
$('minus').onclick = () => zoomAt(1 / 1.5);
$('plus').onclick = () => zoomAt(1.5);
for (const id of ['grid', 'overlay'])
  $(id).onchange = () => {
    overlayDirty = true;
    redraw();
  };
$('view').onchange = async () => {
  const view = $('view').value;
  controls();
  if ([ 'auto', 'difference' ].includes(view) && !automatic)
    await runDetection({showPreview : false});
  overlayDirty = true;
  redraw();
};
$('live-preview').onchange = () => {
  if ($('live-preview').checked && editor)
    runDetection();
  else {
    cancelDetection();
    controls();
  }
};
$('search').oninput = library;
$('all').onchange = library;
$('scan').onclick = () => {
  if (drag || !unchanged())
    return;
  cancelDetection();
  task('Scanning loose textures and BSA directories…', async () => {
    state =
        await api('scan', {sources : $('sources').value.split(/\r?\n/).map(s => s.trim()).filter(Boolean)});
    current = null;
    editor = null;
    clearAreaTools();
    automatic = null;
    dirty = false;
    library();
    redraw();
    $('texture-name').textContent = 'Choose a window texture';
    $('texture-source').textContent = 'Open a texture from the library to begin.';
    $('dimensions').textContent = '—';
    $('pixel').textContent = 'No texture selected';
    $('coverage').textContent = '';
    $('welcome').hidden = false;
    $('welcome').style.display = '';
    $('detection-status').textContent = 'Open a texture to preview an aperture automatically.';
    $('metrics').textContent = 'The preview leaves your authored mask untouched until you use it.';
    status(`Found ${state.entries.length.toLocaleString()} diffuse textures.${
        state.warnings.length ? ' ' + state.warnings.join(' · ') : ''}`);
  });
};
$('browse').onclick = () => task('Choose a source folder in the folder dialog…', async () => {
  const result = await api('browse');
  if (result.path)
    $('sources').value = [ $('sources').value.trim(), result.path ].filter(Boolean).join('\n');
  status('Source added. Scan textures to refresh the library.');
});
$('output-browse').onclick = () => task('Choose the output mod folder…', async () => {
  const result = await api('browse');
  if (result.path)
    $('output').value = result.path;
  status('Output selected. The next save writes to this mod folder.');
});
$('scope').onclick = () => {
  if (current)
    load(current, {
      model : $('model').value.trim().replaceAll('\\', '/').toLowerCase(),
      shape : $('shape').value.trim().toLowerCase()
    });
};
$('detect').onclick = () => runDetection();
$('use-auto').onclick = async () => {
  if (!editor || busy || drag || detecting)
    return;
  if (!automatic && !await runDetection())
    return;
  if (!automatic)
    return;
  const mask = new Uint8Array(editor.width * editor.height);
  for (let y = 0; y < editor.height; y++)
    for (let x = 0; x < editor.width; x++)
      mask[y * editor.width + x] = actualAt(x, y) ? 1 : 0;
  editor.replace(mask);
  $('view').value = 'edit';
  changed();
  status('Automatic mask copied. Review and correct it before saving as an expected result.');
};
$('clear').onclick = () => {
  if (editor && !busy && !drag) {
    editor.replace(new Uint8Array(editor.pixels.length));
    $('view').value = 'edit';
    changed();
  }
};
$('save').onclick = () => {
  if (!editor || busy || drag)
    return;
  task('Validating and saving aperture…', async () => {
    if ($('model').value.trim() !== savedScope.model || $('shape').value.trim() !== savedScope.shape)
      throw Error('Scope fields changed. Use “Load this scope” before editing or saving.');
    const out = $('output').value.trim();
    if (out !== state.output) {
      state = await api('output', {path : out});
      // Loading the destination revision lets the service merge that mod’s profiles.
      const destination = await api('texture', {id : current.id, ...savedScope});
      revision = destination.revision;
    }
    const result = await api('save', {
      id : current.id,
      width : editor.width,
      height : editor.height,
      rows : encodeRows(editor.pixels, editor.width, editor.height),
      expectedRevision : revision,
      ...savedScope
    });
    revision = result.revision;
    dirty = false;
    changed(false);
    status(`Saved ${result.file}. Install or enable this mod folder, then restart Skyrim. Expected label: ${
        result.label}`);
  });
};
document.addEventListener('keydown', e => {
  const shortcut = e.ctrlKey || e.metaKey;
  const key = e.key.toLowerCase();
  if (shortcut && key === 's') {
    e.preventDefault();
    $('save').click();
    return;
  }
  if ([ 'INPUT', 'TEXTAREA', 'SELECT' ].includes(document.activeElement.tagName))
    return;
  if (key === 'escape' && (selecting || placingPaste)) {
    e.preventDefault();
    endDrag(false);
    clearAreaTools();
    controls();
    redraw();
    status('Area tool canceled.');
    return;
  }
  if (e.code === 'Space') {
    space = true;
    e.preventDefault();
    redraw();
  }
  if (shortcut && key === 'c' && !$('copy-area').disabled) {
    e.preventDefault();
    $('copy-area').click();
  } else if (shortcut && key === 'v' && !$('paste-area').disabled) {
    e.preventDefault();
    $('paste-area').click();
  } else if (shortcut && key === 'z') {
    e.preventDefault();
    $(e.shiftKey ? 'redo' : 'undo').click();
  } else if (shortcut && key === 'y') {
    e.preventDefault();
    $('redo').click();
  } else if (!shortcut && key === 'b')
    $('add').click();
  else if (!shortcut && key === 'e')
    $('erase').click();
});
document.addEventListener('keyup', e => {
  if (e.code === 'Space') {
    space = false;
    redraw();
  }
});
window.addEventListener('blur', () => {
  space = false;
  endDrag(false);
  trackPointer(null);
});
window.addEventListener('beforeunload', e => {
  if (dirty) {
    e.preventDefault();
    e.returnValue = '';
  }
});
new ResizeObserver(() => {
  canvas.width = canvas.clientWidth;
  canvas.height = canvas.clientHeight;
  redraw();
}).observe($('viewport'));
await task('Loading editor…', async () => {
  state = await api('state');
  $('sources').value = state.sources.join('\n');
  $('output').value = state.output;
  library();
  if (!state.helperReady)
    status('Build the DDS helper first: cmake --build build --config Release --target WindowsillTextureTool',
           true);
  else if (state.sources.length) {
    state = await api('scan', {sources : state.sources});
    library();
    status(`Found ${state.entries.length} diffuse textures. Choose a window from the library.`);
  } else
    status('Add your Skyrim Data folder or a mod folder, then scan textures.');
});
