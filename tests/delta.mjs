export class DeltaDecoder {
  header;
  scans;
  frame;

  constructor(height = 720) {
    // Eight JPEG restart intervals per MCU row, including the partial row at 1080p.
    this.scans = Array(8 * Math.ceil(height / 16));
  }

  apply(payload) {
    const tiles = this.scans.length;
    const headerSize = payload.readUInt16LE(0);
    let pos = 2 + headerSize;
    if (headerSize) {
      if (pos > payload.length || payload.readUInt16BE(2) !== 0xffd8) throw Error('Invalid JPEG header');
      this.header = payload.subarray(2, pos);
    } else if (!this.frame) {
      throw Error('Missing initial frame');
    }
    let last = -1;
    let changed = 0;
    while (pos < payload.length) {
      const index = payload.readUInt16LE(pos);
      const size = payload.readUInt16LE(pos + 2);
      pos += 4;
      if (index <= last || index >= tiles || size < 2 || pos + size > payload.length) {
        throw Error('Invalid delta tile');
      }
      const marker = index === tiles - 1 ? 0xffd9 : 0xffd0 + (index % 8);
      if (payload.readUInt16BE(pos + size - 2) !== marker) throw Error('Wrong JPEG restart marker');
      this.scans[index] = payload.subarray(pos, pos + size);
      pos += size;
      last = index;
      changed++;
    }
    if (headerSize && changed !== tiles) throw Error('Incomplete full frame');
    if (changed) this.frame = Buffer.concat([this.header, ...this.scans]);
    return { jpeg: this.frame, changed };
  }
}
