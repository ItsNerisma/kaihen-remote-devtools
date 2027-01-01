import { readFile } from 'node:fs/promises';
import { posix } from 'node:path';
import { performance } from 'node:perf_hooks';
import { setTimeout as sleep } from 'node:timers/promises';
import { parseArgs } from 'node:util';

import { resolveAddress, saveAddress } from './config.js';
import { captureScreen, deleteFile, disconnectInput, downloadFile, readCpuSample,
  readFsHeap, readFsHeapBytes, readFsHeapInfo, readMemory, readMemoryBytes, readMemoryInfo,
  runPluginAction, sendInputSequence, uploadFile } from './console.js';
import { CliError, ExitCode, usageError } from './errors.js';
import { compileInput, encodeInput, readInputFile } from './input.js';
import { MEMORY_HEXDUMP_MAX, MEMORY_READ_MAX, formatHexDump, parseInterval, parseU64, toHex } from './memory.js';
import { discardMemoryWatch, startMemoryWatch, stopMemoryWatch } from './memory-watch.js';
import { mergeInventory } from './inventory.js';
import { datedName, openForUpload, saveFile, sdDestination } from './local-files.js';
import { discardRecording, encodeRecording, endRecording, findRecording, startRecording } from './video.js';

const HELP = `Usage: khtools <command> [options]
       kaihen-remote-devtools <command> [options]

Plugins:
  list                         Show plugins, whether they are on the SD card, their state and PID
  start <name>                 Start a stopped plugin
  stop <name>                  Ask a plugin to close. kaiHEN ends it at once if it does not
                               handle that request
  restart <name>               Stop the plugin as "stop" does, then start the NSO on the SD card.
                               Starts a plugin that is stopped
  kill <name>                  End a plugin at once, without letting it clean up

Files:
  upload <file> <sd-path>      Copy a file to the SD card. End <sd-path> with / to keep the file
                               name. Creates missing folders. Refuses /Nintendo
  download <sd-path> [dest]    Copy a file from the SD card, to the current folder by default
  delete <sd-path>             Remove a file or an empty folder from the SD card, without asking.
                               Refuses /Nintendo
  screenshot [dest]            Save a new 1080p JPEG directly to the PC, without using the Album

Video (needs FFmpeg on the PC):
  video start                  Record the screen without sound, in 1080p at 30 FPS. Other commands
                               still work meanwhile, except screenshot
  video stop [dest]            Stop recording and save an MP4, in the current folder by default

Memory:
  memory info <address>        Show the application memory region that contains an address
  memory read <address> <size> [dest]
                               Read application code or data. Without dest, print a hexdump
                               of up to 256 bytes; with dest, save up to 4 MiB
  memory watch start --address <address> --size <size> [--interval <ms>]
                               Sample a small region until "memory watch stop"
  memory watch stop [dest]     Stop sampling and save the JSONL samples to the PC

Monitor:
  monitor [--interval <ms>] [--duration <ms>] [--jsonl]
                               Show CPU load per core. Stops after --duration or Ctrl-C

Input:
  input <action>...            Send a virtual controller sequence, for example "A 500 RIGHT" or
                               "hold:ZL LS_UP:1000 A release:ZL". Durations are in milliseconds
  input --file <path>          Run a sequence from a text file. Spaces and line breaks separate
                               actions; # starts a comment to the end of the line
  input disconnect             Disconnect the virtual controller. It stays connected between
                               input commands until this command or the plugin stops

Setup:
  config address <host>        Save the console address

Options:
  --overwrite                  Let upload, download, screenshot, memory read or video stop
                               replace an existing file
  --60fps                      Let video start record in 720p at 60 FPS
  --file <path>                Read an input sequence from this text file
  --address <address>          Memory address for memory watch start
  --size <bytes>               Number of bytes for memory watch start
  --interval <ms>              Sampling interval for memory watch and monitor
  --duration <ms>              Stop monitor after this duration
  --jsonl                      Write one JSON object per sample for monitor
  -r, --recursive              Let delete remove a folder and everything in it
  --console <host[:port]>      Use this console once, instead of KAIHEN_CONSOLE or the saved address
  --json                       Write the result as JSON on standard output
  -h, --help                   Show this help

Exit codes:
  0 success, or already in the requested state   1 failure
  2 incorrect usage                              3 incomplete or unknown result

An upload never starts or restarts a plugin. kaihen-remote-devtools cannot stop itself, but
"restart kaihen-remote-devtools" loads its new NSO.

The console needs the kaihen-remote-devtools plugin. It listens on port 8888, without
authentication: anyone on the local network can use it. Memory commands read the running
application through kaiHEN RO; heap memory is not readable. Monitor needs kaiHEN 1.0.0.
`;

/** Names come from the console: keep them from sending terminal control sequences. */
function printable(text) {
  return String(text).replace(/[\p{Cc}\p{Cf}\p{Zl}\p{Zp}]/gu, '\uFFFD');
}

function threeState(value, yes, no) {
  if (value === null) return 'unknown';
  return value ? yes : no;
}

function formatTable(plugins) {
  const rows = [
    ['NAME', 'ON SD', 'STATE', 'PID'],
    ...plugins.map((plugin) => [
      printable(plugin.name) + (plugin.ambiguous ? ' (ambiguous)' : ''),
      threeState(plugin.installed, 'yes', 'no'),
      threeState(plugin.active, 'active', 'stopped'),
      plugin.pid ?? '-',
    ]),
  ];
  const widths = rows[0].map((_, column) => Math.max(...rows.map((row) => row[column].length)));
  return rows
    .map((row) => row.map((cell, column) => cell.padEnd(widths[column])).join('  ').trimEnd())
    .join('\n');
}

async function list(args, options, io) {
  if (args.length > 0) throw usageError('"list" takes no argument.');
  const address = await resolveAddress(io.env, options.console);
  const inventory = mergeInventory(await io.readInventory(address));

  if (options.json) {
    io.stdout.write(`${JSON.stringify({ ok: inventory.complete, ...inventory })}\n`);
  } else if (inventory.plugins.length > 0) {
    io.stdout.write(`${formatTable(inventory.plugins)}\n`);
  } else if (inventory.complete) {
    io.stdout.write('No plugins found.\n');
  }
  for (const problem of inventory.problems) {
    io.stderr.write(
      `Incomplete inventory: ${problem.source} ${problem.code}: ${printable(problem.message)}\n`,
    );
  }
  return inventory.complete ? ExitCode.success : ExitCode.incomplete;
}

function report(io, options, result, text) {
  io.stdout.write(options.json ? `${JSON.stringify({ ok: true, ...result })}\n` : `${text}\n`);
  return ExitCode.success;
}

const RESTART_TIMEOUT_MS = 30_000;

/** Waits for the plugin that serves the requests to come back with a new PID. */
async function waitForNewProcess(io, address, name, oldPid) {
  const deadline = Date.now() + (io.restartTimeoutMs ?? RESTART_TIMEOUT_MS);
  const wanted = name.toLowerCase();
  while (Date.now() < deadline) {
    await sleep(500);
    try {
      const { plugins } = mergeInventory(await io.readInventory(address));
      const plugin = plugins.find((entry) => entry.name.toLowerCase() === wanted);
      if (plugin?.active && plugin.pid !== null && plugin.pid !== oldPid) return plugin.pid;
    } catch (error) {
      // Expected while nothing listens.
      if (!(error instanceof CliError)) throw error;
    }
  }
  throw new CliError(
    'unknown_result',
    `${printable(name)} did not come back with a new PID. Run "list". If the console does not answer, `
      + 'restart it. If it still does not, replace the NSO on the SD card from the PC.',
    ExitCode.incomplete,
  );
}

function pluginAction(action) {
  return async (args, options, io) => {
    if (args.length !== 1) throw usageError(`Expected "${action} <name>".`);
    const [name] = args;
    const address = await resolveAddress(io.env, options.console);
    const answer = await runPluginAction(address, name, action);
    if (answer.restarting) {
      const pid = await waitForNewProcess(io, address, name, answer.pid);
      return report(io, options, { name, already: false, active: true, pid },
        `${printable(name)} restarted, PID ${pid}`);
    }
    const { already, active, pid, ready } = answer;
    if (!ready) {
      io.stderr.write(`Warning: ${printable(name)} runs, but did not report that it was ready within 5 seconds.\n`);
    }
    const state = active ? `active, PID ${pid}` : 'stopped';
    return report(io, options, { name, already, active, pid, ready },
      `${printable(name)} is ${already ? 'already ' : ''}${state}`);
  };
}

async function upload(args, options, io) {
  if (args.length !== 2) throw usageError('Expected "upload <file> <sd-path>".');
  const [localPath, requestedPath] = args;
  const sdPath = sdDestination(requestedPath, localPath);
  const address = await resolveAddress(io.env, options.console);
  const file = await openForUpload(localPath);
  try {
    const { size, replaced } = await uploadFile(address, sdPath, file, options);
    return report(io, options, { path: sdPath, size, replaced },
      `${replaced ? 'Replaced' : 'Created'} ${sdPath} (${size} bytes)`);
  } finally {
    await file.close();
  }
}

async function download(args, options, io) {
  if (args.length < 1 || args.length > 2) throw usageError('Expected "download <sd-path> [dest]".');
  const [sdPath, destination] = args;
  const address = await resolveAddress(io.env, options.console);
  const { path, size } = await saveFile(destination, posix.basename(sdPath), options.overwrite,
    (write) => downloadFile(address, sdPath, write));
  return report(io, options, { path, size }, `Saved ${path} (${size} bytes)`);
}

async function remove(args, options, io) {
  if (args.length !== 1) throw usageError('Expected "delete <sd-path> [--recursive]".');
  // "/folder/" names the same folder as "/folder".
  const sdPath = args[0].replace(/(?<=.)\/$/, '');
  const address = await resolveAddress(io.env, options.console);
  await deleteFile(address, sdPath, options);
  return report(io, options, { path: sdPath }, `Deleted ${sdPath}`);
}

async function screenshot(args, options, io) {
  if (args.length > 1) throw usageError('Expected "screenshot [dest]".');
  const address = await resolveAddress(io.env, options.console);
  const { path, size } = await saveFile(args[0], datedName('screenshot', 'jpg', new Date()), options.overwrite,
    (write) => captureScreen(address, write));
  return report(io, options, { path, size }, `Saved ${path} (${size} bytes)`);
}

async function video(args, options, io) {
  const [action, ...rest] = args;
  if (action === 'start' && rest.length === 0) {
    const address = await resolveAddress(io.env, options.console);
    const mode = options['60fps'] ? '720p60' : '1080p30';
    await startRecording(io.env, address, mode);
    return report(io, options, { mode }, 'Recording. Use "khtools video stop" to save the video.');
  }
  if (action !== 'stop' || rest.length > 1) {
    throw usageError('Expected "video start" or "video stop [dest]".');
  }
  const recording = await findRecording(io.env);
  // Checks the destination first, so that a mistake does not end the recording.
  const { path, ...result } = await saveFile(rest[0],
    datedName('video', 'mp4', new Date(recording.startedAt)), options.overwrite,
    async (_, partPath) => {
      await endRecording(recording);
      if (!options.json) io.stderr.write('Creating the MP4...\n');
      return encodeRecording(io.env, recording, partPath);
    });
  await discardRecording(recording);
  report(io, options, { path, ...result }, `Saved ${path} (${result.seconds.toFixed(1)} s, ${result.size} bytes)`);
  if (result.complete) return ExitCode.success;
  io.stderr.write('Warning: the connection was lost during the recording, so the end is missing.\n');
  return ExitCode.incomplete;
}

function printMemoryInfo(io, options, info) {
  if (options.json) {
    io.stdout.write(`${JSON.stringify({ ok: true, ...info })}\n`);
  } else {
    const base = BigInt(info.base);
    const size = BigInt(info.size);
    io.stdout.write(`Address    : ${info.address}\nRegion     : ${info.base} - ${toHex(base + size - 1n)}\n`
      + `Size       : ${info.size} bytes\nType       : ${info.type}\nPermissions: ${info.permissions}\n`
      + `Readable   : ${info.readable ? 'yes' : 'no'}\n`);
  }
}

async function memoryInfoAction(rest, options, io, commandName, readInfo) {
  if (rest.length !== 1) throw usageError(`Expected "${commandName} <address>".`);
  const address = parseU64(rest[0], 'address');
  const consoleAddress = await resolveAddress(io.env, options.console);
  printMemoryInfo(io, options, await readInfo(consoleAddress, toHex(address)));
  return ExitCode.success;
}

async function memoryReadAction(rest, options, io, commandName, readBytes, readStream, defaultPrefix) {
  if (rest.length < 2 || rest.length > 3) {
    throw usageError(`Expected "${commandName} <address> <size> [dest]".`);
  }
  const [addressText, sizeText, destination] = rest;
  const address = parseU64(addressText, 'address');
  const size = parseU64(sizeText, 'size');
  if (size === 0n || size > MEMORY_READ_MAX) {
    throw usageError(`${commandName} size must be between 1 byte and 4 MiB.`);
  }
  const addressHex = toHex(address);
  const consoleAddress = await resolveAddress(io.env, options.console);
  if (destination === undefined) {
    if (size > MEMORY_HEXDUMP_MAX) {
      throw usageError('A hexdump is limited to 256 bytes; give a destination file for a larger read.');
    }
    const bytes = await readBytes(consoleAddress, addressHex, size);
    if (options.json) {
      io.stdout.write(`${JSON.stringify({ ok: true, address: addressHex, size: Number(size), hex: bytes.toString('hex') })}\n`);
    } else {
      io.stdout.write(formatHexDump(bytes));
    }
    return ExitCode.success;
  }
  const { path, size: saved } = await saveFile(destination,
    datedName(defaultPrefix, 'bin', new Date()), options.overwrite,
    async (write) => {
      const result = await readStream(consoleAddress, addressHex, size, write);
      if (result.size !== Number(size)) {
        throw new CliError('transfer_interrupted',
          `The console sent ${result.size} bytes instead of ${size}.`);
      }
      return { size: result.size };
    });
  return report(io, options, { address: addressHex, size: saved, path },
    `Saved ${path} (${saved} bytes)`);
}

/* Disabled until kaiHEN has a working FS heap read path. The handler and
   the server endpoints stay for when it does. */
const FS_HEAP_CLI_ENABLED = false;

async function fsHeap(args, options, io) {
  if (!FS_HEAP_CLI_ENABLED) {
    throw new CliError(
      'fs_heap_disabled',
      'The fs-heap command is disabled: kaiHEN 1.0.0 has no path to read the FS heap. '
        + 'The server endpoints remain for future support.',
    );
  }
  const [action, ...rest] = args;
  if (action === 'info') {
    return memoryInfoAction(rest, options, io, 'fs-heap info', readFsHeapInfo);
  }
  if (action === 'read') {
    return memoryReadAction(rest, options, io, 'fs-heap read', readFsHeapBytes, readFsHeap, 'fs-heap');
  }
  throw usageError('Expected "fs-heap info" or "fs-heap read".');
}

async function memory(args, options, io) {
  const [action, ...rest] = args;
  if (action === 'info') {
    return memoryInfoAction(rest, options, io, 'memory info', readMemoryInfo);
  }
  if (action === 'read') {
    return memoryReadAction(rest, options, io, 'memory read', readMemoryBytes, readMemory, 'memory');
  }
  if (action === 'watch') {
    const [subaction, ...watchArgs] = rest;
    if (subaction === 'start') {
      if (watchArgs.length !== 0) throw usageError('Expected "memory watch start --address <address> --size <size> [--interval <ms>]".');
      if (options.address === undefined || options.size === undefined) {
        throw usageError('memory watch start needs --address and --size.');
      }
      const address = parseU64(options.address, 'address');
      const size = parseU64(options.size, 'size');
      if (size === 0n || size > 65536n) {
        throw usageError('memory watch size must be between 1 and 65536 bytes.');
      }
      const intervalMs = parseInterval(options.interval);
      const consoleAddress = await resolveAddress(io.env, options.console);
      const result = await startMemoryWatch(io.env, consoleAddress, toHex(address), Number(size), intervalMs);
      return report(io, options, result,
        `Watching ${result.address} (${result.size} bytes) every ${intervalMs} ms. Use "khtools memory watch stop" to save.`);
    }
    if (subaction === 'stop') {
      if (watchArgs.length > 1) throw usageError('Expected "memory watch stop [dest]".');
      const watch = await stopMemoryWatch(io.env);
      const { path, size: saved } = await saveFile(watchArgs[0],
        datedName('memory-watch', 'jsonl', new Date(watch.startedAt)), options.overwrite,
        async (write) => {
          await write(Buffer.from(watch.text));
          return { size: Buffer.byteLength(watch.text) };
        });
      await discardMemoryWatch(watch);
      const complete = watch.result.complete === true;
      const error = watch.result.error ?? null;
      const result = {
        ok: complete, path, size: saved, samples: watch.samples, changed: watch.changed,
        changes: watch.changes, complete, ...(error ? { error } : {}),
      };
      if (options.json) {
        io.stdout.write(`${JSON.stringify(result)}\n`);
      } else {
        io.stdout.write(`Saved ${path} (${watch.samples} samples, ${watch.changed} byte${watch.changed === 1 ? '' : 's'} changed)\n`);
        for (const change of watch.changes) {
          io.stdout.write(`${change.offset}: ${change.from} -> ${change.to}\n`);
        }
        if (watch.changed > watch.changes.length) {
          io.stdout.write(`... and ${watch.changed - watch.changes.length} more changed bytes\n`);
        }
      }
      if (!complete) {
        io.stderr.write(`Warning: ${error?.message ?? 'the memory watch is incomplete.'}\n`);
        return ExitCode.incomplete;
      }
      return ExitCode.success;
    }
    throw usageError('Expected "memory watch start ..." or "memory watch stop [dest]".');
  }
  throw usageError('Expected "memory info", "memory read" or "memory watch".');
}

function cpuBar(load) {
  const width = 20;
  const filled = Math.max(0, Math.min(width, Math.round(load * width)));
  return `[${'#'.repeat(filled)}${'.'.repeat(width - filled)}]`;
}

function printCpuSample(io, sample, elapsed, intervalMs, jsonl) {
  if (jsonl) {
    io.stdout.write(`${JSON.stringify({ ok: true, t_ms: elapsed, interval_ms: intervalMs, ...sample })}\n`);
    return;
  }
  const measured = sample.cores.filter((core) => core.load !== null);
  const average = measured.length > 0
    ? measured.reduce((sum, core) => sum + core.load, 0) / measured.length
    : null;
  const averageText = average === null ? '' : `  average ${(average * 100).toFixed(1)}%`;
  io.stdout.write(`CPU  t=${elapsed} ms${averageText}\n`);
  for (const core of sample.cores) {
    if (core.load === null) {
      io.stdout.write(`  core ${core.core}: unavailable\n`);
    } else {
      io.stdout.write(`  core ${core.core}: ${(core.load * 100).toFixed(1).padStart(5)}%  ${cpuBar(core.load)}\n`);
    }
  }
  io.stdout.write('\n');
}

async function monitor(args, options, io) {
  if (args.length !== 0) {
    throw usageError('Expected "monitor [--interval <ms>] [--duration <ms>] [--jsonl]".');
  }
  const intervalMs = parseInterval(options.interval);
  let durationMs;
  if (options.duration !== undefined) {
    const duration = parseU64(options.duration, 'duration');
    if (duration === 0n || duration > 0x7fffffffn) {
      throw usageError('duration must be between 1 and 2147483647 ms.');
    }
    durationMs = Number(duration);
  }
  const consoleAddress = await resolveAddress(io.env, options.console);
  const started = performance.now();
  let next = started;
  const jsonl = options.jsonl || options.json;
  for (;;) {
    const sample = await readCpuSample(consoleAddress);
    const elapsed = Math.round(performance.now() - started);
    printCpuSample(io, sample, elapsed, intervalMs, jsonl);
    if (durationMs !== undefined && performance.now() - started >= durationMs) break;
    next += intervalMs;
    let wake = next;
    if (durationMs !== undefined) wake = Math.min(wake, started + durationMs);
    if (wake > performance.now()) await sleep(Math.max(1, Math.round(wake - performance.now())));
    if (durationMs !== undefined && performance.now() - started >= durationMs) break;
  }
  return ExitCode.success;
}

function inputSummary(result) {
  const done = `Input sequence completed in ${result.durationMs} ms.`;
  if (!result.controllerTurnedOff) return done;
  return `${done}\nPlayer 1's controller was turned off to make room for the virtual one. ` +
    'Run "khtools input disconnect" before turning it back on.';
}

async function input(args, options, io) {
  if (options.file !== undefined) {
    if (args.length > 0) throw usageError('Use input actions or --file <path>, not both.');
    const text = await readInputFile(options.file, readFile);
    const compiled = compileInput(text, { source: options.file, comments: true });
    const address = await resolveAddress(io.env, options.console);
    const result = await sendInputSequence(address, encodeInput(compiled.states), compiled.totalMs);
    return report(io, options, result, inputSummary(result));
  }
  if (args.length === 0) {
    throw usageError('Expected input actions, --file <path>, or disconnect.');
  }
  if (args[0] === 'disconnect') {
    if (args.length !== 1) throw usageError('Expected "input disconnect".');
    const address = await resolveAddress(io.env, options.console);
    await disconnectInput(address);
    return report(io, options, { connected: false }, 'Virtual controller disconnected.');
  }
  // A quoted sequence arrives as one argument; joining keeps both forms equivalent.
  const compiled = compileInput(args.join(' '), { comments: false });
  const address = await resolveAddress(io.env, options.console);
  const result = await sendInputSequence(address, encodeInput(compiled.states), compiled.totalMs);
  return report(io, options, result, inputSummary(result));
}

async function config(args, options, io) {
  if (args.length !== 2 || args[0] !== 'address') {
    throw usageError('Expected "config address <host>".');
  }
  const path = await saveAddress(io.env, args[1]);
  io.stdout.write(
    options.json
      ? `${JSON.stringify({ ok: true, address: args[1], path })}\n`
      : `Saved ${args[1]} in ${path}\n`,
  );
  return ExitCode.success;
}

const COMMANDS = {
  list,
  start: pluginAction('start'),
  stop: pluginAction('stop'),
  restart: pluginAction('restart'),
  kill: pluginAction('kill'),
  upload,
  download,
  delete: remove,
  screenshot,
  memory,
  'fs-heap': fsHeap,
  monitor,
  video,
  input,
  config,
};

async function dispatch(argv, io) {
  let parsed;
  try {
    parsed = parseArgs({
      args: argv,
      allowPositionals: true,
      options: {
        console: { type: 'string' },
        json: { type: 'boolean' },
        overwrite: { type: 'boolean', default: false },
        '60fps': { type: 'boolean', default: false },
        file: { type: 'string' },
        address: { type: 'string' },
        size: { type: 'string' },
        interval: { type: 'string' },
        duration: { type: 'string' },
        jsonl: { type: 'boolean', default: false },
        recursive: { type: 'boolean', short: 'r', default: false },
        help: { type: 'boolean', short: 'h' },
      },
    });
  } catch (error) {
    throw usageError(error.message);
  }

  const { values, positionals } = parsed;
  if (values.help) {
    io.stdout.write(HELP);
    return ExitCode.success;
  }
  const [command, ...args] = positionals;
  if (command === undefined) throw usageError('Missing command. See --help.');
  if (Object.hasOwn(COMMANDS, command)) return COMMANDS[command](args, values, io);
  throw usageError(`Unknown command: ${JSON.stringify(command)}. See --help.`);
}

/**
 * Runs one command and returns its exit code. `io` supplies env, stdout,
 * stderr and readInventory(address), so tests can replace the console.
 */
export async function run(argv, io) {
  try {
    return await dispatch(argv, io);
  } catch (error) {
    if (!(error instanceof CliError)) throw error;
    // Parsing may itself have failed, so look for the flag in the raw arguments.
    if (argv.includes('--json')) {
      const body = { ok: false, error: { code: error.code, message: error.message } };
      io.stdout.write(`${JSON.stringify(body)}\n`);
    }
    io.stderr.write(`Error: ${printable(error.message)}\n`);
    return error.exitCode;
  }
}
