// Parse, serialize, and edit authored masks in the browser and local service.
// Normalize a texture path for display and asset discovery.
export function assetPath(value) {
  const name = String(value).replaceAll('\\', '/').toLowerCase();
  if (!name.startsWith('textures/') || !name.endsWith('.dds') ||
      name.split('/').some(part => !part || part === '.' || part === '..') || /[\r\n\[\];]/.test(name))
    throw Error('Use a game-relative texture path: textures/.../name.dds');
  return name;
}
// Check the supported dimensions of an authored mask.
export function dimensions(width, height) {
  if (![width, height].every(n => Number.isInteger(n) && n > 0 && n <= 8192))
    throw Error('Mask dimensions must be integers between 1 and 8192');
}
// Encode painted pixels as horizontal runs.
export function encodeRows(mask, width, height) {
  dimensions(width, height);
  if (mask.length !== width * height)
    throw Error('Incorrect mask length');
  const rows = [];
  for (let y = 0; y < height; y++) {
    const runs = [];
    for (let x = 0; x < width;) {
      if (!mask[y * width + x]) {
        x++;
        continue;
      }
      const left = x++;
      while (x < width && mask[y * width + x])
        x++;
      runs.push(left, x);
    }
    if (runs.length)
      rows.push([ y, ...runs ]);
  }
  return rows;
}
// Validate and expand horizontal runs into a mask.
export function decodeRows(rows, width, height) {
  dimensions(width, height);
  if (!Array.isArray(rows) || rows.length > 32768)
    throw Error('Invalid mask rows');
  const mask = new Uint8Array(width * height);
  for (const row of rows) {
    if (!Array.isArray(row) || row.length < 3 || row.length % 2 !== 1 || !row.every(Number.isInteger) ||
        row[0] < 0 || row[0] >= height)
      throw Error('Invalid mask row');
    for (let i = 1; i < row.length; i += 2) {
      if (row[i] < 0 || row[i] >= row[i + 1] || row[i + 1] > width)
        throw Error('Invalid mask run');
      mask.fill(1, row[0] * width + row[i], row[0] * width + row[i + 1]);
    }
  }
  return mask;
}
// Locate each profile and retain its texture identity and source range.
export function sections(text) {
  const matches = [...text.matchAll(/^[ \t]*\[([^\]\r\n]+)\][ \t]*(?:;[^\r\n]*)?\r?$/gm) ];
  return matches.map((match, i) => {
    const end = matches[i + 1]?.index ?? text.length;
    const section = text.slice(match.index, end);
    const digest = section.match(/^[ \t]*DiffuseSHA256[ \t]*=[ \t]*([a-fA-F0-9]{64})[ \t]*(?:;[^\r\n]*)?\r?$/m);
    return {
      name : match[1].trim().replaceAll('\\', '/').toLowerCase(),
      start : match.index,
      end,
      text : section,
      diffuseSHA256 : digest?.[1].toLowerCase()
    };
  });
}
// Normalize scopes the same way as the runtime profile reader.
function scopeValue(value) {
  return value.trim().replaceAll('\\', '/').toLowerCase().replace(/^data\/(?=textures\/|meshes\/)/, '');
}

// Read the authored model and shape restrictions for one section.
export function scope(section) {
  const key = name =>
      (section.match(new RegExp(`^[ \\t]*${name}[ \\t]*=[ \\t]*([^;\\r\\n]*)`, 'm'))?.[1] ?? '').trim();
  return {
    model : scopeValue(key('Model')),
    shape : scopeValue(key('Shape'))
  };
}
// Serialize the mask and the exact diffuse DDS it was painted on.
export function serializeMask({texture, diffuseSHA256, diffuseBytes, width, height, rows, model = '', shape = ''}) {
  texture = assetPath(texture);
  if (typeof diffuseSHA256 !== 'string' || !/^[a-fA-F0-9]{64}$/.test(diffuseSHA256))
    throw Error('Invalid DiffuseSHA256');
  if (diffuseBytes !== undefined && (!Number.isInteger(diffuseBytes) || diffuseBytes <= 0 || diffuseBytes > 0xffffffff))
    throw Error('Invalid DiffuseBytes');
  decodeRows(rows, width, height);
  if ([ model, shape ].some(s => typeof s !== 'string' || /[\r\n;\[\]]/.test(s)))
    throw Error('Invalid scope');
  const lines = [ `[${texture}]`, `DiffuseSHA256=${diffuseSHA256.toLowerCase()}` ];
  if (diffuseBytes !== undefined)
    lines.push(`DiffuseBytes=${diffuseBytes}`);
  lines.push(`Size=${Math.min(1024, Math.max(16, width, height))}`);
  if (model)
    lines.push(`Model=${model}`);
  if (shape)
    lines.push(`Shape=${shape}`);
  lines.push(`MaskSize=${width},${height}`);
  // Split fragmented rows to stay below the runtime's 16 KiB line limit.
  for (const [y, ...runs] of rows)
    for (let i = 0; i < runs.length; i += 1000) {
      const pairs = [];
      for (let j = i; j < Math.min(i + 1000, runs.length); j += 2)
        pairs.push(`${runs[j]},${runs[j + 1]}`);
      lines.push(`MaskRow=${y} ${pairs.join(' ')}`);
    }
  return lines.join('\n') + '\n';
}
// Update only the matching DDS and scope, preserving all other texture variants.
export function mergeMask(text, profile) {
  const block = serializeMask(profile);
  const variants = sections(text).filter(section => section.diffuseSHA256 === profile.diffuseSHA256.toLowerCase());
  const same = variants.filter(section => matchesScope(section, profile.model ?? '', profile.shape ?? ''));
  if (same.length) {
    const insert = same[0].start;
    for (const s of same.reverse())
      text = text.slice(0, s.start) + text.slice(s.end);
    return text.slice(0, insert) + block + '\n' + text.slice(insert);
  }
  // Specific scopes must precede general sections. A new general mask follows
  // any specific sections for this texture instead of hiding them.
  const insert = variants.find(section => matchesScope(section, '', ''))?.start ?? text.length;
  return text.slice(0, insert).trimEnd() + '\n\n' + block + '\n' + text.slice(insert);
}

// Match the exact editor scope so editing a new scope leaves the general mask intact.
function matchesScope(section, model, shape) {
  const authored = scope(section.text);
  return authored.model === scopeValue(model) && authored.shape === scopeValue(shape);
}

// Locate the saved mask for the selected texture bytes and editor scope.
export function findProfile(text, diffuseSHA256, model = '', shape = '') {
  if (!diffuseSHA256)
    return undefined;
  return sections(text).find(section => section.diffuseSHA256 === diffuseSHA256 &&
                                      matchesScope(section, model, shape));
}

// Rasterize an authored section at the dimensions of the selected texture.
export function readMask(section, width, height) {
  if (!section)
    return new Uint8Array(width * height);
  const size = Number(section.text.match(/^[ \t]*Size[ \t]*=[ \t]*(\d+)/m)?.[1] ?? 1024);
  const maskSize = section.text.match(/^[ \t]*MaskSize[ \t]*=[ \t]*(\d+)[,\s]+(\d+)/m);
  const out = new Uint8Array(width * height);
  if (maskSize) {
    const w = Number(maskSize[1]), h = Number(maskSize[2]);
    const rows = [...section.text.matchAll(/^[ \t]*MaskRow[ \t]*=[ \t]*([^;\r\n]*)/gm) ].map(
        m => m[1].trim().split(/[\s,]+/).map(Number));
    const source = decodeRows(rows, w, h);
    for (let y = 0; y < height; y++)
      for (let x = 0; x < width; x++)
        out[y * width + x] = source[Math.floor((y + .5) * h / height) * w + Math.floor((x + .5) * w / width)];
  } else if (/^[ \t]*GlassOnly[ \t]*=[ \t]*1[ \t]*(?:;.*)?\r?$/m.test(section.text))
    out.fill(1);
  else {
    const polygons = [...section.text.matchAll(/^[ \t]*Polygon[ \t]*=[ \t]*([^;\r\n]*)/gm) ].map(m => {
      const values = m[1].trim().split(/[\s,]+/).map(Number), points = [];
      for (let i = 0; i < values.length; i += 2)
        points.push(values.slice(i, i + 2));
      return points;
    });
    for (const poly of polygons) {
      const left = Math.max(0, Math.floor(Math.min(...poly.map(p => p[0])) / size * width));
      const right = Math.min(width, Math.ceil(Math.max(...poly.map(p => p[0])) / size * width));
      const top = Math.max(0, Math.floor(Math.min(...poly.map(p => p[1])) / size * height));
      const bottom = Math.min(height, Math.ceil(Math.max(...poly.map(p => p[1])) / size * height));
      for (let y = top; y < bottom; y++)
        for (let x = left; x < right; x++) {
          const u = (x + .5) / width * size, v = (y + .5) / height * size;
          let inside = false;
          for (let i = 0, j = poly.length - 1; i < poly.length; j = i++) {
            const a = poly[i], b = poly[j];
            if ((a[1] > v) !== (b[1] > v) && u < (b[0] - a[0]) * (v - a[1]) / (b[1] - a[1]) + a[0])
              inside = !inside;
          }
          if (inside)
            out[y * width + x] = 1;
        }
    }
  }
  return out;
}
// Measure the overlap of authored and automatic coverage at different resolutions.
export function compareMasks(expected, width, height, actual, aw, ah) {
  let tp = 0, fp = 0, fn = 0;
  for (let y = 0; y < height; y++)
    for (let x = 0; x < width; x++) {
      const e = !!expected[y * width + x];
      const a = !!actual[Math.floor((y + .5) * ah / height) * aw + Math.floor((x + .5) * aw / width)];
      if (e && a)
        tp++;
      else if (a)
        fp++;
      else if (e)
        fn++;
    }
  return {
    iou : tp + fp + fn ? tp / (tp + fp + fn) : 1,
    precision : tp + fp ? tp / (tp + fp) : (fn ? 0 : 1),
    recall : tp + fn ? tp / (tp + fn) : 1,
    falseGlass : fp,
    missedGlass : fn
  };
}
// Both painting and the cursor preview use these exclusive pixel bounds.
export function paintBounds(width, height, start, end = start, radius = 0) {
  return {
    left : Math.max(0, Math.min(start.x, end.x) - radius),
    top : Math.max(0, Math.min(start.y, end.y) - radius),
    right : Math.min(width, Math.max(start.x, end.x) + radius + 1),
    bottom : Math.min(height, Math.max(start.y, end.y) + radius + 1),
  };
}

// Clip a pasted selection to the texture bounds.
export function pasteBounds(width, height, origin, area) {
  return paintBounds(width, height, origin, {x : origin.x + area.width - 1, y : origin.y + area.height - 1});
}

export class MaskHistory {
  // Initialize editable pixels and empty undo and redo histories.
  constructor(width, height, pixels = new Uint8Array(width * height)) {
    this.width = width;
    this.height = height;
    this.pixels = pixels;
    this.undoStack = [];
    this.redoStack = [];
    this.stroke = null;
  }
  // Begin recording a single brush stroke.
  begin() {
    this.stroke = new Map();
  }
  // Paint a clipped brush footprint and remember the original pixels.
  paint(x, y, value, radius = 0) {
    const bounds = paintBounds(this.width, this.height, {x, y}, {x, y}, radius);
    for (let py = bounds.top; py < bounds.bottom; py++)
      for (let px = bounds.left; px < bounds.right; px++) {
        const i = py * this.width + px;
        if (this.pixels[i] === value)
          continue;
        if (!this.stroke.has(i))
          this.stroke.set(i, this.pixels[i]);
        this.pixels[i] = value;
      }
  }
  // Interpolate brush stamps between consecutive pointer positions.
  line(a, b, value, radius = 0) {
    const steps = Math.max(Math.abs(b.x - a.x), Math.abs(b.y - a.y));
    for (let i = 0; i <= steps; i++) {
      const t = steps ? i / steps : 0;
      this.paint(Math.round(a.x + (b.x - a.x) * t), Math.round(a.y + (b.y - a.y) * t), value, radius);
    }
  }
  // Commit the completed stroke as a single undo action.
  end() {
    if (this.stroke?.size) {
      const indices = Uint32Array.from(this.stroke.keys());
      const values = Uint8Array.from(this.stroke.values());
      this.undoStack.push({indices, values});
      this.redoStack = [];
    }
    this.trim();
    this.stroke = null;
  }
  // Bound the retained undo history by byte size and action count.
  trim() {
    let bytes =
        this.undoStack.reduce((sum, edit) => sum + edit.indices.byteLength + edit.values.byteLength, 0);
    while ((bytes > 64 * 1024 * 1024 || this.undoStack.length > 100) && this.undoStack.length > 1) {
      const edit = this.undoStack.shift();
      bytes -= edit.indices.byteLength + edit.values.byteLength;
    }
  }
  // Restore an action and store its inverse in the opposite history.
  swap(from, to) {
    const edit = from.pop();
    if (!edit)
      return;
    const values = new Uint8Array(edit.indices.length);
    for (let p = 0; p < edit.indices.length; p++) {
      const i = edit.indices[p];
      values[p] = this.pixels[i];
      this.pixels[i] = edit.values[p];
    }
    to.push({indices : edit.indices, values});
  }
  // Restore the pixels before the last edit.
  undo() {
    this.swap(this.undoStack, this.redoStack);
  }
  // Restore the pixels after the last undone edit.
  redo() {
    this.swap(this.redoStack, this.undoStack);
  }
  // Fill a clipped rectangular selection in one undoable edit.
  rectangle(a, b, value) {
    return this.writeArea(paintBounds(this.width, this.height, a, b), () => value);
  }
  // Turn the clicked frame region into glass, stopping at four-connected mask boundaries.
  fill(x, y) {
    if (!Number.isInteger(x) || !Number.isInteger(y) || x < 0 || y < 0 || x >= this.width ||
        y >= this.height || this.pixels[y * this.width + x])
      return false;
    const pending = [y * this.width + x], runs = [];
    let count = 0;
    while (pending.length) {
      const seed = pending.pop();
      if (this.pixels[seed])
        continue;
      const rowStart = Math.floor(seed / this.width) * this.width;
      const rowEnd = rowStart + this.width;
      let left = seed, right = seed + 1;
      while (left > rowStart && !this.pixels[left - 1])
        left--;
      while (right < rowEnd && !this.pixels[right])
        right++;
      this.pixels.fill(1, left, right);
      runs.push(left, right);
      count += right - left;
      // Queue one seed per neighboring empty span; diagonal contour pixels stay connected.
      for (const offset of [-this.width, this.width]) {
        if (left + offset < 0 || right + offset > this.pixels.length)
          continue;
        let inSpan = false;
        for (let index = left + offset; index < right + offset; index++) {
          if (!this.pixels[index]) {
            if (!inSpan)
              pending.push(index);
            inSpan = true;
          } else
            inSpan = false;
        }
      }
    }
    // Retain compact pixel history instead of a per-pixel Map for atlas-sized fills.
    const indices = new Uint32Array(count), values = new Uint8Array(count);
    let change = 0;
    for (let run = 0; run < runs.length; run += 2)
      for (let index = runs[run]; index < runs[run + 1]; index++)
        indices[change++] = index;
    this.undoStack.push({indices, values});
    this.redoStack = [];
    this.trim();
    return true;
  }
  // Copy the pixels inside a selected rectangle.
  copyArea({left, top, right, bottom}) {
    const width = right - left, height = bottom - top;
    const pixels = new Uint8Array(width * height);
    for (let y = 0; y < height; y++) {
      const source = (top + y) * this.width + left;
      pixels.set(this.pixels.subarray(source, source + width), y * width);
    }
    return {width, height, pixels};
  }
  // Paste a selection at the requested origin, clipping at the edges.
  pasteArea(origin, area) {
    const bounds = pasteBounds(this.width, this.height, origin, area);
    return this.writeArea(bounds, (x, y) => area.pixels[(y - origin.y) * area.width + x - origin.x]);
  }
  // Apply a full replacement mask as one undoable edit.
  replace(mask) {
    if (mask.length !== this.pixels.length)
      throw Error('Incorrect mask length');
    return this.writeArea({left : 0, top : 0, right : this.width, bottom : this.height},
                          (x, y) => mask[y * this.width + x]);
  }
  // Write changed pixels in a bounded area and record their previous values.
  writeArea({left, top, right, bottom}, valueAt) {
    // Count changes first to allocate a compact undo record, even for a large paste.
    let count = 0;
    for (let y = top; y < bottom; y++) {
      for (let x = left; x < right; x++) {
        if (this.pixels[y * this.width + x] !== valueAt(x, y))
          count++;
      }
    }
    if (!count)
      return false;
    const indices = new Uint32Array(count), values = new Uint8Array(count);
    let change = 0;
    for (let y = top; y < bottom; y++) {
      for (let x = left; x < right; x++) {
        const index = y * this.width + x;
        const value = valueAt(x, y);
        if (this.pixels[index] !== value) {
          indices[change] = index;
          values[change++] = this.pixels[index];
          this.pixels[index] = value;
        }
      }
    }
    this.undoStack.push({indices, values});
    this.redoStack = [];
    this.trim();
    return true;
  }
}
