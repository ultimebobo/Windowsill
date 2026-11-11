// Draw and pick openings and architectural context in an orthographic viewport.
import {add, cross, dot, scale, subtract, unit} from './model.mjs';
import {pickGeometry} from './geometry.mjs';

const palette = {interior: '#8aafff', exterior: '#7bdcc5', frame: '#b9c6d4',
                 selected: '#ffca78', expected: '#70e7b8', prediction: '#ca9efa'};

// Compile the lightweight shaded context renderer.
function contextProgram(gl) {
  const vertex = `#version 300 es
    in vec3 position;
    uniform vec3 center, right, up, towardEye;
    uniform vec3 extent;
    out vec3 local;
    void main() {
      local = position - center;
      gl_Position = vec4(dot(local, right) / extent.x, dot(local, up) / extent.y,
                         -dot(local, towardEye) / extent.z, 1.0);
    }`;
  const fragment = `#version 300 es
    precision highp float;
    uniform vec3 towardEye;
    uniform vec2 heightBand;
    uniform vec3 color;
    in vec3 local;
    out vec4 pixel;
    void main() {
      if (local.z < heightBand.x || local.z > heightBand.y) discard;
      vec3 normal = normalize(cross(dFdx(local), dFdy(local)));
      float shade = 0.47 + 0.34 * abs(dot(normal, normalize(vec3(-0.4, -0.6, 1.0)))) +
                    0.19 * abs(dot(normal, towardEye));
      pixel = vec4(color * shade, 1.0);
    }`;
  const program = gl.createProgram();
  for (const [type, source] of [[gl.VERTEX_SHADER, vertex], [gl.FRAGMENT_SHADER, fragment]]) {
    const shader = gl.createShader(type);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) throw Error(gl.getShaderInfoLog(shader));
    gl.attachShader(program, shader);
    gl.deleteShader(shader);
  }
  gl.linkProgram(program);
  if (!gl.getProgramParameter(program, gl.LINK_STATUS)) throw Error(gl.getProgramInfoLog(program));
  return program;
}

// Render architectural triangles in batches, with a common view for the canvas overlays.
class ContextRenderer {
  // Set up a separate WebGL canvas so the opening overlay remains visible through walls.
  constructor(canvas) {
    const gl = canvas.getContext('webgl2', {alpha: true, antialias: true});
    this.gl = gl;
    this.buffers = [];
    if (!gl) return;
    this.program = contextProgram(gl);
    this.position = gl.getAttribLocation(this.program, 'position');
    this.uniform = Object.fromEntries(
        ['center', 'right', 'up', 'towardEye', 'extent', 'heightBand', 'color'].map(
            name => [name, gl.getUniformLocation(this.program, name)]));
  }

  // Upload one position buffer for each architectural layer.
  setGeometry(geometry) {
    const gl = this.gl;
    if (!gl) return;
    this.buffers.forEach(item => gl.deleteBuffer(item.buffer));
    this.buffers = [];
    const layers = new Map();
    for (const mesh of geometry?.meshes ?? []) {
      if (!layers.has(mesh.layer)) layers.set(mesh.layer, []);
      layers.get(mesh.layer).push(mesh);
    }
    for (const [layer, meshes] of layers) {
      const positions = new Float32Array(meshes.reduce((sum, mesh) => sum + mesh.indices.length * 3, 0));
      let offset = 0;
      for (const mesh of meshes) {
        for (const index of mesh.indices) {
          for (let axis = 0; axis < 3; axis++) positions[offset++] = mesh.positions[3 * index + axis];
        }
      }
      const buffer = gl.createBuffer();
      gl.bindBuffer(gl.ARRAY_BUFFER, buffer);
      gl.bufferData(gl.ARRAY_BUFFER, positions, gl.STATIC_DRAW);
      this.buffers.push({layer, buffer, count: positions.length / 3});
    }
  }

  // Draw geometry using the same projection and height band as wall picking.
  draw(view, show) {
    const gl = this.gl;
    if (!gl) return;
    gl.viewport(0, 0, gl.canvas.width, gl.canvas.height);
    gl.clearColor(0, 0, 0, 0);
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
    if (!show || !this.buffers.length) return;
    const {right, up, towardEye, center, width, height, pixelsPerUnit, depth, band} = view;
    gl.useProgram(this.program);
    gl.enable(gl.DEPTH_TEST);
    gl.uniform3fv(this.uniform.center, center);
    gl.uniform3fv(this.uniform.right, right);
    gl.uniform3fv(this.uniform.up, up);
    gl.uniform3fv(this.uniform.towardEye, towardEye);
    gl.uniform3f(this.uniform.extent, width / (2 * pixelsPerUnit), height / (2 * pixelsPerUnit), depth);
    gl.uniform2f(this.uniform.heightBand, band[0] - center[2], band[1] - center[2]);
    gl.enableVertexAttribArray(this.position);
    const colors = {'Render fallback': [0.25, 0.32, 0.40], Collision: [0.21, 0.27, 0.34],
                    Terrain: [0.20, 0.25, 0.26]};
    for (const {layer, buffer, count} of this.buffers) {
      gl.bindBuffer(gl.ARRAY_BUFFER, buffer);
      gl.vertexAttribPointer(this.position, 3, gl.FLOAT, false, 0, 0);
      gl.uniform3fv(this.uniform.color, colors[layer]);
      gl.drawArrays(gl.TRIANGLES, 0, count);
    }
  }
}

// Construct the corners of a vertical window rectangle around its captured center.
function corners(opening) {
  const sideways = scale(unit(cross([0, 0, 1], opening.normal)), opening.width / 2);
  const upward = [0, 0, opening.height / 2];
  return [[-1, -1], [1, -1], [1, 1], [-1, 1]].map(
      ([side, height]) => add(opening.center, add(scale(sideways, side), scale(upward, height))));
}

// Draw a guide line in a canvas projection.
function line(ctx, a, b) {
  ctx.beginPath();
  ctx.moveTo(...a.slice(0, 2));
  ctx.lineTo(...b.slice(0, 2));
  ctx.stroke();
}

// Measure distance to a projected edge, including the collapsed plan-view rectangle.
function edgeDistance(point, a, b) {
  const dx = b[0] - a[0], dy = b[1] - a[1];
  const t = Math.max(0, Math.min(1, ((point[0] - a[0]) * dx + (point[1] - a[1]) * dy) /
                                     Math.max(1e-9, dx * dx + dy * dy)));
  return Math.hypot(point[0] - a[0] - t * dx, point[1] - a[1] - t * dy);
}

// Check whether a projected rectangle contains the pointer.
function contains(point, rectangle) {
  let inside = false;
  for (let index = 0; index < rectangle.length; index++) {
    const [ax, ay] = rectangle[index], [bx, by] = rectangle[(index + 1) % rectangle.length];
    if ((ay > point[1]) !== (by > point[1]) &&
        point[0] < ax + (bx - ax) * (point[1] - ay) / (by - ay)) inside = !inside;
  }
  return inside;
}

// Own the interaction and projection for one side of the editor.
export class Viewport {
  // Wire pointer gestures and resize the two stacked canvases.
  constructor(root, side, onPick) {
    this.root = root;
    this.side = side;
    this.onPick = onPick;
    this.canvas = root.querySelector('.overlay');
    this.contextCanvas = root.querySelector('.context');
    this.context = new ContextRenderer(this.contextCanvas);
    this.ctx = this.canvas.getContext('2d');
    this.openings = [];
    this.shells = [];
    this.center = [0, 0, 0];
    this.radius = 200;
    this.depth = 4000;
    this.yaw = 0;
    this.elevation = Math.PI / 2;
    this.band = [-1e9, 1e9];
    this.showContext = true;
    this.targets = [];
    this.predictions = [];
    this.canvas.addEventListener('pointerdown', event => this.startDrag(event));
    this.canvas.addEventListener('pointermove', event => this.movePointer(event));
    this.canvas.addEventListener('pointerup', event => this.endDrag(event));
    this.canvas.addEventListener('pointercancel', () => { this.drag = null; });
    this.canvas.addEventListener('pointerleave', () => { this.hover = null; this.schedule(); });
    this.canvas.addEventListener('contextmenu', event => event.preventDefault());
    this.canvas.addEventListener('wheel', event => this.zoom(event), {passive: false});
    new ResizeObserver(() => this.resize()).observe(root);
  }

  // Reset to the captured openings and shell outlines.
  setScene(openings, shells = [], entrance = null) {
    this.openings = openings;
    this.shells = shells;
    this.entrance = entrance;
    this.predictions = [];
    this.prediction = null;
    this.setGeometry(null);
    this.fit();
  }

  // Supply optional real architecture in the same native coordinate system.
  setGeometry(geometry) {
    this.geometry = geometry;
    this.context.setGeometry(geometry);
    this.schedule();
  }

  // Choose a standard view without changing the current zoom or center.
  preset(mode) {
    this.yaw = mode === 'orbit' ? -Math.PI / 5 : 0;
    this.elevation = mode === 'plan' ? Math.PI / 2 : mode === 'elevation' ? 0 : Math.PI / 6;
    this.schedule();
  }

  // Frame all captured openings, using shell or geometry bounds for a windowless scene.
  fit() {
    let points = this.openings.flatMap(corners);
    points.push(...this.predictions.map(pose => pose.center));
    if (this.prediction) points.push(this.prediction.center);
    if (!points.length) points = this.shells.flat();
    if (!points.length) points = (this.geometry?.meshes ?? []).flatMap(mesh => [mesh.low, mesh.high]);
    if (!points.length) {
      this.schedule();
      return;
    }
    const low = [0, 1, 2].map(axis => Math.min(...points.map(point => point[axis])));
    const high = [0, 1, 2].map(axis => Math.max(...points.map(point => point[axis])));
    this.center = scale(add(low, high), 0.5);
    this.radius = Math.max(100, Math.hypot(...subtract(high, low)) * 0.54);
    this.depth = Math.max(8000, this.radius * 6);
    this.schedule();
  }

  // Center and zoom to a single opening or saved destination.
  focus(pose) {
    this.center = [...pose.center];
    this.radius = Math.max(260, (pose.width ?? 160) * 2.3, (pose.height ?? 160) * 1.8);
    this.schedule();
  }

  // Align the canvas resolution with its CSS size and device pixel ratio.
  resize() {
    const ratio = Math.min(window.devicePixelRatio, 2);
    for (const canvas of [this.canvas, this.contextCanvas]) {
      canvas.width = Math.max(1, Math.round(this.root.clientWidth * ratio));
      canvas.height = Math.max(1, Math.round(this.root.clientHeight * ratio));
    }
    this.schedule();
  }

  // Build the orthographic camera shared by context, markers and wall picking.
  view() {
    const width = this.root.clientWidth, height = this.root.clientHeight;
    const right = [Math.cos(this.yaw), Math.sin(this.yaw), 0];
    const towardEye = [Math.sin(this.yaw) * Math.cos(this.elevation),
                       -Math.cos(this.yaw) * Math.cos(this.elevation), Math.sin(this.elevation)];
    const up = cross(towardEye, right);
    return {width, height, right, towardEye, up, center: this.center, band: this.band, depth: this.depth,
            pixelsPerUnit: Math.min(width, height) / (2 * this.radius)};
  }

  // Project a Skyrim point into CSS pixels, retaining depth for pick ordering.
  project(point, view) {
    const local = subtract(point, view.center);
    return [view.width / 2 + dot(local, view.right) * view.pixelsPerUnit,
            view.height / 2 - dot(local, view.up) * view.pixelsPerUnit, dot(local, view.towardEye)];
  }

  // Delay drawing until the next animation frame and coalesce UI events.
  schedule() {
    if (this.queued) return;
    this.queued = requestAnimationFrame(() => { this.queued = 0; this.draw(); });
  }

  // Show the context, shell guides, opening markers and the current review.
  draw() {
    const view = this.view();
    if (!view.width || !view.height) return;
    const ctx = this.ctx;
    this.context.draw(view, this.showContext);
    ctx.setTransform(this.canvas.width / view.width, 0, 0, this.canvas.height / view.height, 0, 0);
    ctx.clearRect(0, 0, view.width, view.height);
    const project = point => this.project(point, view);
    this.drawGuides(ctx, view, project);
    const displayed = this.openings.filter(opening => this.visible(opening));
    const sorted = displayed.map(opening => [project(opening.center)[2], opening]).sort((a, b) => a[0] - b[0]);
    for (const [, opening] of sorted) {
      if (opening.id !== this.selected?.id && opening.id !== this.hover?.id) this.drawOpening(ctx, opening, project);
    }
    if (this.hover && this.hover.id !== this.selected?.id) this.drawOpening(ctx, this.hover, project, true);
    if (this.selected) this.drawOpening(ctx, this.selected, project, true);
    this.drawCurrentMatches(ctx, project);
    this.targets.forEach((target, index) => {
      if (target.kind === 'wall') this.drawFootprint(ctx, target, palette.expected, project);
      const label = this.targets.length > 1 ? `Expected ${index + 1}` : 'Expected';
      this.drawMarker(ctx, target, palette.expected, label, project);
    });
    if (this.draft) {
      this.drawFootprint(ctx, this.draft, palette.selected, project);
      this.drawMarker(ctx, this.draft, palette.selected, 'Wall point', project);
    }
  }

  // Plot the recorded exterior centers, labeling only the active opening.
  drawCurrentMatches(ctx, project) {
    ctx.fillStyle = palette.prediction;
    ctx.beginPath();
    for (const {center} of this.predictions) {
      if (center[2] < this.band[0] || center[2] > this.band[1]) continue;
      const [x, y] = project(center);
      ctx.moveTo(x + 3, y);
      ctx.arc(x, y, 3, 0, Math.PI * 2);
    }
    ctx.fill();
    if (this.prediction) this.drawMarker(ctx, this.prediction, palette.prediction, 'Current', project);
  }

  // Draw the captured host boxes and a stable world-axis indicator.
  drawGuides(ctx, view, project) {
    if (!this.geometry || !this.showContext) {
      ctx.strokeStyle = '#3d5267';
      ctx.lineWidth = 1;
      ctx.setLineDash([4, 5]);
      for (const box of this.shells) {
        box.forEach((point, index) => {
          for (const axis of [1, 2, 4]) {
            if (!(index & axis)) line(ctx, project(point), project(box[index | axis]));
          }
        });
      }
      ctx.setLineDash([]);
    }
    if (this.entrance) {
      const [x, y] = project(this.entrance);
      ctx.strokeStyle = '#b9a46f';
      ctx.strokeRect(x - 3, y - 3, 6, 6);
    }
    const origin = [30, view.height - 28];
    [[1, 0, 0], [0, 1, 0], [0, 0, 1]].forEach((axis, index) => {
      const tip = add(origin, [dot(axis, view.right) * 15, -dot(axis, view.up) * 15]);
      if (Math.hypot(...subtract(tip, origin)) < 5) return;
      ctx.strokeStyle = ctx.fillStyle = ['#ff9b91', '#84d8af', '#9bb5ff'][index];
      line(ctx, origin, tip);
      ctx.font = '10px monospace';
      ctx.fillText('XYZ'[index], tip[0] + 3, tip[1]);
    });
  }

  // Draw each opening rectangle and the stronger active selection.
  drawOpening(ctx, opening, project, strong = false) {
    const chosen = opening.id === this.selected?.id;
    const color = chosen ? palette.selected : opening.frame ? palette.frame : palette[this.side];
    const points = corners(opening).map(project);
    ctx.strokeStyle = color;
    ctx.fillStyle = color;
    ctx.globalAlpha = strong ? 1 : 0.62;
    ctx.lineWidth = strong ? 2 : 1.2;
    ctx.beginPath();
    ctx.moveTo(...points[0].slice(0, 2));
    points.slice(1).forEach(point => ctx.lineTo(...point.slice(0, 2)));
    ctx.closePath();
    ctx.stroke();
    const [x, y] = project(opening.center);
    ctx.beginPath();
    ctx.arc(x, y, strong ? 4 : 2.4, 0, Math.PI * 2);
    ctx.fill();
    ctx.globalAlpha = 1;
    if (strong) {
      this.drawMarker(ctx, {...opening, normal: this.side === 'interior' ? scale(opening.normal, -1) :
                            opening.normal}, color, opening.name, project);
    }
  }

  // Draw a labeled destination and its exterior-facing direction.
  drawMarker(ctx, pose, color, label, project) {
    const [x, y] = project(pose.center);
    const end = project(add(pose.center, scale(pose.normal, this.radius * 0.14)));
    ctx.strokeStyle = color;
    ctx.lineWidth = 1.6;
    line(ctx, [x, y], end);
    ctx.beginPath();
    ctx.arc(x, y, 5.4, 0, Math.PI * 2);
    ctx.stroke();
    ctx.font = '600 11px system-ui';
    ctx.lineWidth = 3;
    ctx.strokeStyle = '#101620';
    ctx.strokeText(label, x + 8, y - 8);
    ctx.fillStyle = color;
    ctx.fillText(label, x + 8, y - 8);
  }

  // Show the selected interior opening's footprint on an authored wall.
  drawFootprint(ctx, pose, color, project) {
    if (!this.previewSize) return;
    const points = corners({...pose, ...this.previewSize}).map(project);
    ctx.strokeStyle = color;
    ctx.lineWidth = 1.3;
    ctx.setLineDash([4, 3]);
    for (let index = 0; index < points.length; index++) {
      line(ctx, points[index], points[(index + 1) % points.length]);
    }
    ctx.setLineDash([]);
  }

  // Use the same height range for both displayed and pickable geometry.
  visible(opening) {
    return opening.center[2] + opening.height / 2 >= this.band[0] &&
           opening.center[2] - opening.height / 2 <= this.band[1];
  }

  // Pick the nearest marker or rectangle; break overlaps with projected depth.
  pickOpening(point) {
    const view = this.view();
    let best = null;
    for (const opening of this.openings) {
      if (!this.visible(opening)) continue;
      const center = this.project(opening.center, view);
      const distance = Math.hypot(center[0] - point[0], center[1] - point[1]);
      const rect = corners(opening).map(corner => this.project(corner, view));
      const edge = Math.min(...rect.map((corner, index) => edgeDistance(point, corner, rect[(index + 1) % 4])));
      if (distance > 8 && edge > 4 && !contains(point, rect)) continue;
      if (!best || distance < best.distance || (distance === best.distance && center[2] > best.depth)) {
        best = {opening, distance, depth: center[2]};
      }
    }
    return best?.opening;
  }

  // Cast an orthographic ray into visible exterior architecture.
  pickWall(point) {
    if (!this.showContext) return null;
    const view = this.view();
    const origin = add(view.center, add(scale(view.right, (point[0] - view.width / 2) / view.pixelsPerUnit),
                                       scale(view.up, (view.height / 2 - point[1]) / view.pixelsPerUnit)));
    return pickGeometry(this.geometry, add(origin, scale(view.towardEye, view.depth)),
                        scale(view.towardEye, -1), z => z >= this.band[0] && z <= this.band[1]);
  }

  // Convert a pointer event to local viewport coordinates.
  pointer(event) {
    const bounds = this.canvas.getBoundingClientRect();
    return [event.clientX - bounds.left, event.clientY - bounds.top];
  }

  // Distinguish clicks from an orbit or pan gesture.
  startDrag(event) {
    if (event.button > 2) return;
    const start = this.pointer(event);
    this.drag = {start, last: start, moved: false, pan: event.shiftKey || event.button !== 0};
    this.canvas.setPointerCapture(event.pointerId);
  }

  // Orbit with left drag and pan with Shift, middle or right drag.
  movePointer(event) {
    const point = this.pointer(event);
    const drag = this.drag;
    if (!drag) {
      this.hover = this.wallMode ? null : this.pickOpening(point);
      this.schedule();
      return;
    }
    const dx = point[0] - drag.last[0], dy = point[1] - drag.last[1];
    drag.moved ||= Math.hypot(point[0] - drag.start[0], point[1] - drag.start[1]) > 4;
    if (!drag.moved) return;
    if (drag.pan) {
      const view = this.view();
      this.center = add(this.center, add(scale(view.right, -dx / view.pixelsPerUnit),
                                         scale(view.up, dy / view.pixelsPerUnit)));
    } else {
      this.yaw -= dx * 0.008;
      this.elevation = Math.max(-1.53, Math.min(1.57, this.elevation + dy * 0.008));
    }
    drag.last = point;
    this.schedule();
  }

  // Deliver a click to the editor only after a stationary left press.
  endDrag(event) {
    const drag = this.drag;
    this.drag = null;
    if (!drag || drag.moved || event.button !== 0) return;
    const point = this.pointer(event);
    this.onPick(this.wallMode ? this.pickWall(point) : this.pickOpening(point));
  }

  // Zoom around the current view center.
  zoom(event) {
    event.preventDefault();
    this.radius = Math.max(20, Math.min(50000, this.radius * Math.exp(event.deltaY * 0.0012)));
    this.schedule();
  }
}
