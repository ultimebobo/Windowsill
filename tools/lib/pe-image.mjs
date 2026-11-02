// PE parsing is kept separate from the SKSE metadata layout.
export class PEImage {
  constructor(data) {
    this.data = data;
    if (data.toString('ascii', 0, 2) !== 'MZ')
      throw Error('Not a PE image');
    this.pe = this.u32(0x3c);
    this.optional = this.pe + 24;
    if (this.u32(this.pe) !== 0x4550 || this.u16(this.optional) !== 0x20b)
      throw Error('Expected PE32+ image');
    this.sectionCount = this.u16(this.pe + 6);
    this.sections = this.optional + this.u16(this.pe + 20);
  }
  require(position, bytes) {
    if (position < 0 || position + bytes > this.data.length)
      throw Error('Truncated PE image');
  }
  u16(position) {
    this.require(position, 2);
    return this.data.readUInt16LE(position);
  }
  u32(position) {
    this.require(position, 4);
    return this.data.readUInt32LE(position);
  }
  fileOffset(rva) {
    if (rva < this.u32(this.optional + 60)) {
      this.require(rva, 1);
      return rva;
    }
    for (let index = 0; index < this.sectionCount; ++index) {
      const section = this.sections + index * 40;
      const address = this.u32(section + 12), size = this.u32(section + 16);
      if (rva >= address && rva - address < size)
        return this.u32(section + 20) + rva - address;
    }
    throw Error('RVA has no file data: ' + rva.toString(16));
  }
  stringAt(position) {
    this.require(position, 1);
    const end = this.data.indexOf(0, position);
    if (end < 0)
      throw Error('Unterminated PE string');
    return this.data.toString('utf8', position, end);
  }
  findExport(name) {
    const exports = this.fileOffset(this.u32(this.optional + 112));
    const count = this.u32(exports + 24);
    const names = this.fileOffset(this.u32(exports + 32));
    const ordinals = this.fileOffset(this.u32(exports + 36));
    const functions = this.fileOffset(this.u32(exports + 28));
    for (let index = 0; index < count; ++index) {
      if (this.stringAt(this.fileOffset(this.u32(names + index * 4))) !== name)
        continue;
      const ordinal = this.u16(ordinals + index * 2);
      return this.fileOffset(this.u32(functions + ordinal * 4));
    }
    throw Error(name + ' export is missing');
  }
}
