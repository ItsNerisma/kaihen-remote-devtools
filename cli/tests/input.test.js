import assert from 'node:assert/strict';
import { test } from 'node:test';

import { compileInput, encodeInput, INPUT_STATE_BYTES } from '../src/input.js';

const compile = (text, options = {}) => compileInput(text, { comments: false, ...options });
const bits = (text) => compile(text).states;
const expectUsage = (text, pattern) => {
  assert.throws(() => compile(text), (error) => {
    assert.equal(error.exitCode, 2);
    assert.match(error.message, pattern);
    return true;
  });
};

test('a button press uses the default duration', () => {
  assert.deepEqual(bits('A'), [{ buttons: 1, left: 0, right: 0, durationMs: 80 }]);
});

test('pressing two buttons apart inserts the default gap', () => {
  assert.deepEqual(bits('A B'), [
    { buttons: 1, left: 0, right: 0, durationMs: 80 },
    { buttons: 0, left: 0, right: 0, durationMs: 50 },
    { buttons: 2, left: 0, right: 0, durationMs: 80 },
  ]);
});

test('an explicit wait replaces the automatic gap', () => {
  const result = compile('A 500 B');
  assert.equal(result.totalMs, 660);
  assert.deepEqual(result.states, [
    { buttons: 1, left: 0, right: 0, durationMs: 80 },
    { buttons: 0, left: 0, right: 0, durationMs: 500 },
    { buttons: 2, left: 0, right: 0, durationMs: 80 },
  ]);
});

test('a duration applies to a combination, and names ignore case', () => {
  assert.deepEqual(bits('zl+a:500'), [
    { buttons: (1 << 6) | 1, left: 0, right: 0, durationMs: 500 },
  ]);
});

test('hold keeps an input while other actions run', () => {
  assert.deepEqual(bits('hold:ZL A A release:ZL'), [
    { buttons: (1 << 6) | 1, left: 0, right: 0, durationMs: 80 },
    { buttons: 1 << 6, left: 0, right: 0, durationMs: 50 },
    { buttons: (1 << 6) | 1, left: 0, right: 0, durationMs: 80 },
  ]);
});

test('stick directions combine with buttons and can be held', () => {
  assert.deepEqual(bits('LS_UP:1000'), [{ buttons: 0, left: 1, right: 0, durationMs: 1000 }]);
  assert.deepEqual(bits('RS_DOWN_LEFT:500'), [{ buttons: 0, left: 0, right: 6, durationMs: 500 }]);
  assert.deepEqual(bits('hold:LS_UP B release:LS_UP 500 A'), [
    { buttons: 2, left: 1, right: 0, durationMs: 80 },
    { buttons: 0, left: 0, right: 0, durationMs: 500 },
    { buttons: 1, left: 0, right: 0, durationMs: 80 },
  ]);
});

test('macro files support comments and line breaks', () => {
  const result = compileInput('# begin\n\nA # press A\n500\n\tB\n', { source: 'nav.txt' });
  assert.equal(result.totalMs, 660);
  assert.equal(result.states.length, 3);
});

test('macro syntax errors name the file and line', () => {
  assert.throws(
    () => compileInput('# begin\nA\nUNKNOWN\n', { source: 'nav.txt' }),
    /nav\.txt:3: Unknown input "UNKNOWN"\./,
  );
});

test('invalid combinations and stays are rejected before sending', () => {
  expectUsage('UNKNOWN', /Unknown input/);
  expectUsage('A:', /Invalid duration/);
  expectUsage('A:0', /between 1 and 60000/);
  expectUsage('A:1.5', /Invalid duration/);
  expectUsage('A+', /Invalid combination/);
  expectUsage('A+A', /appears more than once/);
  expectUsage('LEFT+RIGHT', /Cannot combine LEFT and RIGHT/);
  expectUsage('LS_UP+LS_RIGHT', /two directions for the left stick/);
  expectUsage('release:ZL', /not held/);
  expectUsage('hold:ZL hold:ZL', /already held/);
  expectUsage('hold:ZL ZL', /it is held/);
  expectUsage('hold:ZL', /no timed actions/);
});

test('the limits are checked on the compiled sequence', () => {
  expectUsage('60001', /between 1 and 60000/);
  expectUsage(`${'A '.repeat(1025)}`, /between 1 and 60000|more than 1024 states|exceeds/);
});

test('encoding uses twelve little-endian bytes per state', () => {
  const states = bits('LS_UP_RIGHT+A:500');
  const body = encodeInput(states);
  assert.equal(body.length, INPUT_STATE_BYTES);
  assert.equal(body.readUInt32LE(0), (1 << 0));
  assert.equal(body[4], 2);
  assert.equal(body[5], 0);
  assert.equal(body.readUInt32LE(8), 500);
});
