import assert from 'node:assert/strict';
import zlib from 'node:zlib';
import {crc32} from '../../tools/lib/zip.mjs';

export function records(data, start = 0, end = data.length) {
  const result = [];
  for (let p = start; p < end;) {
    assert.ok(p + 24 <= end, 'Truncated record header');
    const type = data.toString('ascii', p, p + 4), size = data.readUInt32LE(p + 4);
    if (type === 'GRUP') {
      assert.ok(size >= 24 && p + size <= end);
      result.push({type, body : data.subarray(p + 24, p + size)});
      result.push(...records(data, p + 24, p + size));
      p += size;
    } else {
      assert.ok(p + 24 + size <= end);
      result.push({
        type,
        flags : data.readUInt32LE(p + 8),
        id : data.readUInt32LE(p + 12),
        body : data.subarray(p + 24, p + 24 + size)
      });
      p += 24 + size;
    }
  }
  return result;
}
export function subs(body) {
  const result = new Map();
  for (let p = 0; p < body.length;) {
    const type = body.toString('ascii', p, p + 4), size = body.readUInt16LE(p + 4);
    assert.ok(p + 6 + size <= body.length);
    result.set(type, body.subarray(p + 6, p + 6 + size));
    p += 6 + size;
  }
  return result;
}
export function unzip(data) {
  const entries = new Map();
  let p = 0;
  while (data.readUInt32LE(p) === 0x04034b50) {
    const length = data.readUInt16LE(p + 26), extra = data.readUInt16LE(p + 28),
          size = data.readUInt32LE(p + 18);
    const name = data.toString('utf8', p + 30, p + 30 + length);
    assert.ok(!name.includes('..') && !name.startsWith('/'));
    const start = p + 30 + length + extra, body = zlib.inflateRawSync(data.subarray(start, start + size));
    assert.equal(body.length, data.readUInt32LE(p + 22));
    assert.equal(crc32(body), data.readUInt32LE(p + 14));
    assert.ok(!entries.has(name));
    entries.set(name, body);
    p = start + size;
  }
  assert.equal(data.readUInt32LE(p), 0x02014b50);
  const end = data.length - 22;
  assert.equal(data.readUInt32LE(end), 0x06054b50);
  assert.equal(data.readUInt16LE(end + 10), entries.size);
  assert.equal(data.readUInt32LE(end + 16), p);
  return entries;
}
