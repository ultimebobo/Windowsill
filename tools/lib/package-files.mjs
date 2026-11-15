// Collect file contents and encode source distribution metadata.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';

// Return the SHA-256 digest used to identify a source input.
export const sha256 = body => crypto.createHash('sha256').update(body).digest('hex');
// Read a file under an explicit archive path.
export function addFile(entries, name, file) {
  entries.set(name, fs.readFileSync(file));
}
// Collect the regular files in a directory tree under an archive path prefix.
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
// Encode JSON metadata with readable indentation and a trailing newline.
export function jsonBuffer(value) {
  return Buffer.from(JSON.stringify(value, null, 2) + '\n');
}
