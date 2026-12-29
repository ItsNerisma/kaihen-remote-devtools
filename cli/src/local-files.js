import { link, open, rename, stat, unlink } from 'node:fs/promises';
import { basename, join, resolve } from 'node:path';

import { CliError, usageError } from './errors.js';

function localError(error, path) {
  if (error instanceof CliError || !error.code || !error.syscall) return error;
  if (error.code === 'ENOSPC') return new CliError('no_space', `Not enough free space to write ${path}.`);
  return new CliError('local_file_error', `Cannot use ${path} (${error.code}).`);
}

function existsError(path) {
  return new CliError('file_exists', `${path} already exists. Use --overwrite to replace it.`);
}

async function statOrNull(path) {
  try {
    return await stat(path);
  } catch (error) {
    if (error.code === 'ENOENT') return null;
    throw localError(error, path);
  }
}

/**
 * Opens a file to upload. The size is fixed now: the stream fails if the file
 * shrinks meanwhile, and leaves out what is added to its end.
 */
export async function openForUpload(path) {
  let handle;
  try {
    handle = await open(path, 'r');
    const info = await handle.stat();
    if (!info.isFile()) throw usageError(`${path} is not a file.`);
    const { size } = info;
    const stream = async function* () {
      let sent = 0;
      while (sent < size) {
        const buffer = Buffer.allocUnsafe(Math.min(size - sent, 256 * 1024));
        const { bytesRead } = await handle.read(buffer, 0, buffer.length, sent);
        if (bytesRead === 0) {
          throw new CliError('local_file_changed', `${path} became shorter during the upload.`);
        }
        sent += bytesRead;
        yield buffer.subarray(0, bytesRead);
      }
    };
    return { size, stream: stream(), close: () => handle.close() };
  } catch (error) {
    await handle?.close();
    throw localError(error, path);
  }
}

/**
 * Creates a file from what `produce(write, partPath)` writes, either with `write` or
 * directly to `partPath`. The file appears under its name only when it is complete,
 * and a failure leaves any previous one intact.
 * `destination` may be a folder, or undefined for the current one.
 */
export async function saveFile(destination, defaultName, overwrite, produce) {
  let path = resolve(destination ?? '.');
  let existing = await statOrNull(path);
  if (existing?.isDirectory()) {
    path = join(path, defaultName);
    existing = await statOrNull(path);
  } else if (destination?.endsWith('/')) {
    throw usageError(`${destination} is not a folder.`);
  }
  if (existing?.isDirectory()) throw usageError(`${path} is a folder.`);
  if (existing && !overwrite) throw existsError(path);

  const partPath = `${path}.${process.pid}.part`;
  let handle;
  try {
    handle = await open(partPath, 'wx');
    const result = await produce((chunk) => handle.writeFile(chunk), partPath);
    await handle.close();
    if (overwrite) {
      await rename(partPath, path);
    } else {
      await linkWithoutReplacing(partPath, path);
    }
    return { ...result, path };
  } catch (error) {
    await handle?.close().catch(() => {});
    if (handle) await unlink(partPath).catch(() => {});
    throw localError(error, path);
  }
}

/** Unlike rename, link fails if the target appeared during the transfer. */
async function linkWithoutReplacing(from, to) {
  try {
    await link(from, to);
  } catch (error) {
    if (error.code === 'EEXIST') throw existsError(to);
    // Some file systems have no links.
    if (await statOrNull(to)) throw existsError(to);
    await rename(from, to);
    return;
  }
  await unlink(from);
}

/** "/switch/" plus "a/b.txt" gives "/switch/b.txt". */
export function sdDestination(sdPath, localPath) {
  return sdPath.endsWith('/') ? sdPath + basename(localPath) : sdPath;
}

/** Such as screenshot-20261229-094500.jpg. */
export function datedName(prefix, extension, date) {
  const two = (value) => String(value).padStart(2, '0');
  const day = `${date.getFullYear()}${two(date.getMonth() + 1)}${two(date.getDate())}`;
  return `${prefix}-${day}-${two(date.getHours())}${two(date.getMinutes())}${two(date.getSeconds())}.${extension}`;
}
