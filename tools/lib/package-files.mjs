import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';

export const sha256 = body => crypto.createHash('sha256').update(body).digest('hex');
export function addFile(entries, name, file) {
  entries.set(name, fs.readFileSync(file));
}
export function addTree(entries, directory, prefix, filter = () => true) {
  for (const item of fs.readdirSync(directory, {withFileTypes : true})) {
    if (!filter(item.name))
      continue;
    const file = path.join(directory, item.name);
    const name = prefix + '/' + item.name;
    if (item.isDirectory())
      addTree(entries, file, name, filter);
    else if (item.isFile())
      addFile(entries, name, file);
  }
}
export function fileManifest(entries) {
  return [...entries ].map(([ name, data ]) => ({name, bytes : data.length, sha256 : sha256(data)}));
}
export function jsonBuffer(value) {
  return Buffer.from(JSON.stringify(value, null, 2) + '\n');
}
