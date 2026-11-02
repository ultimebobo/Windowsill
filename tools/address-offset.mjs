// Reads the installed Address Library; no game addresses are shipped in the mod.
import fs from 'node:fs';
import {isMain} from './lib/project.mjs';

class AddressReader {
  constructor(data) {
    this.data = data;
    this.position = 0;
  }
  read(bytes) {
    const position = this.position;
    if (position + bytes > this.data.length)
      throw Error('Truncated Address Library');
    this.position += bytes;
    if (bytes === 8)
      return Number(this.data.readBigUInt64LE(position));
    if (bytes === 4)
      return this.data.readUInt32LE(position);
    if (bytes === 2)
      return this.data.readUInt16LE(position);
    return this.data[position];
  }
  skip(bytes) {
    if (bytes < 0 || this.position + bytes > this.data.length)
      throw Error('Truncated Address Library');
    this.position += bytes;
  }
  unpack(mode, previous) {
    switch (mode) {
    case 0:
      return this.read(8);
    case 1:
      return previous + 1;
    case 2:
      return previous + this.read(1);
    case 3:
      return previous - this.read(1);
    case 4:
      return previous + this.read(2);
    case 5:
      return previous - this.read(2);
    case 6:
      return this.read(2);
    case 7:
      return this.read(4);
    default:
      throw Error('Bad mode');
    }
  }
}
function result(format, version, id, offset) {
  return {
    format,
    version,
    id,
    offset : '0x' + offset.toString(16),
    va : '0x' + (0x140000000 + offset).toString(16)
  };
}
function readFlatAddress(reader, format, version, wanted) {
  reader.skip(64);
  reader.read(4); // Pointer size.
  reader.read(4); // Data format.
  const count = reader.read(4);
  if (wanted >= count)
    throw Error('ID out of range');
  reader.skip(wanted * 4);
  return result(format, version, wanted, reader.read(4));
}
function readDeltaAddress(reader, format, version, wanted) {
  reader.skip(reader.read(4)); // Executable name.
  const pointerSize = reader.read(4);
  const count = reader.read(4);
  let id = 0, offset = 0;
  for (let index = 0; index < count; ++index) {
    const type = reader.read(1);
    id = reader.unpack(type & 15, id);
    const pointerScaled = Boolean(type & 128);
    offset = reader.unpack((type >> 4) & 7, pointerScaled ? offset / pointerSize : offset);
    if (pointerScaled)
      offset *= pointerSize;
    if (id === wanted)
      return result(format, version, id, offset);
  }
}
export function readAddressOffset(data, wanted) {
  if (!Number.isSafeInteger(wanted) || wanted < 0)
    throw Error('Expected a nonnegative address ID');
  const reader = new AddressReader(data);
  const format = reader.read(4);
  const version = [ reader.read(4), reader.read(4), reader.read(4), reader.read(4) ];
  return format === 5 ? readFlatAddress(reader, format, version, wanted)
                      : readDeltaAddress(reader, format, version, wanted);
}
function main(arguments_) {
  const [filename, wanted] = arguments_;
  if (!filename || wanted === undefined)
    throw Error('Usage: address-offset.mjs <Address Library> <ID>');
  const address = readAddressOffset(fs.readFileSync(filename), Number(wanted));
  if (address)
    console.log(JSON.stringify(address));
}
if (isMain(import.meta.url))
  main(process.argv.slice(2));
