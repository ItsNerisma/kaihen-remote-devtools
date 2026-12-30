import { CliError, ExitCode, usageError } from './errors.js';

export const DEFAULT_PRESS_MS = 80;
export const DEFAULT_GAP_MS = 50;
export const INPUT_STATE_BYTES = 12;
export const INPUT_MAX_STATES = 1024;
export const INPUT_MAX_TOTAL_MS = 60_000;
export const INPUT_FILE_MAX_BYTES = 64 * 1024;

const BUTTON_BITS = Object.freeze({
  A: 1 << 0,
  B: 1 << 1,
  X: 1 << 2,
  Y: 1 << 3,
  L: 1 << 4,
  R: 1 << 5,
  ZL: 1 << 6,
  ZR: 1 << 7,
  PLUS: 1 << 8,
  MINUS: 1 << 9,
  L3: 1 << 10,
  R3: 1 << 11,
  HOME: 1 << 12,
  CAPTURE: 1 << 13,
  UP: 1 << 14,
  DOWN: 1 << 15,
  LEFT: 1 << 16,
  RIGHT: 1 << 17,
});

const STICK_DIRECTIONS = Object.freeze({
  NONE: 0,
  UP: 1,
  UP_RIGHT: 2,
  RIGHT: 3,
  DOWN_RIGHT: 4,
  DOWN: 5,
  DOWN_LEFT: 6,
  LEFT: 7,
  UP_LEFT: 8,
});

const D_PAD = Object.freeze({
  UP: 'up',
  DOWN: 'down',
  LEFT: 'left',
  RIGHT: 'right',
});

function buttonInput(name) {
  return Object.freeze({ name, button: BUTTON_BITS[name] });
}

function stickInput(name, stick, direction) {
  return Object.freeze({ name, stick, direction: STICK_DIRECTIONS[direction] });
}

const INPUTS = Object.freeze({
  A: buttonInput('A'),
  B: buttonInput('B'),
  X: buttonInput('X'),
  Y: buttonInput('Y'),
  L: buttonInput('L'),
  R: buttonInput('R'),
  ZL: buttonInput('ZL'),
  ZR: buttonInput('ZR'),
  PLUS: buttonInput('PLUS'),
  MINUS: buttonInput('MINUS'),
  L3: buttonInput('L3'),
  R3: buttonInput('R3'),
  HOME: buttonInput('HOME'),
  CAPTURE: buttonInput('CAPTURE'),
  UP: buttonInput('UP'),
  DOWN: buttonInput('DOWN'),
  LEFT: buttonInput('LEFT'),
  RIGHT: buttonInput('RIGHT'),
  LS_UP: stickInput('LS_UP', 'left', 'UP'),
  LS_DOWN: stickInput('LS_DOWN', 'left', 'DOWN'),
  LS_LEFT: stickInput('LS_LEFT', 'left', 'LEFT'),
  LS_RIGHT: stickInput('LS_RIGHT', 'left', 'RIGHT'),
  LS_UP_LEFT: stickInput('LS_UP_LEFT', 'left', 'UP_LEFT'),
  LS_UP_RIGHT: stickInput('LS_UP_RIGHT', 'left', 'UP_RIGHT'),
  LS_DOWN_LEFT: stickInput('LS_DOWN_LEFT', 'left', 'DOWN_LEFT'),
  LS_DOWN_RIGHT: stickInput('LS_DOWN_RIGHT', 'left', 'DOWN_RIGHT'),
  RS_UP: stickInput('RS_UP', 'right', 'UP'),
  RS_DOWN: stickInput('RS_DOWN', 'right', 'DOWN'),
  RS_LEFT: stickInput('RS_LEFT', 'right', 'LEFT'),
  RS_RIGHT: stickInput('RS_RIGHT', 'right', 'RIGHT'),
  RS_UP_LEFT: stickInput('RS_UP_LEFT', 'right', 'UP_LEFT'),
  RS_UP_RIGHT: stickInput('RS_UP_RIGHT', 'right', 'UP_RIGHT'),
  RS_DOWN_LEFT: stickInput('RS_DOWN_LEFT', 'right', 'DOWN_LEFT'),
  RS_DOWN_RIGHT: stickInput('RS_DOWN_RIGHT', 'right', 'DOWN_RIGHT'),
});

function whereText(token, source) {
  return source ? `${source}:${token.line}: ` : '';
}

function fail(token, source, message) {
  throw usageError(`${whereText(token, source)}${message}`);
}

function tokenize(text, { comments, source }) {
  const tokens = [];
  let line = 1;
  let index = 0;
  while (index < text.length) {
    const char = text[index];
    if (char === '\n') {
      line++;
      index++;
      continue;
    }
    if (/\s/u.test(char)) {
      index++;
      continue;
    }
    if (comments && char === '#') {
      while (index < text.length && text[index] !== '\n') index++;
      continue;
    }
    const start = index;
    while (index < text.length && !/\s/u.test(text[index]) && !(comments && text[index] === '#')) {
      index++;
    }
    tokens.push({ text: text.slice(start, index), line, source });
  }
  return tokens;
}

function parseDuration(text, token, source, label) {
  if (!/^\d+$/.test(text)) fail(token, source, `Invalid ${label} "${text}".`);
  const value = Number(text);
  if (!Number.isSafeInteger(value) || value < 1 || value > INPUT_MAX_TOTAL_MS) {
    fail(token, source, `${label[0].toUpperCase()}${label.slice(1)} must be between 1 and ${INPUT_MAX_TOTAL_MS} ms.`);
  }
  return value;
}

function parseInputName(text, token, source) {
  const input = INPUTS[text.toUpperCase()];
  if (!input) fail(token, source, `Unknown input "${text}".`);
  return input;
}

function checkCombination(inputs, token, source) {
  const seen = new Set();
  const names = new Set();
  let left = null;
  let right = null;
  for (const input of inputs) {
    if (seen.has(input.name)) {
      fail(token, source, `Input ${input.name} appears more than once.`);
    }
    seen.add(input.name);
    names.add(input.name);
    if (input.stick === 'left' && left !== null && left.direction !== input.direction) {
      fail(token, source, `Cannot combine two directions for the left stick.`);
    }
    if (input.stick === 'right' && right !== null && right.direction !== input.direction) {
      fail(token, source, `Cannot combine two directions for the right stick.`);
    }
    if (input.stick === 'left') left = input;
    if (input.stick === 'right') right = input;
  }
  if (names.has('UP') && names.has('DOWN')) {
    fail(token, source, 'Cannot combine UP and DOWN.');
  }
  if (names.has('LEFT') && names.has('RIGHT')) {
    fail(token, source, 'Cannot combine LEFT and RIGHT.');
  }
}

function parseAction(text, token, source) {
  const parts = text.split('+');
  if (parts.some((part) => part.length === 0)) {
    fail(token, source, `Invalid combination "${text}".`);
  }
  const inputs = [];
  let duration = null;
  for (let index = 0; index < parts.length; index++) {
    const part = parts[index];
    const colon = part.indexOf(':');
    let name = part;
    if (colon >= 0) {
      if (part.indexOf(':', colon + 1) >= 0 || index !== parts.length - 1) {
        fail(token, source, 'A duration applies to the whole combination and must be at the end.');
      }
      name = part.slice(0, colon);
      duration = parseDuration(part.slice(colon + 1), token, source, 'duration');
    }
    inputs.push(parseInputName(name, token, source));
  }
  checkCombination(inputs, token, source);
  return { kind: 'press', inputs, duration };
}

function parseToken(token, source, defaults) {
  const text = token.text;
  if (/^\d+$/.test(text)) {
    return { kind: 'wait', durationMs: parseDuration(text, token, source, 'wait') };
  }
  const lower = text.toLowerCase();
  if (lower.startsWith('hold:') || lower.startsWith('release:')) {
    const isHold = lower.startsWith('hold:');
    const prefixLength = isHold ? 5 : 8;
    const name = text.slice(prefixLength);
    if (name.length === 0 || name.includes('+') || name.includes(':')) {
      fail(token, source, `${isHold ? 'hold' : 'release'} expects one input.`);
    }
    return {
      kind: isHold ? 'hold' : 'release',
      input: parseInputName(name, token, source),
    };
  }
  const action = parseAction(text, token, source);
  return {
    kind: 'press',
    inputs: action.inputs,
    durationMs: action.duration ?? defaults.pressMs,
  };
}

function stateFrom(held, pressed = []) {
  let buttons = 0;
  let left = STICK_DIRECTIONS.NONE;
  let right = STICK_DIRECTIONS.NONE;
  const add = (input) => {
    if (input.button !== undefined) buttons |= input.button;
    if (input.stick === 'left') left = input.direction;
    if (input.stick === 'right') right = input.direction;
  };
  for (const input of held.values()) add(input);
  for (const input of pressed) add(input);
  return { buttons, left, right };
}

/**
 * Compiles input text into timed full-controller states.
 * `source` only prefixes error messages. `comments` enables `#` to end of line.
 */
export function compileInput(text, {
  source = null,
  comments = true,
  pressMs = DEFAULT_PRESS_MS,
  gapMs = DEFAULT_GAP_MS,
} = {}) {
  const defaults = { pressMs, gapMs };
  const tokens = tokenize(text, { comments, source });
  if (tokens.length === 0) {
    throw usageError(source ? `${source}: no input actions.` : 'Expected at least one input action.');
  }

  const held = new Map();
  const states = [];
  let totalMs = 0;
  let needsGap = false;

  const emit = (state, durationMs) => {
    if (!Number.isInteger(durationMs) || durationMs < 1) {
      throw usageError('Each input state needs a duration of at least 1 ms.');
    }
    const last = states[states.length - 1];
    if (last && last.buttons === state.buttons && last.left === state.left &&
        last.right === state.right) {
      last.durationMs += durationMs;
    } else {
      if (states.length >= INPUT_MAX_STATES) {
        throw usageError(`The input sequence needs more than ${INPUT_MAX_STATES} states.`);
      }
      states.push({ ...state, durationMs });
    }
    totalMs += durationMs;
    if (totalMs > INPUT_MAX_TOTAL_MS) {
      throw usageError(`The input sequence exceeds ${INPUT_MAX_TOTAL_MS} ms.`);
    }
  };

  const emitHeld = (durationMs) => emit(stateFrom(held), durationMs);

  for (const token of tokens) {
    const entry = parseToken(token, source, defaults);
    if (entry.kind === 'wait') {
      emitHeld(entry.durationMs);
      needsGap = false;
    } else if (entry.kind === 'hold') {
      const input = entry.input;
      if (held.has(input.name)) {
        fail(token, source, `Cannot hold ${input.name}: it is already held.`);
      }
      checkCombination([...held.values(), input], token, source);
      held.set(input.name, input);
    } else if (entry.kind === 'release') {
      const input = entry.input;
      if (!held.has(input.name)) {
        fail(token, source, `Cannot release ${input.name}: it is not held.`);
      }
      held.delete(input.name);
    } else {
      for (const input of entry.inputs) {
        if (held.has(input.name)) {
          fail(token, source, `Cannot press ${input.name}: it is held.`);
        }
      }
      checkCombination([...held.values(), ...entry.inputs], token, source);
      if (needsGap) emitHeld(defaults.gapMs);
      emit(stateFrom(held, entry.inputs), entry.durationMs);
      needsGap = true;
    }
  }

  if (states.length === 0) {
    throw usageError('The input sequence has no timed actions.');
  }
  return { states, totalMs };
}

/** Encodes compiled states in the binary format described by src/input.h. */
export function encodeInput(states) {
  const body = Buffer.alloc(states.length * INPUT_STATE_BYTES);
  states.forEach((state, index) => {
    const offset = index * INPUT_STATE_BYTES;
    body.writeUInt32LE(state.buttons >>> 0, offset);
    body.writeUInt8(state.left, offset + 4);
    body.writeUInt8(state.right, offset + 5);
    body.writeUInt16LE(0, offset + 6);
    body.writeUInt32LE(state.durationMs, offset + 8);
  });
  return body;
}

export function readInputFile(path, readFile) {
  return readFile(path).then(
    (content) => {
      if (content.length > INPUT_FILE_MAX_BYTES) {
        throw new CliError(
          'input_file_too_large',
          `The input file is larger than ${INPUT_FILE_MAX_BYTES} bytes.`,
          ExitCode.failure,
        );
      }
      return content.toString('utf8');
    },
    (error) => {
      if (error?.code === 'ENOENT') {
        throw new CliError('input_file_not_found', `Cannot read "${path}": file not found.`, ExitCode.failure);
      }
      throw new CliError('input_file_read_failed', `Cannot read "${path}": ${error.message}`, ExitCode.failure);
    },
  );
}
