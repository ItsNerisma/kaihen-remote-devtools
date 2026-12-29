// One request only. Assemble the clip after reception to keep PC encoding out of the timings.
import { createHash } from 'node:crypto';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { mkdir, writeFile } from 'node:fs/promises';
import { request } from 'node:http';
import { join } from 'node:path';
import { pipeline } from 'node:stream/promises';
import { resolveAddress } from '../cli/src/config.js';

import { DeltaDecoder } from './delta.mjs';

const args = process.argv.slice(2);
const diagnostic = args.includes('--diagnostic');
const height = diagnostic || args.includes('--1080p') ? 1080 : 720;
const fast = args.includes('--60fps');
if (fast && height !== 720) throw Error('60 fps is only available at 720p');
const delta = fast || args.includes('--delta') || height === 1080;
const decoder = delta ? new DeltaDecoder(height) : null;
let route = delta ? 'video-delta' : 'video';
if (fast) route = 'video-delta-60';
if (height === 1080) route = diagnostic ? 'video-diagnostic' : 'video-delta-1080';
const rawSize = 1920 * 1080 * 3 / 2;
const [directory, hostPort] = args.filter(arg => !['--delta', '--1080p', '--diagnostic', '--60fps'].includes(arg));
if (!directory) throw Error('Expected a new output directory and optionally host:port');
const host = hostPort ?? `${new URL(`http://${await resolveAddress(process.env)}`).hostname}:8890`;
await mkdir(directory);
const fps = fast ? 60 : delta ? 30 : 15;
const count = 10 * fps;
const start = performance.now();
const req = request(`http://${host}/api/v1/${route}`, {
  method: 'POST', agent: false, signal: AbortSignal.timeout(25000),
  headers: { 'X-Kaihen-Remote-Devtools': '1', 'Content-Length': '0' },
});
req.end();
const [res] = await once(req, 'response');
const chunks = [];
let received = 0;
for await (const chunk of res) {
  received += chunk.length;
  if (received > (count + 1) * 1024 * 1024 + (diagnostic ? rawSize : 0)) throw Error('Unexpected stream size');
  chunks.push(chunk);
}
const elapsedMs = Math.round(performance.now() - start);
const body = Buffer.concat(chunks);
if (res.statusCode !== 200) throw Error(`HTTP ${res.statusCode}: ${body.toString('utf8', 0, 256)}`);
const frames = [];
const metadata = [];
let pos = 0;
let jpegBytes = 0;
let reference;
while (body.indexOf('--vi2\r\n', pos) === pos) {
  const end = body.indexOf('\r\n\r\n', pos);
  if (end < 0 || end - pos > 160) throw Error('Invalid multipart header');
  const match = body.toString('ascii', pos, end).match(/^--vi2\r\nContent-Type: ([^\r]+)\r\nContent-Length: (\d+)\r\nX-Index: (\d+)\r\nX-Ready-Ms: (\d+)$/);
  if (!match) throw Error('Unexpected frame header');
  const [size, index, readyMs] = match.slice(2).map(Number);
  pos = end + 4;
  const payload = body.subarray(pos, pos + size);
  if (payload.length !== size || body.toString('ascii', pos + size, pos + size + 2) !== '\r\n') {
    throw Error(`Truncated frame ${index}`);
  }
  pos += size + 2;
  if (diagnostic && match[1] === 'application/x-nv12') {
    const last = metadata.at(-1);
    if (size !== rawSize || index !== last?.index || readyMs !== last.readyMs) {
      throw Error('Raw reference does not match the final video frame');
    }
    reference = payload;
    break;
  }
  if (match[1] !== (delta ? 'application/x-vi2-delta' : 'image/jpeg')) throw Error('Unexpected frame type');
  if (index >= count || index <= (metadata.at(-1)?.index ?? -1)) throw Error('Invalid frame index');
  const { jpeg, changed } = decoder ? decoder.apply(payload) : { jpeg: payload };
  if (jpeg.length < 4 || jpeg.readUInt16BE() !== 0xffd8 || jpeg.readUInt16BE(jpeg.length - 2) !== 0xffd9) {
    throw Error(`Invalid JPEG at frame ${index}`);
  }
  jpegBytes += jpeg.length;
  frames[index] = jpeg;
  metadata.push({ index, readyMs, size, changed, hash: createHash('sha256').update(jpeg).digest('hex') });
}
const complete = body.toString('ascii', pos) === '--vi2--\r\n' && (!diagnostic || !!reference);
const summary = { complete, height, fps, delta, received, jpegBytes, elapsedMs, frames: metadata.length,
  referenceIndex: reference ? metadata.at(-1).index : undefined,
  unchanged: delta ? metadata.filter(f => f.changed === 0).length : undefined,
  changedTiles: delta ? metadata.reduce((sum, f) => sum + f.changed, 0) : undefined,
  distinct: new Set(metadata.map(f => f.hash)).size, missed: count - metadata.length,
  firstMs: metadata[0]?.readyMs, lastMs: metadata.at(-1)?.readyMs,
  maxGapMs: Math.max(0, ...metadata.slice(1).map((f, i) => f.readyMs - metadata[i].readyMs)) };
console.log(summary);
await writeFile(join(directory, 'frames.json'), JSON.stringify({ summary, metadata }, null, 2));
if (!complete || !metadata.length) throw Error('Missing end marker or no frames; no complete clip');

if (reference) {
  await writeFile(join(directory, 'source.nv12'), reference);
  await writeFile(join(directory, 'reconstructed.jpg'), frames[summary.referenceIndex]);
}

// Keep the wall-clock duration: hold the preceding frame across missed deadlines.
function* timeline() {
  let current = frames[metadata[0].index];
  for (let i = 0; i < count; i++) {
    current = frames[i] ?? current;
    yield current;
  }
}
const encoder = spawn('ffmpeg', ['-nostdin', '-n', '-v', 'error', '-xerror', '-f', 'mjpeg',
  '-framerate', String(fps), '-i', 'pipe:0', '-an', '-c:v', 'libx264', '-preset', 'fast',
  '-crf', '17', '-pix_fmt', 'yuv420p', '-movflags', '+faststart', join(directory, 'home.mp4')],
  { stdio: ['pipe', 'ignore', 'inherit'] });
const [[code]] = await Promise.all([once(encoder, 'close'), pipeline(timeline(), encoder.stdin)]);
if (code !== 0) throw Error(`FFmpeg failed (${code})`);

if (reference) {
  // Decode in display order so B-frames and missed deadlines cannot shift the comparison.
  const extract = spawn('ffmpeg', ['-nostdin', '-n', '-v', 'error', '-xerror', '-hwaccel', 'none',
    '-i', join(directory, 'home.mp4'), '-vf', `select=eq(n\\,${summary.referenceIndex})`,
    '-frames:v', '1', join(directory, 'decoded.png')], { stdio: 'inherit' });
  const [status] = await once(extract, 'close');
  if (status !== 0) throw Error(`Frame extraction failed (${status})`);
}
