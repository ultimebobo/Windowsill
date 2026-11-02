import {release} from './project.mjs';

function subrecord(type, body) {
  const header = Buffer.alloc(6);
  header.write(type, 0, 4, 'ascii');
  header.writeUInt16LE(body.length, 4);
  return Buffer.concat([ header, body ]);
}
function terminatedString(value) {
  return Buffer.from(value + '\0', 'utf8');
}
function record(type, flags, id, body) {
  const header = Buffer.alloc(24);
  header.write(type, 0, 4, 'ascii');
  header.writeUInt32LE(body.length, 4);
  header.writeUInt32LE(flags, 8);
  header.writeUInt32LE(id, 12);
  header.writeUInt16LE(44, 20);
  return Buffer.concat([ header, body ]);
}
function pluginHeader() {
  const header = Buffer.alloc(12);
  header.writeFloatLE(1.7);
  header.writeUInt32LE(2, 4);
  header.writeUInt32LE(0x801, 8);
  return record('TES4', 0x200, 0, Buffer.concat([
    subrecord('HEDR', header),
    subrecord('CNAM', terminatedString('Windowsill contributors')),
    subrecord('SNAM',
              terminatedString(`Windowsill ${
                  release.version} experimental. Native exterior snapshot renderer; no cell overrides.`)),
    subrecord('MAST', terminatedString('Skyrim.esm')),
    subrecord('DATA', Buffer.alloc(8)),
  ]));
}
export function makeESP() {
  const version = Buffer.alloc(4);
  version.writeFloatLE(release.companionVersion);
  const global = record('GLOB', 0, 0x01000800, Buffer.concat([
    subrecord('EDID', terminatedString('Windowsill_Version')),
    subrecord('FNAM', Buffer.from('s')),
    subrecord('FLTV', version),
  ]));
  const group = Buffer.alloc(24);
  group.write('GRUP');
  group.writeUInt32LE(24 + global.length, 4);
  group.write('GLOB', 8); // Top-level group type 0.
  return Buffer.concat([ pluginHeader(), group, global ]);
}
