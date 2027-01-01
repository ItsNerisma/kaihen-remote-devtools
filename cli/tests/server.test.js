// Runs the command line against the plugin's own HTTP server, built for the PC
// by "make test". Without HOST_SERVER these tests are skipped.
import assert from 'node:assert/strict';
import { execFile, execFileSync, spawn, spawnSync } from 'node:child_process';
import { once } from 'node:events';
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { connect, createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { run as runCli } from '../src/cli.js';
import { readConsoleInventory, readFsHeapBytes, readFsHeapInfo } from '../src/console.js';

const program = process.env.HOST_SERVER;
const options = { skip: program ? false : 'HOST_SERVER is not set; run "make test"', timeout: 20000 };
const cli = fileURLToPath(new URL('../bin/kaihen-remote-devtools.js', import.meta.url));

async function freePort() {
  const server = createServer().listen(0, '127.0.0.1');
  await once(server, 'listening');
  const { port } = server.address();
  server.close();
  await once(server, 'close');
  return port;
}

async function startServer(t, ...args) {
  const port = await freePort();
  const scratch = mkdtempSync(join(tmpdir(), 'kaihen-remote-devtools-'));
  const sd = join(scratch, 'sd');
  const pc = join(scratch, 'pc');
  mkdirSync(sd);
  mkdirSync(pc);
  const child = spawn(program, [String(port), sd, ...args], { stdio: 'inherit' });
  const exited = once(child, 'exit');
  t.after(async () => {
    child.kill('SIGTERM');
    const [code] = await exited;
    rmSync(scratch, { recursive: true, force: true });
    // Also catches memory errors that the sanitizers report.
    assert.equal(code, 0);
  });
  for (;;) {
    try {
      await exchange(port, 'GET / HTTP/1.1\r\n\r\n');
      return { port, child, exited, sd, pc };
    } catch {
      await new Promise((resolve) => setTimeout(resolve, 20));
    }
  }
}

/** Sends raw bytes and returns everything the server answers. */
async function exchange(port, ...chunks) {
  const socket = connect(port, '127.0.0.1');
  let answer = '';
  socket.setEncoding('utf8').on('data', (text) => (answer += text));
  await once(socket, 'connect');
  const closed = once(socket, 'close');
  for (const chunk of chunks) {
    socket.write(chunk);
    await new Promise((resolve) => setTimeout(resolve, 20));
  }
  await closed;
  return answer;
}

/** Runs the real command line in the `cwd` folder. */
function run(port, args, cwd, env = process.env) {
  return new Promise((resolve) => {
    execFile(process.execPath, [cli, ...args, '--json', '--console', `127.0.0.1:${port}`],
      { cwd, env, maxBuffer: 1 << 24 }, (error, stdout, stderr) =>
        resolve({ code: error?.code ?? 0, body: JSON.parse(stdout), stderr }));
  });
}

const list = (port) => run(port, ['list']);

function put(folder, name, content) {
  const path = join(folder, name);
  mkdirSync(dirname(path), { recursive: true });
  writeFileSync(path, content);
  return path;
}

/** Larger than the server's buffer and not a multiple of it. */
const binary = Buffer.from(Array.from({ length: 200_003 }, (_, index) => (index * 7919) >> 3));

test('the command line lists plugins from the server', options, async (t) => {
  const { port } = await startServer(t);
  const { code, body, stderr } = await list(port);
  const names = ['lost', 'Overlay', 'quote"\\\n'];
  assert.deepEqual(body.plugins.filter((plugin) => names.includes(plugin.name)), [
    { name: 'lost', installed: false, active: null, pid: null, ambiguous: false },
    { name: 'Overlay', installed: true, active: true, pid: '18446744073709551615', ambiguous: false },
    { name: 'quote"\\\n', installed: true, active: false, pid: null, ambiguous: false },
  ]);
  assert.equal(code, 3);
  assert.match(stderr, /cannot tell whether lost/);
});

test('the longest possible inventory fits', options, async (t) => {
  const { port } = await startServer(t, 'full');
  const { code, body } = await list(port);
  assert.equal(code, 0);
  assert.equal(body.plugins.length, 128);
  assert.equal(body.plugins.filter((plugin) => plugin.active).length, 32);
});

test('the server answers split and incorrect requests', options, async (t) => {
  const { port } = await startServer(t);
  assert.match(await exchange(port, 'GET /api/v1/plu', 'gins HTTP/1.1\r\nHost: x\r\n', '\r\n'), /^HTTP\/1\.1 200 /);
  assert.match(await exchange(port, 'GET /other HTTP/1.1\r\n\r\n'), /^HTTP\/1\.1 404 /);
  assert.match(await exchange(port, 'POST /api/v1/plugins HTTP/1.1\r\n\r\n'), /^HTTP\/1\.1 405 /);
  assert.match(await exchange(port, 'nonsense\r\n\r\n'), /^HTTP\/1\.1 400 /);
  assert.match(await exchange(port, '\r\n\r\n'), /^HTTP\/1\.1 400 /);
  assert.match(await exchange(port, `GET / HTTP/1.1\r\nX: ${'a'.repeat(5000)}`), /^HTTP\/1\.1 431 /);
});

test('a silent client delays others only until its deadline', options, async (t) => {
  const { port } = await startServer(t);
  const silent = connect(port, '127.0.0.1');
  silent.on('error', () => {});
  await once(silent, 'connect');
  assert.equal((await list(port)).code, 3);
  silent.destroy();
});

test('an exit request ends the server even with a silent client', options, async (t) => {
  const { port, child, exited } = await startServer(t);
  const silent = connect(port, '127.0.0.1');
  silent.on('error', () => {});
  await once(silent, 'connect');
  const started = Date.now();
  child.kill('SIGTERM');
  assert.deepEqual(await exited, [0, null]);
  assert.ok(Date.now() - started < 1500);
  silent.destroy();
});

test('a server that is not the plugin is reported', options, async (t) => {
  const other = createServer((socket) => {
    socket.on('error', () => {});
    socket.end('HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nhi');
  }).listen(0, '127.0.0.1');
  t.after(() => other.close());
  await once(other, 'listening');
  const { code, body } = await list(other.address().port);
  assert.equal(code, 1);
  assert.equal(body.error.code, 'invalid_response');
});

test('a binary file survives a round trip and an explicit replacement', options, async (t) => {
  const { port, sd, pc } = await startServer(t);
  put(pc, 'my plugin+é.nso', binary);
  const target = '/kaihen/plugins/new one/';
  const created = await run(port, ['upload', 'my plugin+é.nso', target], pc);
  assert.deepEqual(created.body, { ok: true, path: `${target}my plugin+é.nso`, size: binary.length, replaced: false });
  assert.deepEqual(readFileSync(join(sd, target, 'my plugin+é.nso')), binary);

  const refused = await run(port, ['upload', 'my plugin+é.nso', target], pc);
  assert.equal(refused.code, 1);
  assert.equal(refused.body.error.code, 'file_exists');

  put(pc, 'v2.nso', 'v2');
  const replaced = await run(port, ['upload', 'v2.nso', `${target}my plugin+é.nso`, '--overwrite'], pc);
  assert.equal(replaced.body.replaced, true);
  assert.deepEqual(readdirSync(join(sd, target)), ['my plugin+é.nso']);

  const local = await run(port, ['download', `${target}my plugin+é.nso`], pc);
  assert.equal(local.code, 1);
  assert.equal(local.body.error.code, 'file_exists');
  assert.deepEqual(readFileSync(join(pc, 'my plugin+é.nso')), binary);
  const saved = await run(port, ['download', `${target}my plugin+é.nso`, '--overwrite'], pc);
  assert.equal(saved.body.size, 2);
  assert.equal(readFileSync(join(pc, 'my plugin+é.nso'), 'utf8'), 'v2');
  assert.deepEqual(readdirSync(pc).sort(), ['my plugin+é.nso', 'v2.nso']);
});

test('large and empty files download intact', options, async (t) => {
  const { port, sd, pc } = await startServer(t);
  put(sd, 'logs/big.bin', binary);
  put(sd, 'logs/empty.log', '');
  assert.equal((await run(port, ['download', '/logs/big.bin', 'copy.bin'], pc)).code, 0);
  assert.deepEqual(readFileSync(join(pc, 'copy.bin')), binary);
  assert.equal((await run(port, ['download', '/logs/empty.log'], pc)).body.size, 0);
  assert.equal((await run(port, ['upload', 'empty.log', '/logs/empty2.log'], pc)).body.size, 0);
  assert.equal(readFileSync(join(sd, 'logs/empty2.log'), 'utf8'), '');
});

test('memory info reports a known application region', options, async (t) => {
  const { port, pc } = await startServer(t);
  const code = await run(port, ['memory', 'info', '0x10000010'], pc);
  assert.equal(code.code, 0);
  assert.deepEqual(code.body, {
    ok: true,
    address: '0x10000010',
    base: '0x10000000',
    size: '4096',
    type: 'CodeStatic',
    permissions: 'r-x',
    readable: true,
  });

  const heap = await run(port, ['memory', 'info', '0x30000100'], pc);
  assert.equal(heap.code, 0);
  assert.equal(heap.body.type, 'Heap');
  assert.equal(heap.body.readable, false);
});

 test('memory read returns bytes and refuses unsupported regions', options, async (t) => {
  const { port, pc, sd } = await startServer(t);
  const small = await run(port, ['memory', 'read', '0x10000008', '4'], pc);
  assert.equal(small.code, 0);
  assert.deepEqual(small.body, {
    ok: true,
    address: '0x10000008',
    size: 4,
    hex: '08090a0b',
  });

  const saved = await run(port, ['memory', 'read', '0x20000010', '6', 'copy.bin'], pc);
  assert.equal(saved.code, 0);
  assert.equal(saved.body.path, join(pc, 'copy.bin'));
  assert.deepEqual(readFileSync(join(pc, 'copy.bin')), Buffer.from([0x10, 0x11, 0x12, 0x13, 0x14, 0x15]));

  const heap = await run(port, ['memory', 'read', '0x30000000', '4'], pc);
  assert.equal(heap.code, 1);
  assert.equal(heap.body.error.code, 'memory_not_readable');
  const crossing = await run(port, ['memory', 'read', '0x10000ff0', '32'], pc);
  assert.equal(crossing.code, 1);
  assert.equal(crossing.body.error.code, 'memory_invalid_range');
  const unmapped = await run(port, ['memory', 'read', '0x40000000', '4'], pc);
  assert.equal(unmapped.code, 1);
  assert.equal(unmapped.body.error.code, 'memory_unmapped');

  put(sd, 'memory-no-application', '');
  const missing = await run(port, ['memory', 'info', '0x10000000'], pc);
  assert.equal(missing.code, 1);
  assert.equal(missing.body.error.code, 'memory_no_application');
  const unavailable = await run(port, ['memory', 'read', '0x10000000', '4'], pc);
  assert.equal(unavailable.code, 1);
  assert.equal(unavailable.body.error.code, 'memory_no_application');
});

 test('memory read writes atomically and hexdumps without a destination', options, async (t) => {
  const { port, pc } = await startServer(t);
  const existing = join(pc, 'copy.bin');
  put(pc, 'copy.bin', 'old');
  const refused = await run(port, ['memory', 'read', '0x10000000', '4', 'copy.bin'], pc);
  assert.equal(refused.code, 1);
  assert.equal(refused.body.error.code, 'file_exists');
  assert.equal(readFileSync(existing, 'utf8'), 'old');
  const replaced = await run(port, ['memory', 'read', '0x10000000', '4', 'copy.bin', '--overwrite'], pc);
  assert.equal(replaced.code, 0);
  assert.deepEqual(readFileSync(existing), Buffer.from([0x00, 0x01, 0x02, 0x03]));

  const tooLarge = await run(port, ['memory', 'read', '0x10000000', '257'], pc);
  assert.equal(tooLarge.code, 2);
  const direct = spawnSync(process.execPath, [cli, 'memory', 'read', '0x10000000', '4',
    '--console', `127.0.0.1:${port}`], { cwd: pc, encoding: 'utf8' });
  assert.equal(direct.status, 0);
  assert.match(direct.stdout, /00000000  00 01 02 03/);
});

 test('fs-heap HTTP endpoints use the filesystem heap simulation', options, async (t) => {
  const { port, sd } = await startServer(t);
  const address = `127.0.0.1:${port}`;
  const info = await readFsHeapInfo(address, '0x40000020');
  assert.deepEqual(info, {
    address: '0x40000020',
    base: '0x40000000',
    size: '65536',
    type: 'Heap',
    permissions: 'rw-',
    readable: true,
  });
  const code = await readFsHeapInfo(address, '0x50000000');
  assert.equal(code.type, 'CodeStatic');
  assert.equal(code.readable, false);

  assert.equal((await readFsHeapBytes(address, '0x40000004', 4)).toString('hex'), '04050607');
  put(sd, 'fs-heap-data.bin', Buffer.from([0xaa, 0xbb, 0xcc, 0xdd]));
  assert.equal((await readFsHeapBytes(address, '0x40000000', 4)).toString('hex'), 'aabbccdd');

  await assert.rejects(() => readFsHeapBytes(address, '0x10000000', 4),
    (error) => error.code === 'fs_heap_unmapped');
  await assert.rejects(() => readFsHeapBytes(address, '0x50000000', 4),
    (error) => error.code === 'fs_heap_not_readable');
  await assert.rejects(() => readFsHeapBytes(address, '0x4000fff0', 32),
    (error) => error.code === 'fs_heap_invalid_range');
  put(sd, 'fs-heap-unavailable', '');
  await assert.rejects(() => readFsHeapInfo(address, '0x40000000'),
    (error) => error.code === 'fs_heap_unavailable');
});

 test('memory watch records samples and reports changed bytes', options, async (t) => {
  const { port, pc, sd } = await startServer(t);
  const env = { ...process.env, XDG_STATE_HOME: join(pc, 'state') };
  const started = await run(port, ['memory', 'watch', 'start', '--address', '0x20000000',
    '--size', '4', '--interval', '100'], pc, env);
  assert.equal(started.code, 0);
  assert.deepEqual(started.body, { ok: true, address: '0x20000000', size: 4, intervalMs: 100 });

  const duplicate = await run(port, ['memory', 'watch', 'start', '--address', '0x20000000',
    '--size', '4'], pc, env);
  assert.equal(duplicate.code, 1);
  assert.equal(duplicate.body.error.code, 'memory_watch_running');

  await new Promise((resolve) => setTimeout(resolve, 180));
  put(sd, 'memory-data.bin', Buffer.from([0x00, 0x01, 0xaa, 0x03]));
  await new Promise((resolve) => setTimeout(resolve, 250));
  const stopped = await run(port, ['memory', 'watch', 'stop', 'changes.jsonl'], pc, env);
  assert.equal(stopped.code, 0);
  assert.equal(stopped.body.ok, true);
  assert.ok(stopped.body.samples >= 3);
  assert.equal(stopped.body.changed, 1);
  assert.deepEqual(stopped.body.changes, [{ offset: '0x2', from: '0x02', to: '0xaa' }]);
  const recorded = readFileSync(join(pc, 'changes.jsonl'), 'utf8').trim().split('\n').map(JSON.parse);
  assert.ok(recorded.length >= 3);
  assert.equal(recorded.at(-1).hex, '0001aa03');
  assert.equal(recorded.at(-1).address, '0x20000000');
  assert.equal(recorded.at(-1).size, 4);
});

 test('memory watch keeps the samples when the console disappears', options, async (t) => {
  const { port, pc, child, exited } = await startServer(t);
  const env = { ...process.env, XDG_STATE_HOME: join(pc, 'state') };
  const started = await run(port, ['memory', 'watch', 'start', '--address', '0x20000000',
    '--size', '4', '--interval', '100'], pc, env);
  assert.equal(started.code, 0);
  child.kill('SIGTERM');
  await exited;
  await new Promise((resolve) => setTimeout(resolve, 250));
  const stopped = await run(port, ['memory', 'watch', 'stop', 'partial.jsonl'], pc, env);
  assert.equal(stopped.code, 3);
  assert.equal(stopped.body.complete, false);
  assert.equal(stopped.body.ok, false);
  assert.ok(stopped.body.samples >= 1);
  assert.match(stopped.stderr, /Warning:/);
  assert.ok(existsSync(join(pc, 'partial.jsonl')));
});

 test('memory watch refuses an unavailable application and keeps destinations safe', options, async (t) => {
  const { port, pc, sd } = await startServer(t);
  const env = { ...process.env, XDG_STATE_HOME: join(pc, 'state') };
  put(sd, 'memory-no-application', '');
  const failed = await run(port, ['memory', 'watch', 'start', '--address', '0x20000000',
    '--size', '4'], pc, env);
  assert.equal(failed.code, 1);
  assert.equal(failed.body.error.code, 'memory_no_application');
  rmSync(join(sd, 'memory-no-application'), { force: true });

  const started = await run(port, ['memory', 'watch', 'start', '--address', '0x20000000',
    '--size', '4', '--interval', '100'], pc, env);
  assert.equal(started.code, 0);
  put(pc, 'taken.jsonl', 'old');
  const refused = await run(port, ['memory', 'watch', 'stop', 'taken.jsonl'], pc, env);
  assert.equal(refused.code, 1);
  assert.equal(refused.body.error.code, 'file_exists');
  assert.equal(readFileSync(join(pc, 'taken.jsonl'), 'utf8'), 'old');
  const saved = await run(port, ['memory', 'watch', 'stop', 'taken.jsonl', '--overwrite'], pc, env);
  assert.equal(saved.code, 0);
  assert.ok(readFileSync(join(pc, 'taken.jsonl'), 'utf8').includes('"hex":'));
});

 test('monitor samples the simulated cores for the requested duration', options, async (t) => {
  const { port, pc, sd } = await startServer(t);
  put(sd, 'cpu-loads.txt', '0.1 0.2 0.3 0.4 0.5 0.6 0.7 0.8\n');
  const json = spawnSync(process.execPath, [cli, 'monitor', '--duration', '220', '--interval', '100',
    '--jsonl', '--console', `127.0.0.1:${port}`], { cwd: pc, encoding: 'utf8', timeout: 5000 });
  assert.equal(json.status, 0, json.stderr);
  const samples = json.stdout.trim().split('\n').map(JSON.parse);
  assert.ok(samples.length >= 2);
  assert.equal(samples[0].ok, true);
  assert.equal(samples[0].available_cores, 255);
  assert.equal(samples[0].cores.length, 8);
  assert.equal(samples[0].cores[0].load, 0.1);
  assert.equal(samples[0].cores[7].load, 0.8);

  const text = spawnSync(process.execPath, [cli, 'monitor', '--duration', '30',
    '--console', `127.0.0.1:${port}`], { cwd: pc, encoding: 'utf8', timeout: 5000 });
  assert.equal(text.status, 0, text.stderr);
  assert.match(text.stdout, /core 0: +10\.0%/);

  put(sd, 'no-cpu', '');
  const unavailable = await run(port, ['monitor', '--duration', '30'], pc);
  assert.equal(unavailable.code, 1);
  assert.equal(unavailable.body.error.code, 'cpu_unavailable');
});

 test('refused transfers explain why and change nothing', options, async (t) => {
  const { port, sd, pc } = await startServer(t);
  put(pc, 'a.bin', 'a');
  put(sd, 'folder/locked.log', 'x');
  put(sd, 'Nintendo/x', 'x');
  // Sparse on disk, but larger than the simulated card's free space.
  execFile('truncate', ['-s', '70M', join(pc, 'huge.bin')]);
  await new Promise((resolve) => setTimeout(resolve, 200));
  const cases = [
    [['upload', 'huge.bin', '/huge.bin'], 'no_space'],
    [['upload', 'a.bin', '/folder'], 'is_a_folder'],
    [['upload', 'a.bin', '/nintendo/a.bin'], 'forbidden_path'],
    [['upload', 'a.bin', '/Nintendo./a.bin'], 'invalid_path'],
    [['upload', 'a.bin', '/folder/../a.bin'], 'invalid_path'],
    [['upload', 'a.bin', 'a.bin'], 'invalid_path'],
    [['upload', 'missing.bin', '/a.bin'], 'local_file_error'],
    [['download', '/missing.bin'], 'file_not_found'],
    [['download', '/folder'], 'is_a_folder'],
    [['download', '/folder/locked.log'], 'file_in_use'],
  ];
  for (const [args, expected] of cases) {
    const { code, body } = await run(port, args, pc);
    assert.equal(body.error?.code, expected, args.join(' '));
    assert.equal(code, 1);
  }
  assert.deepEqual(readdirSync(sd).sort(), ['Nintendo', 'folder']);
  assert.deepEqual(readdirSync(pc).sort(), ['a.bin', 'huge.bin']);
});

test('an interrupted upload keeps the previous file', options, async (t) => {
  const { port, sd } = await startServer(t);
  put(sd, 'plugin.nso', 'previous');
  const socket = connect(port, '127.0.0.1');
  await once(socket, 'connect');
  socket.write('PUT /api/v1/files?path=/plugin.nso&overwrite=1 HTTP/1.1\r\nX-Kaihen-Remote-Devtools: 1\r\nContent-Length: 100\r\n\r\nhalf');
  await new Promise((resolve) => setTimeout(resolve, 100));
  assert.ok(existsSync(join(sd, 'plugin.nso.kdt-part')));
  socket.destroy();
  // The next answer comes after the server has dealt with the lost client.
  await list(port);
  assert.deepEqual(readdirSync(sd), ['plugin.nso']);
  assert.equal(readFileSync(join(sd, 'plugin.nso'), 'utf8'), 'previous');
});

test('a failed replacement puts the previous file back', options, async (t) => {
  const { port, sd, pc } = await startServer(t);
  put(sd, 'rename-fails.bin', 'previous');
  put(pc, 'new.bin', 'new');
  const { code, body } = await run(port, ['upload', 'new.bin', '/rename-fails.bin', '--overwrite'], pc);
  assert.equal(code, 1);
  assert.equal(body.error.code, 'sd_error');
  assert.deepEqual(readdirSync(sd), ['rename-fails.bin']);
  assert.equal(readFileSync(join(sd, 'rename-fails.bin'), 'utf8'), 'previous');
});

test('a file set aside by a power loss is recovered', options, async (t) => {
  const { port, sd, pc } = await startServer(t);
  put(sd, 'plugin.nso.kdt-old', 'previous');
  assert.equal((await run(port, ['download', '/plugin.nso'], pc)).code, 0);
  assert.equal(readFileSync(join(pc, 'plugin.nso'), 'utf8'), 'previous');
  assert.deepEqual(readdirSync(sd), ['plugin.nso']);
});

/** Answers every connection with raw bytes, then closes it. */
async function fakeConsole(t, answer) {
  const server = createServer((socket) => {
    socket.on('error', () => {});
    socket.once('data', () => socket.end(answer));
  }).listen(0, '127.0.0.1');
  t.after(() => server.close());
  await once(server, 'listening');
  return server.address().port;
}

test('a download cut short leaves no file', options, async (t) => {
  const { pc } = await startServer(t);
  const port = await fakeConsole(t, 'HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhalf');
  put(pc, 'kept.bin', 'previous');
  const { code, body } = await run(port, ['download', '/kept.bin', '--overwrite'], pc);
  assert.equal(code, 1);
  assert.equal(body.error.code, 'transfer_interrupted');
  assert.deepEqual(readdirSync(pc), ['kept.bin']);
  assert.equal(readFileSync(join(pc, 'kept.bin'), 'utf8'), 'previous');
});

test('an action without an answer has an unknown result', options, async (t) => {
  const port = await fakeConsole(t, '');
  const { code, body } = await run(port, ['stop', 'overlay']);
  assert.equal(code, 3);
  assert.equal(body.error.code, 'unknown_result');
});

test('plugin actions report the state they observe', options, async (t) => {
  const { port, sd } = await startServer(t);
  const act = async (action, name) => {
    const { code, body, stderr } = await run(port, [action, name]);
    return { code, stderr, error: body.error?.code, already: body.already, active: body.active, pid: body.pid };
  };
  const expect = async (action, name, expected) =>
    assert.partialDeepStrictEqual(await act(action, name), expected, `${action} ${name}`);

  await expect('start', 'stopped', { code: 0, already: false, active: true, pid: '200' });
  await expect('start', 'STOPPED', { code: 0, already: true, active: true, pid: '200' });
  await expect('restart', 'stopped', { code: 0, already: false, active: true, pid: '201' });
  await expect('stop', 'stopped', { code: 0, already: false, active: false, pid: null });
  await expect('stop', 'stopped', { code: 0, already: true, active: false, pid: null });
  await expect('restart', 'stopped', { code: 0, already: false, active: true, pid: '202' });
  await expect('kill', 'stopped', { code: 0, already: false, active: false });

  await expect('stop', 'stuck', { code: 1, error: 'still_running' });
  await expect('start', 'stuck', { code: 1, error: 'still_running' });
  await expect('kill', 'stuck', { code: 0, active: false });

  await expect('start', 'crashes', { code: 1, error: 'plugin_exited' });
  await expect('start', 'busy', { code: 1, error: 'busy' });
  await expect('stop', 'lost', { code: 1, error: 'unknown_state' });
  await expect('stop', 'nobody', { code: 1, error: 'unknown_plugin' });
  await expect('start', '../x', { code: 1, error: 'unknown_plugin' });
  await expect('restart', 'liar', { code: 3, error: 'unknown_result' });
  await expect('stop', 'liar', { code: 3, error: 'unknown_result' });
  for (const action of ['stop', 'kill']) {
    await expect(action, 'kaihen-remote-devtools', { code: 1, error: 'self_protected' });
  }
  const slow = await act('start', 'slow-ready');
  assert.equal(slow.code, 0);
  assert.match(slow.stderr, /did not report that it was ready/);

  // One card for each observed change, none for a refusal or a state already reached.
  assert.deepEqual(readFileSync(join(sd, 'notifications.txt'), 'utf8').trim().split('\n'), [
    'khtools: **stopped** started',
    'khtools: **stopped** restarted',
    'khtools: **stopped** stopped',
    'khtools: **stopped** started',
    'khtools: **stopped** killed',
    'khtools: **stuck** killed',
    'khtools: **slow-ready** started',
  ]);
});

test('a screenshot is saved once, and a refusal saves nothing', options, async (t) => {
  const { port, pc, sd } = await startServer(t);
  const { code, body } = await run(port, ['screenshot'], pc);
  assert.equal(code, 0);
  assert.equal(body.size, 2 * 1024 * 1024);
  assert.deepEqual(readdirSync(sd), []);
  const [name] = readdirSync(pc);
  assert.match(name, /^screenshot-\d{8}-\d{6}\.jpg$/);
  const refused = await run(port, ['screenshot', 'second.jpg'], pc);
  assert.equal(refused.code, 1);
  assert.equal(refused.body.error.code, 'capture_failed');
  assert.deepEqual(readdirSync(sd), []);
  assert.deepEqual(readdirSync(pc), [name]);
});

test('requests that change something need the command-line header', options, async (t) => {
  const { port, sd } = await startServer(t);
  const length = 'Content-Length: 1\r\n\r\na';
  assert.match(await exchange(port, `PUT /api/v1/files?path=/a HTTP/1.1\r\n${length}`), /^HTTP\/1\.1 403 /);
  assert.match(await exchange(port, 'POST /api/v1/plugins/action?name=overlay&action=stop HTTP/1.1\r\n\r\n'), /^HTTP\/1\.1 403 /);
  assert.match(await exchange(port, 'PUT /api/v1/files?path=/%00 HTTP/1.1\r\nX-Kaihen-Remote-Devtools: 1\r\nContent-Length: 0\r\n\r\n'), /^HTTP\/1\.1 400 /);
  assert.match(await exchange(port, 'PUT /api/v1/files?path=/a HTTP/1.1\r\nX-Kaihen-Remote-Devtools: 1\r\nTransfer-Encoding: chunked\r\n\r\n'), /^HTTP\/1\.1 400 /);
  assert.deepEqual(readdirSync(sd), []);
});

test('delete removes one file or empty folder, and nothing else', options, async (t) => {
  const { port, sd } = await startServer(t);
  put(sd, 'plugins/echo/echo.nso', 'x');
  put(sd, 'Nintendo/x', 'x');
  const code = async (path) => (await run(port, ['delete', path])).body.error?.code;

  assert.equal(await code('/plugins/echo'), 'folder_not_empty');
  assert.equal(await code('/Nintendo/x'), 'forbidden_path');
  assert.equal(await code('/'), 'invalid_path');
  assert.equal(await code('/plugins/../Nintendo/x'), 'invalid_path');
  assert.equal(await code('/plugins/echo/echo.nso'), undefined);
  assert.equal(await code('/plugins/echo/echo.nso'), 'file_not_found');
  assert.equal(await code('/plugins/echo/'), undefined);
  assert.deepEqual(readdirSync(join(sd, 'plugins')), []);
  assert.ok(existsSync(join(sd, 'Nintendo/x')));
  assert.match(await exchange(port, 'DELETE /api/v1/files?path=/Nintendo/x HTTP/1.1\r\n\r\n'), /^HTTP\/1\.1 403 /);
});

test('delete --recursive removes a folder and everything in it', options, async (t) => {
  const { port, sd } = await startServer(t);
  put(sd, 'plugins/echo/echo.nso', 'x');
  put(sd, 'plugins/echo/flags/manual.flag', '');
  put(sd, 'plugins/other/other.nso', 'x');
  put(sd, 'busy/locked.nso', 'x');
  put(sd, 'Nintendo/x', 'x');
  const code = async (...args) => (await run(port, ['delete', ...args])).body.error?.code;

  assert.equal(await code('/plugins/echo'), 'folder_not_empty');
  assert.ok(existsSync(join(sd, 'plugins/echo/flags/manual.flag')));
  assert.equal(await code('/plugins/echo/', '--recursive'), undefined);
  assert.deepEqual(readdirSync(join(sd, 'plugins')), ['other']);
  assert.equal(await code('/plugins/other/other.nso', '-r'), undefined);
  assert.equal(await code('/plugins/echo', '-r'), 'file_not_found');
  assert.equal(await code('/busy', '-r'), 'delete_incomplete');
  for (const path of ['/Nintendo', '/nintendo/', '/Nintendo/x']) {
    assert.equal(await code(path, '-r'), 'forbidden_path');
  }
  assert.equal(await code('/', '-r'), 'invalid_path');
  assert.ok(existsSync(join(sd, 'Nintendo/x')));
});

test('restarting itself succeeds once the new process answers', options, async (t) => {
  const { port } = await startServer(t);
  const { code, body } = await run(port, ['restart', 'kaihen-remote-devtools']);
  assert.equal(code, 0);
  assert.equal(body.already, false);
  assert.match(body.pid, /^2\d\d$/);
});

test('a plugin that does not come back after restarting has an unknown result', options, async (t) => {
  const answer = '{"restarting":true,"pid":"100"}';
  const port = await fakeConsole(t, `HTTP/1.1 200 OK\r\nContent-Length: ${answer.length}\r\n\r\n${answer}`);
  let output = '';
  const code = await runCli(['restart', 'kaihen-remote-devtools', '--json', '--console', `127.0.0.1:${port}`], {
    env: {},
    stdout: { write: (text) => (output += text) },
    stderr: { write: () => {} },
    readInventory: readConsoleInventory,
    restartTimeoutMs: 700,
  });
  assert.equal(code, 3);
  assert.equal(JSON.parse(output).error.code, 'unknown_result');
});

const hasFfmpeg = spawnSync('ffmpeg', ['-version']).status === 0;
const videoOptions = { ...options, skip: options.skip || (!hasFfmpeg && 'FFmpeg is not installed') };
const pause = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

/** Keeps the recordings of the test apart from the user's. */
function videoCommand({ port, pc }) {
  const state = join(pc, 'state');
  return {
    folder: join(state, 'kaihen-remote-devtools', 'video'),
    video: (args, env = {}) =>
      run(port, ['video', ...args], pc, { ...process.env, XDG_STATE_HOME: state, ...env }),
  };
}

function probe(path) {
  const text = execFileSync('ffprobe', ['-v', 'error', '-count_frames', '-show_entries',
    'stream=codec_name,width,height,r_frame_rate,nb_read_frames', '-of', 'json', path]);
  return JSON.parse(text).streams;
}

test('video records while other commands run', videoOptions, async (t) => {
  const server = await startServer(t);
  const { port, sd, pc } = server;
  const { folder, video } = videoCommand(server);
  assert.equal((await video(['start'])).code, 0);
  await pause(1000);
  assert.ok((await list(port)).body.plugins.length > 0);
  assert.equal((await run(port, ['start', 'stopped'])).code, 0);
  assert.equal(existsSync(join(sd, 'notifications.txt')), false);
  assert.equal((await run(port, ['screenshot'], pc)).body.error.code, 'video_running');
  assert.equal((await video(['start'])).body.error.code, 'video_running');
  // A second PC has no recording of its own, but the console is still busy.
  const other = await video(['start'], { XDG_STATE_HOME: join(pc, 'other') });
  assert.equal(other.body.error.code, 'video_running');

  // A bad destination does not end the recording.
  put(pc, 'taken.mp4', 'mine');
  assert.equal((await video(['stop', 'taken.mp4'])).body.error.code, 'file_exists');
  assert.equal(existsSync(join(folder, 'result.json')), false);

  const { code, body } = await video(['stop', 'clip.mp4']);
  assert.equal(code, 0);
  assert.equal(body.complete, true);
  assert.ok(body.missed > 0, 'the late and the noisy frames are missing');
  const [stream, ...others] = probe(join(pc, 'clip.mp4'));
  assert.deepEqual(others, []);
  assert.deepEqual([stream.codec_name, stream.width, stream.height, stream.r_frame_rate], ['h264', 1920, 1080, '30/1']);
  assert.equal(Number(stream.nb_read_frames), body.frames + body.missed);
  assert.equal(body.seconds, (body.frames + body.missed) / 30);
  assert.ok(body.seconds > 1);
  assert.equal(existsSync(folder), false);

  // The console is free again.
  assert.equal((await run(port, ['screenshot', 'after.jpg'], pc)).code, 0);
  await run(port, ['stop', 'stopped']);
  assert.match(readFileSync(join(sd, 'notifications.txt'), 'utf8'), /stopped/);
});

test('video --60fps records in 720p, under a dated name', videoOptions, async (t) => {
  const server = await startServer(t);
  const { video } = videoCommand(server);
  assert.equal((await video(['start', '--60fps'])).body.mode, '720p60');
  await pause(500);
  const { body } = await video(['stop']);
  assert.match(body.path, /video-\d{8}-\d{6}\.mp4$/);
  const [stream] = probe(body.path);
  assert.deepEqual([stream.width, stream.height, stream.r_frame_rate], [1280, 720, '60/1']);
});

test('video keeps what arrived before a lost connection', videoOptions, async (t) => {
  const server = await startServer(t);
  const { video } = videoCommand(server);
  await video(['start']);
  await pause(700);
  server.child.kill('SIGTERM');
  await server.exited;
  const { code, body, stderr } = await video(['stop', 'cut.mp4']);
  assert.equal(code, 3);
  assert.equal(body.complete, false);
  assert.match(stderr, /the end is missing/);
  assert.ok(Number(probe(join(server.pc, 'cut.mp4'))[0].nb_read_frames) > 5);
});

test('video keeps the recording when FFmpeg is missing', videoOptions, async (t) => {
  const server = await startServer(t);
  const { video } = videoCommand(server);
  const noFfmpeg = { PATH: server.pc };
  assert.equal((await video(['start'], noFfmpeg)).body.error.code, 'ffmpeg_missing');
  await video(['start']);
  await pause(300);
  assert.equal((await video(['stop', 'clip.mp4'], noFfmpeg)).body.error.code, 'ffmpeg_failed');
  assert.equal(existsSync(join(server.pc, 'clip.mp4')), false);
  assert.equal((await video(['stop', 'clip.mp4'])).code, 0);
});

test('video reports a refused capture and leaves nothing behind', videoOptions, async (t) => {
  const server = await startServer(t);
  const { folder, video } = videoCommand(server);
  put(server.sd, 'no-video', '');
  const { code, body } = await video(['start']);
  assert.equal(code, 1);
  assert.equal(body.error.code, 'capture_failed');
  assert.equal(existsSync(folder), false);
  assert.equal((await video(['stop'])).body.error.code, 'no_video');
  assert.equal((await video(['pause'])).code, 2);
});

test('input sequences run locally and keep one virtual controller connected', options, async (t) => {
  const { port, sd, pc } = await startServer(t);
  const first = await run(port, ['input', 'A', 'B'], pc);
  assert.equal(first.code, 0);
  assert.deepEqual(
    { steps: first.body.steps, durationMs: first.body.durationMs, connected: first.body.connected },
    { steps: 3, durationMs: 210, connected: true },
  );
  const second = await run(port, ['input', 'LS_UP:1000'], pc);
  assert.equal(second.code, 0);
  assert.equal(second.body.durationMs, 1000);

  const trace = readFileSync(join(sd, 'input-states.txt'), 'utf8');
  assert.equal((trace.match(/^connect$/gm) ?? []).length, 1);
  assert.match(trace, /state 00000001 0 0/);
  assert.match(trace, /state 00000002 0 0/);
  assert.match(trace, /state 00000000 1 0/);
  assert.match(trace, /state 00000000 0 0/);

  const disconnected = await run(port, ['input', 'disconnect'], pc);
  assert.equal(disconnected.code, 0);
  assert.equal(disconnected.body.connected, false);
  // Idempotent: a second disconnect succeeds and writes nothing.
  assert.equal((await run(port, ['input', 'disconnect'], pc)).code, 0);
  assert.equal((readFileSync(join(sd, 'input-states.txt'), 'utf8').match(/^disconnect$/gm) ?? []).length, 1);

  const before = readFileSync(join(sd, 'input-states.txt'), 'utf8');
  const invalid = await run(port, ['input', 'A', 'UNKNOWN'], pc);
  assert.equal(invalid.code, 2);
  assert.equal(invalid.body.error.code, 'usage');
  assert.equal(readFileSync(join(sd, 'input-states.txt'), 'utf8'), before);
});

test('input reports an unavailable controller and rejects malformed bodies', options, async (t) => {
  const { port, sd, pc } = await startServer(t);
  put(sd, 'no-input', '');
  const unavailable = await run(port, ['input', 'A'], pc);
  assert.equal(unavailable.code, 1);
  assert.equal(unavailable.body.error.code, 'input_unavailable');
  assert.equal(existsSync(join(sd, 'input-states.txt')), false);

  const header = 'POST /api/v1/input HTTP/1.1\r\nHost: x\r\nX-Kaihen-Remote-Devtools: 1\r\nContent-Length: 12\r\n\r\n';
  const bad = Buffer.alloc(12);
  bad.writeUInt32LE(0, 8); // duration 0
  const answer = await exchange(port, Buffer.concat([Buffer.from(header), bad]));
  assert.match(answer, /^HTTP\/1\.1 422 /);
  assert.match(answer, /input_invalid_sequence/);
  assert.equal(existsSync(join(sd, 'input-states.txt')), false);

  const tooLarge = await exchange(port,
    'POST /api/v1/input HTTP/1.1\r\nHost: x\r\nX-Kaihen-Remote-Devtools: 1\r\nContent-Length: 999999\r\n\r\n');
  assert.match(tooLarge, /^HTTP\/1\.1 413 /);
});

test('input takes the place of player 1 only when it is refused', options, async (t) => {
  const { port, sd, pc } = await startServer(t);
  const free = await run(port, ['input', 'A'], pc);
  assert.equal(free.body.controllerTurnedOff, false);

  put(sd, 'player-one', '');
  const taken = await run(port, ['input', 'A'], pc);
  assert.equal(taken.code, 0);
  assert.equal(taken.body.controllerTurnedOff, true);
  const trace = readFileSync(join(sd, 'input-states.txt'), 'utf8');
  assert.match(trace, /turn off player 1\nconnect\nstate 00000001 0 0/);

  put(sd, 'player-one-stays', '');
  const refused = await run(port, ['input', 'A'], pc);
  assert.equal(refused.code, 1);
  assert.equal(refused.body.error.code, 'input_refused');
  // Nothing was played.
  assert.equal(readFileSync(join(sd, 'input-states.txt'), 'utf8'), trace);
});

test('an input macro file runs from the command line', options, async (t) => {
  const { port, pc, sd } = await startServer(t);
  const file = put(pc, 'nav.txt', '# navigate\nhold:ZL\nA # press A\nrelease:ZL\n');
  const { code, body } = await run(port, ['input', '--file', file], pc);
  assert.equal(code, 0);
  assert.equal(body.durationMs, 80);
  const trace = readFileSync(join(sd, 'input-states.txt'), 'utf8');
  assert.match(trace, /state 00000041 0 0/);
});
