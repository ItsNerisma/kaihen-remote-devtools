import { spawn } from 'node:child_process';
import { access, mkdir, readFile, rm, writeFile } from 'node:fs/promises';
import { homedir } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

import { CliError } from './errors.js';

export const SESSION_FILE = 'session.json';
export const SAMPLES_FILE = 'samples.jsonl';
export const RESULT_FILE = 'result.json';
export const STOP_FILE = 'stop';

/** One watch at a time, kept on disk while it records. */
function watchFolder(env) {
  const root = env.XDG_STATE_HOME || join(env.HOME || homedir(), '.local', 'state');
  return join(root, 'kaihen-remote-devtools', 'memory-watch');
}

async function readJson(path) {
  try {
    return JSON.parse(await readFile(path, 'utf8'));
  } catch (error) {
    if (error.code === 'ENOENT') return null;
    throw new CliError('local_file_error', `Cannot read ${path}: ${error.message}`);
  }
}

function isAlive(pid) {
  try {
    process.kill(pid, 0);
    return true;
  } catch (error) {
    return error.code === 'EPERM';
  }
}

function recorderError(failure) {
  if (failure instanceof CliError) return { code: failure.code, message: failure.message, exitCode: failure.exitCode };
  return {
    code: 'local_file_error',
    message: `Cannot record memory (${failure?.code ?? failure?.message ?? 'unknown error'}).`,
  };
}

export async function startMemoryWatch(env, address, addressHex, size, intervalMs) {
  const folder = watchFolder(env);
  try {
    await mkdir(dirname(folder), { recursive: true });
    await mkdir(folder);
  } catch (error) {
    if (error.code === 'EEXIST') {
      throw new CliError('memory_watch_running',
        'A memory watch is already running or not saved yet. Use "memory watch stop" first.');
    }
    throw new CliError('local_file_error', `Cannot create ${folder} (${error.code}).`);
  }

  const program = fileURLToPath(new URL('./memory-watch-recorder.js', import.meta.url));
  const child = spawn(process.execPath, [
    program, folder, address, addressHex, String(size), String(intervalMs),
  ], {
    env, detached: true, windowsHide: true, stdio: ['ignore', 'ignore', 'ignore', 'ipc'],
  });
  const answer = await new Promise((resolve) => {
    child.once('message', resolve);
    child.once('error', (error) => resolve({ error: { code: 'local_error', message: error.message } }));
    child.once('exit', () => resolve({ error: { code: 'local_error', message: 'the recorder stopped' } }));
  });
  if (!answer.started) {
    await rm(folder, { recursive: true, force: true });
    const error = answer.error ?? { message: 'no memory sample received' };
    throw new CliError(error.code ?? 'local_error', error.message, error.exitCode);
  }
  child.disconnect();
  child.unref();
  return { address: addressHex, size, intervalMs };
}

export async function findMemoryWatch(env) {
  const folder = watchFolder(env);
  const session = await readJson(join(folder, SESSION_FILE));
  if (session === null) {
    await rm(folder, { recursive: true, force: true });
    throw new CliError('no_memory_watch', 'No memory watch is running. Use "memory watch start" first.');
  }
  return { folder, ...session };
}

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

function summarizeSamples(text) {
  const lines = text.split('\n').filter((line) => line.length > 0);
  if (lines.length === 0) return { samples: 0, changed: 0, changes: [] };
  let first;
  let last;
  for (const line of lines) {
    let sample;
    try {
      sample = JSON.parse(line);
    } catch {
      throw new CliError('local_file_error', 'The memory watch contains an invalid sample.');
    }
    if (typeof sample.hex !== 'string') {
      throw new CliError('local_file_error', 'The memory watch sample has no data.');
    }
    first ??= sample;
    last = sample;
  }
  const before = Buffer.from(first.hex, 'hex');
  const after = Buffer.from(last.hex, 'hex');
  if (before.length !== after.length) {
    throw new CliError('local_file_error', 'The memory watch samples have different sizes.');
  }
  const changes = [];
  let changed = 0;
  for (let offset = 0; offset < before.length; offset++) {
    if (before[offset] === after[offset]) continue;
    changed++;
    if (changes.length < 16) {
      changes.push({
        offset: `0x${offset.toString(16)}`,
        from: `0x${before[offset].toString(16).padStart(2, '0')}`,
        to: `0x${after[offset].toString(16).padStart(2, '0')}`,
      });
    }
  }
  return { samples: lines.length, changed, changes };
}

export async function stopMemoryWatch(env) {
  const watch = await findMemoryWatch(env);
  await writeFile(join(watch.folder, STOP_FILE), '');
  const deadline = Date.now() + 5000;
  let result = null;
  while (Date.now() < deadline) {
    result = await readJson(join(watch.folder, RESULT_FILE));
    if (result !== null) break;
    if (!isAlive(watch.pid)) {
      result = {
        complete: false,
        error: { code: 'memory_watch_ended', message: 'The recorder stopped before it could finish.' },
      };
      break;
    }
    await sleep(50);
  }
  if (result === null) {
    throw new CliError('timeout', 'The memory watch did not stop in time. Try "memory watch stop" again.');
  }
  let text = '';
  try {
    text = await readFile(join(watch.folder, SAMPLES_FILE), 'utf8');
  } catch (error) {
    if (error.code !== 'ENOENT') {
      throw new CliError('local_file_error', `Cannot read the memory watch: ${error.message}`);
    }
  }
  return {
    ...watch,
    result,
    text,
    ...summarizeSamples(text),
  };
}

export async function discardMemoryWatch(watch) {
  await rm(watch.folder, { recursive: true, force: true });
}
