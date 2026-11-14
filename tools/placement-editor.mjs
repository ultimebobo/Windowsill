// Serve the placement editor and local capture library over loopback.
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';
import {spawn} from 'node:child_process';
import {fileURLToPath} from 'node:url';
import {isMain, projectRoot} from './lib/project.mjs';

const staticRoot = fileURLToPath(new URL('./placement-editor/', import.meta.url));
const files = new Map([
  ['/', ['index.html', 'text/html']], ['/style.css', ['style.css', 'text/css']],
  ...['app', 'model', 'viewport', 'geometry'].map(name => [`/${name}.mjs`, [`${name}.mjs`, 'text/javascript']])
]);
const capturePattern = /^Windowsill-mapping-([0-9a-f]{8})\.json$/i;
const maxSceneBytes = 256 * 1024 * 1024;
const defaultCaptureDirectory = path.join(os.homedir(), 'Documents', 'My Games', 'Skyrim Special Edition', 'SKSE');
const defaultGeometryDirectory = path.join(projectRoot, 'build', 'placement-editor', 'geometry');
const sceneSides = ['interior', 'exterior'];
const knownScenes = new Map([
  ['00016A02', 'Temple of the Divines'],
  ['00016A04', 'Blue Palace'],
  ['00016A09', 'Erikur’s House'],
  ['00016A0C', 'Bards College'],
  ['00016A0E', 'The Winking Skeever']
]);

// List only mapping captures written in the configured directory.
async function listCaptures(directory, geometryDirectory) {
  const entries = await fs.promises.readdir(directory, {withFileTypes: true}).catch(error => {
    if (error.code === 'ENOENT') return [];
    throw error;
  });
  const captures = await Promise.all(entries.flatMap(entry => {
    const match = entry.isFile() && capturePattern.exec(entry.name);
    if (!match) return [];
    const cell = match[1].toUpperCase();
    return captureDetails(entry.name, cell, directory, geometryDirectory);
  }));
  return captures.sort((a, b) => b.modified - a.modified || a.file.localeCompare(b.file));
}

// Name a capture even when its geometry has changed since the export.
async function captureDetails(file, cell, directory, geometryDirectory) {
  const [capture, scene] = await Promise.all([
    fs.promises.stat(path.join(directory, file)),
    sceneDetails(geometryDirectory, cell, 'interior')
  ]);
  return {file, cell, modified: capture.mtimeMs, title: sceneTitle(cell, scene)};
}

// Describe a prepared scene without assuming it fits the capture being reviewed.
async function sceneDetails(directory, cell, side) {
  const folder = path.join(directory, cell);
  try {
    const info = await fs.promises.lstat(path.join(folder, `${side}.glb`));
    if (!info.isFile() || info.size > maxSceneBytes) return null;
    const manifest = JSON.parse(await fs.promises.readFile(path.join(folder, `${side}.json`), 'utf8'));
    if (typeof manifest.inputFingerprint !== 'string' || !/^[0-9a-f]{64}$/.test(manifest.inputFingerprint)) return null;
    const title = typeof manifest.title === 'string' ? manifest.title.trim() : '';
    return {side, inputFingerprint: manifest.inputFingerprint, title,
            editorId: typeof manifest.editorId === 'string' ? manifest.editorId : undefined};
  } catch {
    return null;
  }
}

// Prefer a readable scene title and fall back to the exported editor ID.
function sceneTitle(cell, interior) {
  const editorTitle = interior?.editorId?.replace(/([a-z])([A-Z])/g, '$1 $2');
  return interior?.title || knownScenes.get(cell) || editorTitle || cell;
}

// Find both sides by cell so a capture opened from disk can use the same library.
async function listScenes(directory, cell) {
  const [interior, exterior] = await Promise.all(sceneSides.map(side => sceneDetails(directory, cell, side)));
  return {title: sceneTitle(cell, interior), scenes: [interior, exterior].filter(Boolean)};
}

// Stream only known local files and cap the browser's maximum allocation.
async function sendFile(response, file, type, maxBytes) {
  const info = await fs.promises.lstat(file);
  if (!info.isFile() || info.size > maxBytes) throw Error('File is missing or too large.');
  response.writeHead(200, {'Content-Type': type, 'Content-Length': info.size});
  const body = fs.createReadStream(file);
  response.on('close', () => body.destroy());
  body.on('error', () => response.destroy());
  body.pipe(response);
}

// Create a read-only server restricted to its own local address.
export function createPlacementServer({
  captureDirectory = defaultCaptureDirectory, geometryDirectory = defaultGeometryDirectory
} = {}) {
  const server = http.createServer(async (request, response) => {
    response.setHeader('Cache-Control', 'no-store');
    response.setHeader('X-Content-Type-Options', 'nosniff');
    response.setHeader('Content-Security-Policy',
                       "default-src 'self'; script-src 'self'; style-src 'self'; object-src 'none'; frame-ancestors 'none'");
    // Restrict reads to the explicitly bound address, including requests made by websites.
    try {
      const base = `http://127.0.0.1:${server.address().port}`;
      const {pathname} = new URL(request.url, base);
      if (request.headers.host !== new URL(base).host ||
          (request.headers.origin && request.headers.origin !== base) ||
          (pathname.startsWith('/api/') && request.headers['sec-fetch-site'] === 'cross-site')) {
        response.writeHead(403).end('Use the local placement editor address.');
        return;
      }
      if (request.method !== 'GET') {
        response.writeHead(405).end('Only GET is supported.');
        return;
      }
      if (files.has(pathname)) {
        const [file, type] = files.get(pathname);
        await sendFile(response, path.join(staticRoot, file), type, 1024 * 1024);
      } else if (pathname === '/favicon.ico') {
        response.writeHead(204).end();
      } else if (pathname === '/api/captures') {
        const captures = await listCaptures(captureDirectory, geometryDirectory);
        response.writeHead(200, {'Content-Type': 'application/json'}).end(JSON.stringify(captures));
      } else if (pathname.startsWith('/api/captures/') &&
                 capturePattern.test(pathname.slice('/api/captures/'.length))) {
        const file = pathname.slice('/api/captures/'.length);
        await sendFile(response, path.join(captureDirectory, file), 'application/json', 16 * 1024 * 1024);
      } else {
        const cell = /^\/api\/geometry\/([0-9A-F]{8})$/.exec(pathname);
        if (cell) {
          const context = await listScenes(geometryDirectory, cell[1]);
          response.writeHead(200, {'Content-Type': 'application/json'}).end(JSON.stringify(context));
          return;
        }
        const scene = /^\/api\/geometry\/([0-9A-F]{8})\/(interior|exterior)\.glb$/.exec(pathname);
        if (!scene) {
          response.writeHead(404).end('File not found.');
          return;
        }
        await sendFile(response, path.join(geometryDirectory, scene[1], `${scene[2]}.glb`),
                       'model/gltf-binary', maxSceneBytes);
      }
    } catch (error) {
      response.writeHead(error.code === 'ENOENT' ? 404 : 400).end('Could not read the local capture or scene.');
    }
  });
  return server;
}

// Resolve launcher options and open the editor at a stable origin for autosaved work.
function launch(arguments_) {
  const options = {};
  let open = true, port = 58281;
  const names = {'--capture-dir': 'captureDirectory', '--geometry-dir': 'geometryDirectory'};
  for (let index = 0; index < arguments_.length; index++) {
    const argument = arguments_[index];
    if (argument === '--no-open') {
      open = false;
    } else if ((names[argument] || argument === '--port') && arguments_[index + 1]) {
      const value = arguments_[++index];
      if (argument === '--port') port = Number(value);
      else options[names[argument]] = path.resolve(value);
    } else {
      throw Error('Usage: node tools/placement-editor.mjs [--capture-dir <folder>] [--geometry-dir <folder>] [--port <port>] [--no-open]');
    }
  }
  if (!Number.isInteger(port) || port < 1 || port > 65535) throw Error('Choose a port from 1 to 65535.');
  const server = createPlacementServer(options);
  server.on('error', error => {
    console.error(error.code === 'EADDRINUSE' ? `Port ${port} is already in use.` : error.message);
    process.exitCode = 1;
  });
  server.listen(port, '127.0.0.1', () => {
    const url = `http://127.0.0.1:${port}/`;
    console.log(`Windowsill Placement Editor: ${url}`);
    if (!open) return;
    const child = spawn('explorer.exe', [url], {windowsHide: true, stdio: 'ignore'});
    child.on('error', () => console.log('Open the editor URL in your browser.'));
  });
}

if (isMain(import.meta.url)) launch(process.argv.slice(2));
