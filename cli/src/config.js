import { mkdir, readFile, rename, writeFile } from 'node:fs/promises';
import { homedir } from 'node:os';
import { dirname, join } from 'node:path';

import { CliError, usageError } from './errors.js';

function configPath(env) {
  const root = env.XDG_CONFIG_HOME || join(env.HOME || homedir(), '.config');
  return join(root, 'kaihen-remote-devtools', 'config.json');
}

/** Accepts a host name, IPv4 address or bracketed IPv6 address, with an optional port. */
export function parseAddress(text) {
  let url;
  try {
    url = new URL(`http://${text}`);
  } catch {
    throw usageError(`Invalid console address: ${JSON.stringify(text)}`);
  }
  // Rejects schemes, credentials, paths and spaces, which URL would accept or rewrite.
  if (!/^(\[[0-9a-f:.]+\]|[a-z0-9.-]+)(:\d+)?$/i.test(text) || !url.hostname) {
    throw usageError(`Invalid console address: ${JSON.stringify(text)}`);
  }
  return text;
}

async function readSavedAddress(env) {
  const path = configPath(env);
  let text;
  try {
    text = await readFile(path, 'utf8');
  } catch (error) {
    if (error.code === 'ENOENT') return null;
    throw new CliError('config_unreadable', `Cannot read ${path}: ${error.message}`);
  }
  try {
    return JSON.parse(text)?.address ?? null;
  } catch {
    throw new CliError('config_unreadable', `${path} is not valid JSON.`);
  }
}

export async function saveAddress(env, address) {
  parseAddress(address);
  const path = configPath(env);
  const temporaryPath = `${path}.${process.pid}.tmp`;
  try {
    await mkdir(dirname(path), { recursive: true });
    await writeFile(temporaryPath, `${JSON.stringify({ address }, null, 2)}\n`);
    await rename(temporaryPath, path);
  } catch (error) {
    throw new CliError('config_unwritable', `Cannot write ${path}: ${error.message}`);
  }
  return path;
}

/** Order: --console, then KAIHEN_CONSOLE, then the saved address. */
export async function resolveAddress(env, option) {
  const address = option ?? (env.KAIHEN_CONSOLE || (await readSavedAddress(env)));
  if (address === null) {
    throw usageError(
      'No console address. Use --console <host>, KAIHEN_CONSOLE, or "kaihen-remote-devtools config address <host>".',
    );
  }
  return parseAddress(String(address));
}
