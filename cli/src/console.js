import { once } from 'node:events';
import { request as httpRequest } from 'node:http';
import { Readable } from 'node:stream';
import { pipeline } from 'node:stream/promises';

import { CliError, ExitCode } from './errors.js';

/** The plugin listens on the same port: SERVER_DEFAULT_PORT in src/server.h. */
const DEFAULT_PORT = 8888;

/** How long a request may go without any network activity. */
const TIMEOUT_MS = Object.freeze({
  query: 5_000,
  transfer: 30_000,
  /** Longer than ACTION_DEADLINE_MS in src/actions.c, so that the plugin answers first. */
  action: 50_000,
  /** The console answers only once the whole folder is gone. */
  recursiveDelete: 300_000,
  /** The console sends frames all the time, even when nothing moves. */
  video: 10_000,
});

function requestUrl(address, path, parameters) {
  const host = /:\d+$/.test(address) ? address : `${address}:${DEFAULT_PORT}`;
  // The plugin decodes %20 but not the "+" that URLSearchParams writes for a space.
  const query = Object.entries(parameters)
    .map(([name, value]) => `${name}=${encodeURIComponent(value)}`)
    .join('&');
  return new URL(`http://${host}${path}${query && `?${query}`}`);
}

function connectionError(host, error, { connected, mayHaveActed }) {
  if (error instanceof CliError) return error;
  // A caller that aborts an optional request handles cancellation itself.
  if (error?.name === 'AbortError') return error;
  if (mayHaveActed) {
    return new CliError(
      'unknown_result',
      `Lost the connection to ${host} before its answer. The operation may have succeeded: check before trying again.`,
      ExitCode.incomplete,
    );
  }
  if (error.code === 'ETIMEDOUT') {
    return new CliError('timeout', `${host} did not answer in time. It may be busy with another command.`);
  }
  if (connected) {
    return new CliError('connection_lost', `Lost the connection to ${host}. The operation did not complete.`);
  }
  return new CliError(
    'console_unreachable',
    `Cannot reach ${host} (${error.code ?? error.message}). Check the address and that the kaihen-remote-devtools plugin is running.`,
  );
}

async function readAll(response) {
  const chunks = [];
  for await (const chunk of response) chunks.push(chunk);
  return Buffer.concat(chunks).toString('utf8');
}

async function errorFromResponse(host, response) {
  let error;
  try {
    ({ error } = JSON.parse(await readAll(response)));
  } catch {
    // Not JSON: something other than the plugin answered.
  }
  if (typeof error?.code !== 'string') {
    return new CliError('invalid_response', `${host} did not answer as kaihen-remote-devtools (HTTP ${response.statusCode}).`);
  }
  const incomplete = error.code === 'unknown_result' || error.code === 'input_interrupted' ||
    error.code === 'input_apply_failed' || error.code === 'input_cleanup_failed';
  return new CliError(error.code, String(error.message), incomplete ? ExitCode.incomplete : ExitCode.failure);
}

/**
 * Sends one request and passes the successful response to `read`. `body` is
 * { size, stream } or absent. A request with a method other than GET that was
 * sent in full but not answered has an unknown result, and is never repeated.
 */
async function send(address, { method, path, parameters = {}, body, timeout, signal }, read) {
  const url = requestUrl(address, path, parameters);
  const headers = { 'X-Kaihen-Remote-Devtools': '1', 'Content-Length': body?.size ?? 0 };
  // Lets the console refuse an upload before any of its content is sent.
  if (body) headers.Expect = '100-continue';
  const request = httpRequest(url, { method, headers, agent: false, signal });
  request.setTimeout(timeout, () => {
    request.destroy(Object.assign(new Error('timeout'), { code: 'ETIMEDOUT' }));
  });

  let connected = false;
  let answered = false;
  request.on('socket', (socket) => socket.once('connect', () => (connected = true)));
  // A failed body also destroys the request, whose "error" event reports it.
  const sendBody = () =>
    pipeline(body.stream, request).catch((error) => {
      if (!answered) request.destroy(error);
    });
  if (body) {
    request.once('continue', sendBody);
    request.flushHeaders();
  } else {
    request.end();
  }

  try {
    const [response] = await once(request, 'response');
    answered = true;
    if (response.statusCode !== 200) throw await errorFromResponse(url.host, response);
    return await read(response, url.host);
  } catch (error) {
    const mayHaveActed = method !== 'GET' && connected && request.writableFinished;
    throw connectionError(url.host, error, { connected, mayHaveActed });
  } finally {
    // Errors after this point, such as a late reset, no longer matter.
    request.on('error', () => {});
    request.destroy();
  }
}

async function readJson(response, host) {
  try {
    return JSON.parse(await readAll(response));
  } catch (error) {
    if (!(error instanceof SyntaxError)) throw error;
    throw new CliError('invalid_response', `${host} did not answer as kaihen-remote-devtools (HTTP 200).`);
  }
}

/** Passes the response bytes to `write`, and checks that none is missing. */
function readInto(write) {
  return async (response, host) => {
    const expected = Number(response.headers['content-length']);
    let received = 0;
    try {
      for await (const chunk of response) {
        await write(chunk);
        received += chunk.length;
      }
    } catch (error) {
      if (error instanceof CliError) throw error;
      throw new CliError('transfer_interrupted', `${host} stopped sending after ${received} bytes.`);
    }
    if (received !== expected) {
      throw new CliError('transfer_interrupted', `${host} sent ${received} bytes instead of ${expected}.`);
    }
    return { size: received };
  };
}

/** Reads the raw plugin snapshot; inventory.js describes and checks its shape. */
export function readConsoleInventory(address) {
  return send(address, { method: 'GET', path: '/api/v1/plugins', timeout: TIMEOUT_MS.query }, readJson);
}

/** `action` is start, stop, restart or kill. Returns { already, active, pid, ready }. */
export function runPluginAction(address, name, action) {
  return send(address, {
    method: 'POST',
    path: '/api/v1/plugins/action',
    parameters: { name, action },
    timeout: TIMEOUT_MS.action,
  }, readJson);
}

/** Sends `body` ({ size, stream }) to an SD card path. Returns { size, replaced }. */
export function uploadFile(address, sdPath, body, { overwrite }) {
  return send(address, {
    method: 'PUT',
    path: '/api/v1/files',
    parameters: { path: sdPath, ...(overwrite && { overwrite: 1 }) },
    body,
    timeout: TIMEOUT_MS.transfer,
  }, readJson);
}

/** Removes a file or an empty folder, or with `recursive` a folder and everything in it. */
export function deleteFile(address, sdPath, { recursive }) {
  return send(address, {
    method: 'DELETE',
    path: '/api/v1/files',
    parameters: { path: sdPath, ...(recursive && { recursive: 1 }) },
    timeout: recursive ? TIMEOUT_MS.recursiveDelete : TIMEOUT_MS.query,
  }, readJson);
}

/** Passes the file's bytes to `write` in order. Returns { size }. */
export function downloadFile(address, sdPath, write) {
  return send(address, {
    method: 'GET',
    path: '/api/v1/files',
    parameters: { path: sdPath },
    timeout: TIMEOUT_MS.transfer,
  }, readInto(write));
}

/** Reads the memory region of the running application that contains `address`. */
export function readMemoryInfo(address, addressHex) {
  return send(address, {
    method: 'GET',
    path: '/api/v1/memory/info',
    parameters: { address: addressHex },
    timeout: TIMEOUT_MS.query,
  }, readJson);
}

/** Passes exactly `size` bytes from the application's memory to `write`. */
export function readMemory(address, addressHex, size, write, { signal } = {}) {
  return send(address, {
    method: 'GET',
    path: '/api/v1/memory/read',
    parameters: { address: addressHex, size: String(size) },
    timeout: TIMEOUT_MS.transfer,
    signal,
  }, readInto(write));
}

/** Returns a small memory read as one Buffer. */
export async function readMemoryBytes(address, addressHex, size, options = {}) {
  const chunks = [];
  const result = await readMemory(address, addressHex, size, (chunk) => {
    chunks.push(chunk);
  }, options);
  if (result.size !== Number(size)) {
    throw new CliError('transfer_interrupted', `The console sent ${result.size} bytes instead of ${size}.`);
  }
  return Buffer.concat(chunks);
}

/** Reads one CPU-load sample for the cores that kaiHEN allows. */
export function readCpuSample(address) {
  return send(address, {
    method: 'GET',
    path: '/api/v1/cpu',
    timeout: TIMEOUT_MS.query,
  }, readJson);
}

/** Reads the FS heap region of the filesystem process that contains `address`. */
export function readFsHeapInfo(address, addressHex) {
  return send(address, {
    method: 'GET',
    path: '/api/v1/fs-heap/info',
    parameters: { address: addressHex },
    timeout: TIMEOUT_MS.query,
  }, readJson);
}

/** Passes exactly `size` bytes from the FS heap to `write`. */
export function readFsHeap(address, addressHex, size, write) {
  return send(address, {
    method: 'GET',
    path: '/api/v1/fs-heap/read',
    parameters: { address: addressHex, size: String(size) },
    timeout: TIMEOUT_MS.transfer,
  }, readInto(write));
}

/** Returns a small FS heap read as one Buffer. */
export async function readFsHeapBytes(address, addressHex, size) {
  const chunks = [];
  const result = await readFsHeap(address, addressHex, size, (chunk) => {
    chunks.push(chunk);
  });
  if (result.size !== Number(size)) {
    throw new CliError('transfer_interrupted', `The console sent ${result.size} bytes instead of ${size}.`);
  }
  return Buffer.concat(chunks);
}

/** Captures the screen and passes the JPEG's bytes to `write`. Returns { size }. */
export function captureScreen(address, write) {
  return send(address, {
    method: 'POST',
    path: '/api/v1/screenshot',
    timeout: TIMEOUT_MS.transfer,
  }, readInto(write));
}

/**
 * Records until stopVideo or an error. Calls `onStart` when the console begins, then
 * passes the bytes to `write`; video-stream.js reads their format. `mode` is 1080p30
 * or 720p60.
 */
export function recordVideo(address, mode, onStart, write) {
  return send(address, {
    method: 'POST',
    path: '/api/v1/video',
    parameters: { mode },
    timeout: TIMEOUT_MS.video,
  }, async (response) => {
    onStart();
    for await (const chunk of response) await write(chunk);
  });
}

/** Ends the video, whoever started it. Returns { stopped }, false if there was none. */
export function stopVideo(address) {
  return send(address, { method: 'POST', path: '/api/v1/video/stop', timeout: TIMEOUT_MS.query }, readJson);
}

/** Sends one compiled input sequence. `body` is a Buffer; the console plays it locally. */
export function sendInputSequence(address, body, totalMs) {
  return send(address, {
    method: 'POST',
    path: '/api/v1/input',
    body: { size: body.length, stream: Readable.from(body) },
    timeout: totalMs + 15_000,
  }, readJson);
}

/** Disconnects the persistent virtual controller, if one exists. */
export function disconnectInput(address) {
  return send(address, {
    method: 'POST',
    path: '/api/v1/input/disconnect',
    timeout: TIMEOUT_MS.query,
  }, readJson);
}
