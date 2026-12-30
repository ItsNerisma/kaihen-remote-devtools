import { usageError } from './errors.js';

export const MEMORY_READ_MAX = 4n * 1024n * 1024n;
export const MEMORY_HEXDUMP_MAX = 256n;

/** Parses a decimal or 0x-prefixed 64-bit unsigned integer. */
export function parseU64(text, label) {
  if (typeof text !== 'string' || text.length === 0 || !/^(?:0[xX][0-9a-fA-F]+|[0-9]+)$/.test(text)) {
    throw usageError(`${label} must be an unsigned 64-bit integer, in decimal or with 0x.`);
  }
  const radix = /^0[xX]/.test(text) ? 16 : 10;
  const value = BigInt(radix === 16 ? `0x${text.slice(2)}` : text);
  if (value > 0xffffffffffffffffn) throw usageError(`${label} is larger than 64 bits.`);
  return value;
}

export function toHex(value) {
  return `0x${value.toString(16)}`;
}

export function parseInterval(text, defaultMs = 500) {
  if (text === undefined) return defaultMs;
  const value = parseU64(text, 'interval');
  if (value < 100n || value > 60000n) {
    throw usageError('interval must be between 100 and 60000 ms.');
  }
  return Number(value);
}

export function formatHexDump(bytes) {
  const lines = [];
  const printable = (byte) => (byte >= 0x20 && byte <= 0x7e ? String.fromCharCode(byte) : '.');
  for (let offset = 0; offset < bytes.length; offset += 16) {
    const row = bytes.subarray(offset, offset + 16);
    const hex = [...row].map((byte) => byte.toString(16).padStart(2, '0')).join(' ');
    const ascii = [...row].map(printable).join('');
    lines.push(`${offset.toString(16).padStart(8, '0')}  ${hex.padEnd(47)}  |${ascii}|`);
  }
  return `${lines.join('\n')}\n`;
}
