import assert from 'node:assert/strict';
import { test } from 'node:test';

import { formatHexDump, parseU64, toHex } from '../src/memory.js';
import { CliError } from '../src/errors.js';

test('addresses and sizes accept decimal and hexadecimal', () => {
  assert.equal(parseU64('16', 'address'), 16n);
  assert.equal(parseU64('0x10', 'address'), 16n);
  assert.equal(parseU64('0Xffffffffffffffff', 'address'), 0xffffffffffffffffn);
  assert.equal(toHex(0x10000010n), '0x10000010');
  for (const bad of ['', '0x', '0x1g', '-1', '+1', '1.0', '100000000000000000000']) {
    assert.throws(() => parseU64(bad, 'address'), CliError, bad);
  }
});

test('hexdump shows offsets, bytes and printable ASCII', () => {
  assert.equal(formatHexDump(Buffer.from([0x41, 0x00, 0x7e, 0x1f])),
    '00000000  41 00 7e 1f                                      |A.~.|\n');
});
