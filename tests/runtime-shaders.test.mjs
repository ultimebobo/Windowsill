// Reject runtime shader compilation and verify that shader build failures cannot leave usable headers.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {spawnSync} from 'node:child_process';
import {PEImage} from '../tools/lib/pe-image.mjs';

// Read named PE imports from the linked plugin rather than relying on source-code patterns.
function importedFunctions(filename) {
  const image = new PEImage(fs.readFileSync(filename));
  const directory = image.u32(image.optional + 120);
  const functions = [];
  for (let descriptor = image.fileOffset(directory); image.u32(descriptor + 12); descriptor += 20) {
    const lookup = image.u32(descriptor) || image.u32(descriptor + 16);
    for (let thunk = image.fileOffset(lookup); image.data.readBigUInt64LE(thunk); thunk += 8) {
      const address = image.data.readBigUInt64LE(thunk);
      if (address < 0x8000000000000000n)
        functions.push(image.stringAt(image.fileOffset(Number(address)) + 2));
    }
  }
  return functions;
}

const [plugin = fileURLToPath(new URL('../build/bin/Release/Windowsill.dll', import.meta.url)),
       compiler = fileURLToPath(new URL('../build/Release/WindowsillShaderCompiler.exe', import.meta.url))] =
    process.argv.slice(2);
const functions = importedFunctions(plugin);
assert.ok(functions.includes('D3DCreateBlob'), 'Expected the production bytecode-loading path');
assert.deepEqual(functions.filter(name => /^D3DCompile/.test(name)), [],
                 'The installed plugin must never compile shaders during interior entry');

const temporary = fs.mkdtempSync(path.join(os.tmpdir(), 'windowsill-shader-build-'));
try {
  const source = path.join(temporary, 'shader.hlsl');
  const header = path.join(temporary, 'shader.h');
  fs.writeFileSync(source, 'float4 Main() : SV_Target { return float4(1, 0, 0, 1); }');
  const args = [ source, header, 'test_bytecode', 'Main', 'ps_5_0' ];
  let result = spawnSync(compiler, args, {encoding : 'utf8'});
  assert.equal(result.status, 0, result.stderr);
  const first = fs.readFileSync(header, 'utf8');
  assert.match(first, /inline constexpr unsigned char Main\[\]/);
  fs.writeFileSync(source, 'float4 Main() : SV_Target { return float4(0, 1, 0, 1); }');
  result = spawnSync(compiler, args, {encoding : 'utf8'});
  assert.equal(result.status, 0, result.stderr);
  assert.notEqual(fs.readFileSync(header, 'utf8'), first, 'Changed HLSL must change embedded bytecode');
  fs.writeFileSync(source, 'invalid shader source');
  result = spawnSync(compiler, args, {encoding : 'utf8'});
  assert.notEqual(result.status, 0, 'Invalid HLSL must fail the build');
  assert.equal(fs.existsSync(header), false, 'Failed compilation left a stale or partial header');
} finally {
  fs.rmSync(temporary, {recursive : true, force : true});
}
console.log('PASS runtime bytecode imports, changed source, and compiler failure cleanup');
