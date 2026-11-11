// Serve the offline aperture editor and its file operations on loopback.
import fs from 'node:fs';
import path from 'node:path';
import http from 'node:http';
import crypto from 'node:crypto';
import {execFile, spawn} from 'node:child_process';
import {promisify} from 'node:util';
import {fileURLToPath} from 'node:url';
import {isMain} from './lib/project.mjs';
import {EditorService} from './aperture-editor/service.mjs';

const staticRoot = fileURLToPath(new URL('./aperture-editor/', import.meta.url));
const files = new Map([
  [ '/', [ 'index.html', 'text/html' ] ], [ '/app.mjs', [ 'app.mjs', 'text/javascript' ] ],
  [ '/model.mjs', [ 'model.mjs', 'text/javascript' ] ], [ '/style.css', [ 'style.css', 'text/css' ] ]
]);
// Expose the local editor and serialize requests that use its shared state.
export function createEditorServer(service, {token = crypto.randomBytes(24).toString('hex')} = {}) {
  if (!/^[a-f0-9]{48}$/.test(token))
    throw Error('Invalid editor session token');
  let queue = Promise.resolve();
  const server = http.createServer(async (req, res) => {
    res.setHeader('Cache-Control', 'no-store');
    res.setHeader('X-Content-Type-Options', 'nosniff');
    res.setHeader(
        'Content-Security-Policy',
        'default-src \'self\'; script-src \'self\'; style-src \'self\'; img-src \'self\' data:; connect-src \'self\'; frame-ancestors \'none\'');
    const reject = (status, error) =>
        res.writeHead(status, {'Content-Type' : 'application/json'}).end(JSON.stringify({error}));
    try {
      const base = `http://127.0.0.1:${server.address().port}`;
      // Reject DNS rebinding, cross-origin writes and requests without this session's capability.
      if (req.headers.host !== new URL(base).host || (req.headers.origin && req.headers.origin !== base)) {
        reject(403, 'This editor only accepts requests from its own local address.');
        return;
      }
      const url = new URL(req.url, base);
      if (files.has(url.pathname) && req.method === 'GET') {
        const [filename, type] = files.get(url.pathname);
        res.setHeader('Content-Type', type);
        const content = fs.readFileSync(path.join(staticRoot, filename));
        // A new browser/tab can obtain its session capability from this same-origin
        // document. Host/origin checks, CSP and the browser's origin policy prevent
        // an unrelated site from reading or embedding it.
        res.end(filename === 'index.html'
                    ? content.toString('utf8').replace('__WINDOWSILL_EDITOR_TOKEN__', token)
                    : content);
        return;
      }
      if (req.headers['x-editor-token'] !== token) {
        reject(403, 'Editor session is missing or expired. Reload the editor page to reconnect.');
        return;
      }
      if (req.method !== 'POST') {
        reject(405, 'Editor API requests must use POST.');
        return;
      }
      let body = '', bytes = 0;
      for await (const chunk of req) {
        bytes += chunk.length;
        if (bytes > 160 * 1024 * 1024)
          throw Error('Request too large');
        body += chunk.toString();
      }
      const data = JSON.parse(body || '{}');
      const abort = new AbortController();
      res.on('close', () => abort.abort());
      // Skip previews canceled while waiting for the previous request.
      const action = async () => {
        if (abort.signal.aborted)
          return null;
        switch (url.pathname) {
        case '/api/state':
          return service.state();
        case '/api/scan':
          return service.scan(data.sources);
        case '/api/texture':
          return service.texture(data.id, data.model, data.shape,
                                 {binary : req.headers.accept === 'application/octet-stream'});
        case '/api/auto': {
          const mask = await service.automatic(data.id, abort.signal);
          return {width : mask.width, height : mask.height, pixels : mask.pixels.toString('base64')};
        }
        case '/api/save':
          return service.save(data);
        case '/api/output':
          if (typeof data.path !== 'string' || !path.isAbsolute(data.path))
            throw Error('Choose an absolute mod output directory');
          service.output = path.resolve(data.path);
          return service.state();
        case '/api/browse': {
          const script =
              'Add-Type -AssemblyName System.Windows.Forms; $dialog = New-Object System.Windows.Forms.FolderBrowserDialog; $dialog.Description = "Choose a Skyrim Data folder or mod folder"; if ($dialog.ShowDialog() -eq "OK") { [Console]::Write($dialog.SelectedPath) }';
          const result =
              await promisify(execFile)('powershell.exe', [ '-NoProfile', '-STA', '-Command', script ],
                                        {windowsHide : true, timeout : 180000});
          return {path : result.stdout.trim()};
        }
        default:
          throw Error('Unknown editor action');
        }
      };
      const pending = queue.then(action);
      queue = pending.catch(() => {});
      const result = await pending;
      if (abort.signal.aborted)
        return;
      if (url.pathname === '/api/texture' && req.headers.accept === 'application/octet-stream') {
        const {rgba, ...metadata} = result;
        const json = Buffer.from(JSON.stringify(metadata));
        const header = Buffer.alloc(4);
        header.writeUInt32LE(json.length);
        // Raw pixels avoid expanding and decoding a large base64 JSON string.
        res.writeHead(200, {'Content-Type' : 'application/octet-stream'});
        res.write(header);
        res.write(json);
        res.end(rgba);
        return;
      }
      res.setHeader('Content-Type', 'application/json');
      res.end(JSON.stringify(result));
    } catch (error) {
      if (!res.destroyed)
        res.writeHead(400, {'Content-Type' : 'application/json'}).end(JSON.stringify({error : error.message}));
    }
  });
  return {server, token};
}
if (isMain(import.meta.url)) {
  const options = {sources : []};
  let open = true;
  for (let i = 2; i < process.argv.length; i++) {
    const arg = process.argv[i];
    if (arg === '--no-open')
      open = false;
    else if (arg === '--preview-on-open')
      options.previewOnOpen = true;
    else if ([ '--source', '--output', '--helper' ].includes(arg)) {
      const value = process.argv[++i];
      if (!value)
        throw Error(`Missing value for ${arg}`);
      if (arg === '--source')
        options.sources.push(value);
      else
        options[arg.slice(2)] = value;
    } else
      throw Error(
          'Usage: node tools/aperture-editor.mjs [--source <Data/mod>] [--output <mod directory>] [--helper <exe>] [--preview-on-open] [--no-open]');
  }
  if (!options.sources.length)
    delete options.sources;
  const service = new EditorService(options);
  const {server} = createEditorServer(service);
  server.listen(0, '127.0.0.1', () => {
    const url = `http://127.0.0.1:${server.address().port}/`;
    console.log(`Windowsill Aperture Editor: ${url}\nOutput mod: ${
        service.output}\nKeep this process running. Ctrl+C closes the editor service.`);
    if (open) {
      const child = spawn('explorer.exe', [ url ], {windowsHide : true, stdio : 'ignore'});
      child.on('error', () => console.log('Open the editor URL in your browser.'));
    }
  });
}
