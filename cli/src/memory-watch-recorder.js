// Runs in the background from "memory watch start" to "memory watch stop".
// It polls the console and appends one JSONL sample at a time to the PC.
import { access, appendFile, writeFile } from 'node:fs/promises';
import { performance } from 'node:perf_hooks';
import { join } from 'node:path';

import { readMemoryBytes } from './console.js';
import { CliError } from './errors.js';
import { RESULT_FILE, SAMPLES_FILE, SESSION_FILE, STOP_FILE } from './memory-watch.js';

const [folder, address, addressHex, sizeText, intervalText] = process.argv.slice(2);
const size = Number(sizeText);
const intervalMs = Number(intervalText);
const samplesPath = join(folder, SAMPLES_FILE);

function tell(message) {
  if (process.connected) process.send(message, () => {});
}

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

async function stopRequested() {
  try {
    await access(join(folder, STOP_FILE));
    return true;
  } catch {
    return false;
  }
}

async function waitUntil(deadline) {
  while (performance.now() < deadline) {
    if (await stopRequested()) return false;
    await sleep(Math.max(1, Math.min(50, deadline - performance.now())));
  }
  return !(await stopRequested());
}

function sampleLine(tMs, bytes) {
  return `${JSON.stringify({ t_ms: tMs, address: addressHex, size, hex: bytes.toString('hex') })}\n`;
}

let samples = 0;
let result = { complete: true, samples: 0, error: null };
try {
  await writeFile(join(folder, SESSION_FILE), JSON.stringify({
    pid: process.pid,
    address,
    addressHex,
    size,
    intervalMs,
    startedAt: Date.now(),
  }));
  const startedAt = performance.now();
  let nextAt = 0;
  let first = true;
  for (;;) {
    if (!first && await stopRequested()) break;
    const controller = new AbortController();
    const stopPoller = setInterval(async () => {
      if (await stopRequested()) controller.abort();
    }, 50);
    let bytes;
    try {
      bytes = await readMemoryBytes(address, addressHex, size, { signal: controller.signal });
    } catch (failure) {
      if (controller.signal.aborted) break;
      throw failure;
    } finally {
      clearInterval(stopPoller);
    }
    const elapsed = Math.round(performance.now() - startedAt);
    await appendFile(samplesPath, sampleLine(elapsed, bytes));
    samples++;
    if (first) {
      first = false;
      tell({ started: true });
      nextAt = elapsed + intervalMs;
    } else {
      nextAt = elapsed + intervalMs;
    }
    if (!(await waitUntil(startedAt + nextAt))) break;
  }
} catch (failure) {
  const error = failure instanceof CliError
    ? { code: failure.code, message: failure.message, exitCode: failure.exitCode }
    : { code: 'local_file_error', message: `Cannot record memory (${failure?.code ?? failure?.message}).` };
  result = { complete: false, samples, error };
}
await writeFile(join(folder, RESULT_FILE), JSON.stringify({ ...result, samples })).catch(() => {});
tell({ error: result.error });
if (process.connected) process.disconnect();
process.exitCode = result.complete ? 0 : 1;
