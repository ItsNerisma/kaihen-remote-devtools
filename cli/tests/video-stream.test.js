import assert from 'node:assert/strict';
import { test } from 'node:test';

import { DeltaDecoder, readFrames } from '../src/video-stream.js';

const part = (index, text) => `--vi2\r\nContent-Length: ${text.length}\r\nX-Index: ${index}\r\n\r\n${text}\r\n`;

async function read(text, step) {
  async function* source() {
    for (let i = 0; i < text.length; i += step) yield Buffer.from(text.slice(i, i + step), 'latin1');
  }
  const frames = [];
  const reader = readFrames(source());
  for (;;) {
    const { value, done } = await reader.next();
    if (done) return { frames, complete: value };
    frames.push([value.index, value.payload.toString('latin1')]);
  }
}

test('frames are read whatever the size of the chunks', async () => {
  // The first content looks like a separator.
  const text = `${part(0, 'a\r\n\r\n--vi2--\r\n')}${part(4, 'bc')}--vi2--\r\n`;
  for (const step of [1, 7, 1000]) {
    assert.deepEqual(await read(text, step),
      { frames: [[0, 'a\r\n\r\n--vi2--\r\n'], [4, 'bc']], complete: true });
  }
});

test('a cut stream keeps its complete frames', async () => {
  const text = part(0, 'first') + part(1, 'second');
  for (const cut of [1, 5, 12, 40]) {
    assert.deepEqual(await read(text.slice(0, -cut), 9), { frames: [[0, 'first']], complete: false });
  }
  assert.deepEqual(await read(text, 9), { frames: [[0, 'first'], [1, 'second']], complete: false });
  assert.deepEqual(await read('', 9), { frames: [], complete: false });
});

test('an invalid stream is refused', async () => {
  await assert.rejects(read('HTTP/1.1 200 OK\r\n\r\n', 9), { code: 'invalid_video' });
  await assert.rejects(read('x'.repeat(300), 9), { code: 'invalid_video' });
  await assert.rejects(read(part(1, 'a') + part(1, 'b'), 9), { code: 'invalid_video' });
});

test('a frame replaces only the tiles that changed', () => {
  // One row of eight tiles, each ending with its JPEG marker.
  const tile = (index, value) => Buffer.from([index, 0, 3, 0, value, 0xff, index === 7 ? 0xd9 : 0xd0 + index]);
  const full = Buffer.concat([Buffer.from([2, 0, 0xff, 0xd8]), ...Array.from({ length: 8 }, (_, i) => tile(i, i))]);
  const decoder = new DeltaDecoder(16);
  assert.throws(() => decoder.apply(Buffer.from([0, 0])), { code: 'invalid_video' });
  const first = decoder.apply(full);
  assert.equal(first.length, 2 + 8 * 3);
  assert.equal(decoder.apply(Buffer.from([0, 0])), first);
  const second = decoder.apply(Buffer.concat([Buffer.from([0, 0]), tile(3, 99)]));
  const expected = Buffer.from(first);
  expected[2 + 3 * 3] = 99;
  assert.deepEqual(second, expected);
  for (const bad of [[], [0, 0, 1], [0, 0, 9, 0, 2, 0, 0xff, 0xd1], [0, 0, 1, 0, 9, 0, 1], [0, 0, 1, 0, 2, 0, 0xff, 0xd2]]) {
    assert.throws(() => decoder.apply(Buffer.from(bad)), { code: 'invalid_video' });
  }
});
