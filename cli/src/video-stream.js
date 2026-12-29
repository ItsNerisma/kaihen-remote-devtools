import { CliError } from './errors.js';

/** Eight per row of 16 pixels, as COLUMNS and TILE_HEIGHT in src/encode_jpeg.c. */
const TILES_PER_ROW = 8;
const TILE_HEIGHT = 16;
const MAX_HEAD_SIZE = 160;
const MAX_FRAME_SIZE = 4 * 1024 * 1024;

function invalid(detail) {
  return new CliError('invalid_video', `The console sent an invalid video: ${detail}.`);
}

/**
 * Rebuilds each JPEG from the tiles that changed. src/encode_jpeg.c describes the
 * format. Tiles are JPEG restart intervals, so joining them loses no quality.
 */
export class DeltaDecoder {
  #header;
  #tiles;
  /** The latest JPEG. */
  frame;

  constructor(height) {
    this.#tiles = Array(TILES_PER_ROW * Math.ceil(height / TILE_HEIGHT));
  }

  apply(payload) {
    const count = this.#tiles.length;
    if (payload.length < 2) throw invalid('empty frame');
    const headerSize = payload.readUInt16LE(0);
    let position = 2 + headerSize;
    if (headerSize > 0) {
      if (position > payload.length || payload.readUInt16BE(2) !== 0xffd8) throw invalid('bad JPEG header');
      this.#header = Buffer.from(payload.subarray(2, position));
    } else if (!this.frame) {
      throw invalid('missing first frame');
    }
    let last = -1;
    let changed = 0;
    while (position < payload.length) {
      if (payload.length - position < 4) throw invalid('bad tile');
      const index = payload.readUInt16LE(position);
      const size = payload.readUInt16LE(position + 2);
      position += 4;
      if (index <= last || index >= count || size < 2 || position + size > payload.length) {
        throw invalid('bad tile');
      }
      const marker = index === count - 1 ? 0xffd9 : 0xffd0 + (index % 8);
      if (payload.readUInt16BE(position + size - 2) !== marker) throw invalid('bad JPEG marker');
      // A copy: a tile that never changes would otherwise keep its whole frame in memory.
      this.#tiles[index] = Buffer.from(payload.subarray(position, position + size));
      position += size;
      last = index;
      changed += 1;
    }
    if (headerSize > 0 && changed !== count) throw invalid('incomplete first frame');
    if (changed > 0) this.frame = Buffer.concat([this.#header, ...this.#tiles]);
    return this.frame;
  }
}

/**
 * Yields { index, payload } for each complete frame in the bytes that src/video.c
 * sends. Returns true if the end marker follows the last frame, false if the stream
 * was cut.
 */
export async function* readFrames(source) {
  const input = source[Symbol.asyncIterator]();
  let buffer = Buffer.alloc(0);
  const fill = async (size) => {
    if (buffer.length >= size) return true;
    const chunks = [buffer];
    let length = buffer.length;
    while (length < size) {
      const { value, done } = await input.next();
      if (done) break;
      chunks.push(value);
      length += value.length;
    }
    buffer = Buffer.concat(chunks);
    return length >= size;
  };

  let last = -1;
  for (;;) {
    let end;
    while ((end = buffer.indexOf('\r\n\r\n')) < 0) {
      if (buffer.length > MAX_HEAD_SIZE) throw invalid('bad frame header');
      if (!(await fill(buffer.length + 1))) return buffer.equals(Buffer.from('--vi2--\r\n'));
    }
    const head = buffer.toString('latin1', 0, Math.min(end, MAX_HEAD_SIZE + 1));
    const match = head.match(/^--vi2\r\nContent-Length: (\d+)\r\nX-Index: (\d+)$/);
    if (!match) throw invalid('bad frame header');
    const [size, index] = match.slice(1).map(Number);
    if (size > MAX_FRAME_SIZE || index <= last) throw invalid('bad frame header');
    const start = end + 4;
    if (!(await fill(start + size + 2))) return false;
    yield { index, payload: buffer.subarray(start, start + size) };
    buffer = buffer.subarray(start + size + 2);
    last = index;
  }
}
