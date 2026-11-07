// Parse, serialize, and edit authored masks in the browser and local service.
export function assetPath(value) {
  const name = String(value).replaceAll('\\', '/').toLowerCase();
  if (!name.startsWith('textures/') || !name.endsWith('.dds') ||
      name.split('/').some(part => !part || part === '.' || part === '..') || /[\r\n\[\];]/.test(name))
    throw Error('Use a game-relative texture path: textures/.../name.dds');
  return name;
}
export function dimensions(width, height) {
  if (![width, height].every(n => Number.isInteger(n) && n > 0 && n <= 8192))
    throw Error('Mask dimensions must be integers between 1 and 8192');
}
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
export function sections(text) {
  const matches = [...text.matchAll(/^[ \t]*\[([^\]\r\n]+)\][ \t]*(?:;[^\r\n]*)?\r?$/gm) ];
  return matches.map((match, i) => ({
                       name : match[1].trim().replaceAll('\\', '/').toLowerCase(),
                       start : match.index,
                       end : matches[i + 1]?.index ?? text.length,
                       text : text.slice(match.index, matches[i + 1]?.index ?? text.length)
                     }));
}
export function scope(section) {
  const key = name =>
      (section.match(new RegExp(`^[ \\t]*${name}[ \\t]*=[ \\t]*([^;\\r\\n]*)`, 'm'))?.[1] ?? '').trim();
  return {
    model : key('Model').replaceAll('\\', '/').toLowerCase(),
    shape : key('Shape').replaceAll('\\', '/').toLowerCase()
  };
}
export function serializeMask({texture, width, height, rows, model = '', shape = ''}) {
  texture = assetPath(texture);
  decodeRows(rows, width, height);
  if ([ model, shape ].some(s => typeof s !== 'string' || /[\r\n;\[\]]/.test(s)))
    throw Error('Invalid scope');
  const lines = [ `[${texture}]`, `Size=${Math.min(1024, Math.max(16, width, height))}` ];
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
export function mergeMask(text, profile) {
  const block = serializeMask(profile);
  const same = sections(text).filter(
      s => s.name === assetPath(profile.texture) &&
           scope(s.text).model === (profile.model ?? '').replaceAll('\\', '/').toLowerCase() &&
           scope(s.text).shape === (profile.shape ?? '').replaceAll('\\', '/').toLowerCase());
  if (same.length) {
    const insert = same[0].start;
    for (const s of same.reverse())
      text = text.slice(0, s.start) + text.slice(s.end);
    return text.slice(0, insert) + block + '\n' + text.slice(insert);
  }
  // Specific scopes must precede general sections. A new general mask follows
  // any specific sections for this texture instead of hiding them.
  const insert =
      sections(text)
          .find(s => s.name === assetPath(profile.texture) && !scope(s.text).model && !scope(s.text).shape)
          ?.start ??
      text.length;
  return text.slice(0, insert).trimEnd() + '\n\n' + block + '\n' + text.slice(insert);
}
export function readMask(text, texture, width, height, model = '', shape = '') {
  const section =
      sections(text).find(s => s.name === assetPath(texture) &&
                               scope(s.text).model === model.trim().replaceAll('\\', '/').toLowerCase() &&
                               scope(s.text).shape === shape.trim().replaceAll('\\', '/').toLowerCase());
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

export function pasteBounds(width, height, origin, area) {
  return paintBounds(width, height, origin, {x : origin.x + area.width - 1, y : origin.y + area.height - 1});
}

export class MaskHistory {
  constructor(width, height, pixels = new Uint8Array(width * height)) {
    this.width = width;
    this.height = height;
    this.pixels = pixels;
    this.undoStack = [];
    this.redoStack = [];
    this.stroke = null;
  }
  begin() {
    this.stroke = new Map();
  }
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
  line(a, b, value, radius = 0) {
    const steps = Math.max(Math.abs(b.x - a.x), Math.abs(b.y - a.y));
    for (let i = 0; i <= steps; i++) {
      const t = steps ? i / steps : 0;
      this.paint(Math.round(a.x + (b.x - a.x) * t), Math.round(a.y + (b.y - a.y) * t), value, radius);
    }
  }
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
  trim() {
    let bytes =
        this.undoStack.reduce((sum, edit) => sum + edit.indices.byteLength + edit.values.byteLength, 0);
    while ((bytes > 64 * 1024 * 1024 || this.undoStack.length > 100) && this.undoStack.length > 1) {
      const edit = this.undoStack.shift();
      bytes -= edit.indices.byteLength + edit.values.byteLength;
    }
  }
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
  undo() {
    this.swap(this.undoStack, this.redoStack);
  }
  redo() {
    this.swap(this.redoStack, this.undoStack);
  }
  rectangle(a, b, value) {
    return this.writeArea(paintBounds(this.width, this.height, a, b), () => value);
  }
  copyArea({left, top, right, bottom}) {
    const width = right - left, height = bottom - top;
    const pixels = new Uint8Array(width * height);
    for (let y = 0; y < height; y++) {
      const source = (top + y) * this.width + left;
      pixels.set(this.pixels.subarray(source, source + width), y * width);
    }
    return {width, height, pixels};
  }
  pasteArea(origin, area) {
    const bounds = pasteBounds(this.width, this.height, origin, area);
    return this.writeArea(bounds, (x, y) => area.pixels[(y - origin.y) * area.width + x - origin.x]);
  }
  replace(mask) {
    if (mask.length !== this.pixels.length)
      throw Error('Incorrect mask length');
    return this.writeArea({left : 0, top : 0, right : this.width, bottom : this.height},
                          (x, y) => mask[y * this.width + x]);
  }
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
