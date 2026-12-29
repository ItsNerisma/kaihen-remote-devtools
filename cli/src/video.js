import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { createReadStream } from 'node:fs';
import { mkdir, readFile, rm, stat } from 'node:fs/promises';
import { homedir } from 'node:os';
import { dirname, join } from 'node:path';
import { pipeline } from 'node:stream/promises';
import { setTimeout as sleep } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';

import { stopVideo } from './console.js';
import { CliError } from './errors.js';
import { DeltaDecoder, readFrames } from './video-stream.js';

/** What the recorder leaves in the recording's folder. */
export const SESSION_FILE = 'session.json';
export const STREAM_FILE = 'stream.vi2';
/** Written last: the recording is over. */
export const RESULT_FILE = 'result.json';

/** The names are those of the plugin's API, in src/video.c. */
const MODES = Object.freeze({
  '1080p30': { height: 1080, fps: 30 },
  '720p60': { height: 720, fps: 60 },
});

/** Longer than the recorder waits for a console that no longer answers. */
const RECORDER_EXIT_MS = 20_000;

/** One recording at a time, on disk because it can be large. */
function recordingFolder(env) {
  const root = env.XDG_STATE_HOME || join(env.HOME || homedir(), '.local', 'state');
  return join(root, 'kaihen-remote-devtools', 'video');
}

async function readJson(path) {
  try {
    return JSON.parse(await readFile(path, 'utf8'));
  } catch (error) {
    if (error.code === 'ENOENT') return null;
    throw new CliError('local_file_error', `Cannot read ${path}: ${error.message}`);
  }
}

async function checkFfmpeg(env) {
  const child = spawn('ffmpeg', ['-version'], { env, stdio: 'ignore', windowsHide: true });
  try {
    await once(child, 'close');
  } catch {
    throw new CliError('ffmpeg_missing',
      'Videos need FFmpeg. Install it, and check that "ffmpeg -version" works in this terminal.');
  }
}

/** Returns once the console sends the video. A recorder of its own keeps receiving it. */
export async function startRecording(env, address, mode) {
  await checkFfmpeg(env);
  const folder = recordingFolder(env);
  try {
    await mkdir(dirname(folder), { recursive: true });
    await mkdir(folder);
  } catch (error) {
    if (error.code === 'EEXIST') {
      throw new CliError('video_running', 'A video is already recording or not saved yet. Use "video stop" first.');
    }
    throw new CliError('local_file_error', `Cannot create ${folder} (${error.code}).`);
  }

  const program = fileURLToPath(new URL('./video-recorder.js', import.meta.url));
  const child = spawn(process.execPath, [program, folder, address, mode], {
    env, detached: true, windowsHide: true, stdio: ['ignore', 'ignore', 'ignore', 'ipc'],
  });
  const answer = await new Promise((resolve) => {
    child.once('message', resolve);
    child.once('error', (error) => resolve({ error: { message: error.message } }));
    child.once('exit', () => resolve({ error: { message: 'the recorder stopped' } }));
  });
  if (!answer.started) {
    await rm(folder, { recursive: true, force: true });
    const { code = 'local_error', message, exitCode } = answer.error ?? { message: 'no video received' };
    throw new CliError(code, message, exitCode);
  }
  child.disconnect();
  child.unref();
}

function isAlive(pid) {
  try {
    process.kill(pid, 0);
    return true;
  } catch (error) {
    return error.code === 'EPERM';
  }
}

export async function findRecording(env) {
  const folder = recordingFolder(env);
  const session = await readJson(join(folder, SESSION_FILE));
  if (session === null) {
    // Left by a "video start" that was interrupted before it recorded anything.
    await rm(folder, { recursive: true, force: true });
    throw new CliError('no_video', 'No video is being recorded. Use "video start" first.');
  }
  return { folder, ...session, ...MODES[session.mode] };
}

/** Returns once nothing writes to the recording any more. */
export async function endRecording({ folder, pid, address }) {
  const isOver = async () => (await readJson(join(folder, RESULT_FILE))) !== null || !isAlive(pid);
  if (await isOver()) return;
  try {
    await stopVideo(address);
  } catch (error) {
    // The recorder gives up by itself when the console no longer sends anything.
    if (!(error instanceof CliError)) throw error;
  }
  const deadline = Date.now() + RECORDER_EXIT_MS;
  while (!(await isOver())) {
    if (Date.now() > deadline) {
      throw new CliError('timeout', 'The console is still sending the video. Try "video stop" again.');
    }
    await sleep(100);
  }
}

/** Writes the MP4. The recording stays in place, so a failure can be tried again. */
export async function encodeRecording(env, { folder, height, fps }, path) {
  const decoder = new DeltaDecoder(height);
  let received = 0;
  let written = 0;
  let complete = false;

  // Repeats a frame while the next ones are missing, to keep the real speed.
  async function* everyFrame() {
    const frames = readFrames(createReadStream(join(folder, STREAM_FILE), { highWaterMark: 1 << 20 }));
    let lastIndex;
    for (;;) {
      const { value, done } = await frames.next();
      if (done) {
        complete = value;
        return;
      }
      const { index, payload } = value;
      const previous = decoder.frame;
      const missing = previous ? index - lastIndex - 1 : 0;
      for (let i = 0; i < missing; i += 1, written += 1) yield previous;
      yield decoder.apply(payload);
      written += 1;
      received += 1;
      lastIndex = index;
    }
  }

  const child = spawn('ffmpeg', [
    '-nostdin', '-y', '-v', 'error', '-f', 'mjpeg', '-framerate', String(fps), '-i', 'pipe:0',
    '-an', '-c:v', 'libx264', '-preset', 'fast', '-crf', '17', '-pix_fmt', 'yuv420p',
    '-movflags', '+faststart', '-f', 'mp4', path,
  ], { env, windowsHide: true, stdio: ['pipe', 'ignore', 'pipe'] });
  let problem = '';
  child.stderr.setEncoding('utf8').on('data', (text) => (problem = (problem + text).slice(-500)));
  const [closed, piped] = await Promise.allSettled([once(child, 'close'), pipeline(everyFrame(), child.stdin)]);

  if (piped.reason instanceof CliError) throw piped.reason;
  if (received === 0 && piped.status === 'fulfilled') {
    await discardRecording({ folder });
    throw new CliError('no_video', 'The recording stopped before its first frame, so there is nothing to save.');
  }
  if (closed.status === 'rejected' || closed.value[0] !== 0 || piped.status === 'rejected') {
    const reason = problem.trim().split('\n').at(-1) || closed.reason?.message || piped.reason?.message;
    throw new CliError('ffmpeg_failed',
      `FFmpeg could not create the video${reason ? ` (${reason})` : ''}. The recording is kept: try "video stop" again.`);
  }
  const { size } = await stat(path);
  return { size, seconds: written / fps, frames: received, missed: written - received, complete };
}

export async function discardRecording({ folder }) {
  await rm(folder, { recursive: true, force: true });
}
