import { posix } from 'node:path';
import { setTimeout as sleep } from 'node:timers/promises';
import { parseArgs } from 'node:util';

import { resolveAddress, saveAddress } from './config.js';
import { captureScreen, deleteFile, downloadFile, runPluginAction, uploadFile } from './console.js';
import { CliError, ExitCode, usageError } from './errors.js';
import { mergeInventory } from './inventory.js';
import { openForUpload, saveFile, screenshotName, sdDestination } from './local-files.js';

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
  screenshot [dest]            Save the screen of a game or the HOME menu as a new JPEG. The HOME
                               menu goes through the Album: its photo is deleted once sent

Setup:
  config address <host>        Save the console address

Options:
  --overwrite                  Let upload, download or screenshot replace an existing file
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
authentication: anyone on the local network can use it.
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
  const { path, size } = await saveFile(args[0], screenshotName(new Date()), options.overwrite,
    (write) => captureScreen(address, write));
  return report(io, options, { path, size }, `Saved ${path} (${size} bytes)`);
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
