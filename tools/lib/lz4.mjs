function decodeBlock(input, start, end, output, written, dictionaryStart) {
  let position = start;
  const length = initial => {
    if (initial !== 15)
      return initial;
    let result = initial, extension;
    do {
      if (position >= end)
        throw Error('Truncated LZ4 length');
      extension = input[position++];
      result += extension;
    } while (extension === 255);
    return result;
  };
  while (position < end) {
    const token = input[position++];
    const literals = length(token >> 4);
    if (position + literals > end || written + literals > output.length)
      throw Error('Invalid LZ4 literal');
    input.copy(output, written, position, position + literals);
    position += literals;
    written += literals;
    if (position === end)
      break;
    if (position + 2 > end)
      throw Error('Truncated LZ4 match');
    const offset = input.readUInt16LE(position);
    position += 2;
    if (!offset || offset > written - dictionaryStart)
      throw Error('Invalid LZ4 offset');
    const matches = length(token & 15) + 4;
    if (written + matches > output.length)
      throw Error('Oversize LZ4 match');
    for (let index = 0; index < matches; ++index, ++written)
      output[written] = output[written - offset];
  }
  return written;
}
export function decodeLz4(input, size) {
  const output = Buffer.alloc(size);
  if (input.length < 4 || input.readUInt32LE() !== 0x184d2204) {
    const written = decodeBlock(input, 0, input.length, output, 0, 0);
    if (written !== size)
      throw Error('Bad LZ4 block size');
    return output;
  }
  if (input.length < 7)
    throw Error('Truncated LZ4 frame');
  const flags = input[4];
  let position = 6 + (flags & 8 ? 8 : 0) + (flags & 1 ? 4 : 0) + 1;
  let written = 0;
  while (position + 4 <= input.length) {
    const block = input.readUInt32LE(position);
    position += 4;
    if (!block)
      break;
    const end = position + (block & 0x7fffffff);
    if (end > input.length)
      throw Error('Truncated LZ4 block');
    if (block & 0x80000000) {
      if (written + end - position > size)
        throw Error('Oversize LZ4 block');
      input.copy(output, written, position, end);
      written += end - position;
    } else {
      written = decodeBlock(input, position, end, output, written, flags & 32 ? written : 0);
    }
    position = end + (flags & 16 ? 4 : 0);
    if (position > input.length)
      throw Error('Truncated LZ4 checksum');
  }
  if (written !== size)
    throw Error('Bad frame size');
  return output;
}
