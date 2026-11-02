import fs from 'node:fs';
import zlib from 'node:zlib';
import {decodeLz4} from './lz4.mjs';

export class BsaArchive {
  constructor(filename) {
    this.handle = fs.openSync(filename, 'r');
    try {
      this.bytes = fs.fstatSync(this.handle).size;
      this.readDirectory();
    } catch (error) {
      this.close();
      throw error;
    }
  }
  close() {
    if (this.handle !== undefined) {
      fs.closeSync(this.handle);
      this.handle = undefined;
    }
  }
  read(position, bytes) {
    if (position < 0 || bytes < 0 || position + bytes > this.bytes)
      throw Error('Truncated archive');
    const result = Buffer.alloc(bytes);
    if (fs.readSync(this.handle, result, 0, bytes, position) !== bytes)
      throw Error('Truncated archive');
    return result;
  }
  readDirectory() {
    const header = this.read(0, 36);
    if (header.toString('ascii', 0, 4) !== 'BSA\0')
      throw Error('Not a BSA');
    this.version = header.readUInt32LE(4);
    this.flags = header.readUInt32LE(12);
    this.folderCount = header.readUInt32LE(16);
    this.fileCount = header.readUInt32LE(20);
    const directoryOffset = header.readUInt32LE(8), folderStride = this.version === 105 ? 24 : 16;
    let position = directoryOffset + this.folderCount * folderStride;
    this.entries = [];
    this.directories = [];
    for (let folder = 0; folder < this.folderCount; ++folder) {
      const length = this.read(position++, 1)[0];
      const directory = this.read(position, length).toString('utf8').replace(/\0/g, '');
      position += length;
      this.directories.push(directory);
      const count = this.read(directoryOffset + folder * folderStride + 8, 4).readUInt32LE();
      for (let file = 0; file < count; ++file) {
        const record = this.read(position, 16);
        position += 16;
        this.entries.push({directory, size : record.readUInt32LE(8), offset : record.readUInt32LE(12)});
      }
    }
    const names = this.read(position, header.readUInt32LE(28)).toString('utf8').split('\0');
    for (let index = 0; index < this.entries.length; ++index) {
      this.entries[index].basename = names[index];
      this.entries[index].name = this.entries[index].directory + '\\' + names[index];
    }
  }
  readEntry(entry) {
    let body = this.read(entry.offset, entry.size & 0x3fffffff);
    if (this.flags & 0x100)
      body = body.subarray(body[0] + 1);
    const compressed = Boolean(this.flags & 4) !== Boolean(entry.size & 0x40000000);
    if (!compressed)
      return body;
    const size = body.readUInt32LE();
    return this.version === 105 ? decodeLz4(body.subarray(4), size) : zlib.inflateSync(body.subarray(4));
  }
}
