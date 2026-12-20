// Inspect generated ZIP files and verify their entry boundaries and checksums.
import assert from 'node:assert/strict';
import zlib from 'node:zlib';
import {crc32} from '../../tools/lib/zip.mjs';

// Decode entries and check that the central directory matches the local file headers.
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
