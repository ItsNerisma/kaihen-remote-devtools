// Runs in the background from "video start" to "video stop", and writes what the console
// sends without decoding it. video.js starts it and reads its files.
import { open, writeFile } from 'node:fs/promises';
import { join } from 'node:path';

import { recordVideo } from './console.js';
import { CliError } from './errors.js';
import { RESULT_FILE, SESSION_FILE, STREAM_FILE } from './video.js';

const [folder, address, mode] = process.argv.slice(2);

function tell(message) {
  // The command may have been interrupted. The recording continues without it.
  if (process.connected) process.send(message, () => {});
}

let error = null;
try {
  const file = await open(join(folder, STREAM_FILE), 'wx');
  try {
    const session = { pid: process.pid, address, mode, startedAt: Date.now() };
    await writeFile(join(folder, SESSION_FILE), JSON.stringify(session));
    await recordVideo(address, mode, () => tell({ started: true }), (chunk) => file.writeFile(chunk));
  } finally {
    await file.close();
  }
} catch (failure) {
  const { code, message, exitCode } = failure instanceof CliError
    ? failure
    : new CliError('local_file_error', `Cannot record the video (${failure.code ?? failure.message}).`);
  error = { code, message, exitCode };
}
await writeFile(join(folder, RESULT_FILE), JSON.stringify({ error })).catch(() => {});
tell({ error });
if (process.connected) process.disconnect();
