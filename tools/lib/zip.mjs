import zlib from 'node:zlib';

export function crc32(buffer) {
  let crc = 0xffffffff;
  for (const byte of buffer) {
    crc ^= byte;
    for (let bit = 0; bit < 8; ++bit)
      crc = (crc >>> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
  }
  return (crc ^ 0xffffffff) >>> 0;
}
function localHeader(filename, body, compressed, checksum) {
  const header = Buffer.alloc(30);
  header.writeUInt32LE(0x04034b50);
  header.writeUInt16LE(20, 4);
  header.writeUInt16LE(0x800, 6); // UTF-8 names.
  header.writeUInt16LE(8, 8);     // Deflate.
  header.writeUInt16LE(33, 12);   // Fixed DOS date keeps archives reproducible.
  header.writeUInt32LE(checksum, 14);
  header.writeUInt32LE(compressed.length, 18);
  header.writeUInt32LE(body.length, 22);
  header.writeUInt16LE(filename.length, 26);
  return header;
}
function centralHeader(filename, body, compressed, checksum, offset) {
  const header = Buffer.alloc(46);
  header.writeUInt32LE(0x02014b50);
  header.writeUInt16LE(20, 4);
  header.writeUInt16LE(20, 6);
  header.writeUInt16LE(0x800, 8);
  header.writeUInt16LE(8, 10);
  header.writeUInt16LE(33, 14);
  header.writeUInt32LE(checksum, 16);
  header.writeUInt32LE(compressed.length, 20);
  header.writeUInt32LE(body.length, 24);
  header.writeUInt16LE(filename.length, 28);
  header.writeUInt32LE(offset, 42);
  return header;
}
export function makeZip(entries) {
  const local = [], central = [];
  let offset = 0;
  for (const [name, body] of [...entries].sort(([ first ], [ second ]) => first.localeCompare(second))) {
    if (name.includes('..') || name.startsWith('/') || name.includes('\\'))
      throw Error('Unsafe ZIP path');
    const filename = Buffer.from(name, 'utf8');
    const compressed = zlib.deflateRawSync(body, {level : 9});
    const checksum = crc32(body);
    const header = localHeader(filename, body, compressed, checksum);
    local.push(header, filename, compressed);
    central.push(centralHeader(filename, body, compressed, checksum, offset), filename);
    offset += header.length + filename.length + compressed.length;
  }
  const directory = Buffer.concat(central);
  const end = Buffer.alloc(22);
  end.writeUInt32LE(0x06054b50);
  end.writeUInt16LE(entries.size, 8);
  end.writeUInt16LE(entries.size, 10);
  end.writeUInt32LE(directory.length, 12);
  end.writeUInt32LE(offset, 16);
  return Buffer.concat([...local, directory, end ]);
}
