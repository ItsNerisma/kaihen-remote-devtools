import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { after, test } from 'node:test';
import { fileURLToPath } from 'node:url';

const local = (path) => fileURLToPath(new URL(path, import.meta.url));
const scratch = mkdtempSync(join(tmpdir(), 'kaihen-remote-devtools-'));
after(() => rmSync(scratch, { recursive: true, force: true }));

function execute(script, args, env = {}) {
  const result = spawnSync(process.execPath, [local(script), ...args], {
    encoding: 'utf8',
    env: { PATH: process.env.PATH, XDG_CONFIG_HOME: join(scratch, 'empty'), ...env },
  });
  return { code: result.status, stdout: result.stdout, stderr: result.stderr };
}

const simulate = (snapshot, args = ['list', '--json'], env = {}) =>
  execute('./support/simulated-cli.js', args, {
    KAIHEN_CONSOLE: 'console.test',
    TEST_SNAPSHOT: snapshot.startsWith('/') ? snapshot : local(`./fixtures/${snapshot}.json`),
    ...env,
  });
const real = (args, env) => execute('../bin/kaihen-remote-devtools.js', args, env);
const byName = (result) =>
  Object.fromEntries(JSON.parse(result.stdout).plugins.map((plugin) => [plugin.name, plugin]));

test('a first run shows active and stopped plugins', () => {
  const result = simulate('mixed');
  assert.equal(result.code, 0);
  assert.equal(result.stderr, '');
  assert.deepEqual(byName(result), {
    'no-ipc': { name: 'no-ipc', installed: true, active: true, pid: '141', ambiguous: false },
    overlay: { name: 'overlay', installed: true, active: true, pid: '18446744073709551615', ambiguous: false },
    stopped: { name: 'stopped', installed: true, active: false, pid: null, ambiguous: false },
  });
});

test('a second process reports the new PID', () => {
  assert.equal(byName(simulate('mixed')).overlay.pid, '18446744073709551615');
  assert.equal(byName(simulate('mixed-restarted')).overlay.pid, '205');
});

test('a plugin missing from a partial registry is unknown, not stopped', () => {
  const result = simulate('registry-partial');
  assert.equal(result.code, 3);
  assert.equal(JSON.parse(result.stdout).ok, false);
  assert.equal(byName(result)['no-ipc'].active, null);
  assert.match(result.stderr, /registry partial/);
});

test('an unavailable source leaves its fields unknown', () => {
  const noRegistry = simulate('registry-unavailable');
  assert.equal(noRegistry.code, 3);
  assert.equal(byName(noRegistry).overlay.active, null);
  assert.equal(byName(noRegistry).overlay.installed, true);

  const noSd = simulate('sd-unavailable');
  assert.equal(noSd.code, 3);
  assert.equal(byName(noSd).overlay.installed, null);
  assert.equal(byName(noSd).overlay.active, true);
});

test('a duplicate name is ambiguous and has no single PID', () => {
  const plugin = byName(simulate('duplicate')).overlay;
  assert.equal(plugin.ambiguous, true);
  assert.equal(plugin.pid, null);
});

test('names that differ only by case are one plugin, shown as on the SD card', () => {
  const path = join(scratch, 'case.json');
  writeFileSync(path, JSON.stringify({
    registry: { available: true, complete: true, plugins: [{ name: 'overlay', pid: '140' }] },
    sd: { available: true, plugins: ['Overlay'] },
  }));
  assert.deepEqual(Object.values(byName(simulate(path))), [
    { name: 'Overlay', installed: true, active: true, pid: '140', ambiguous: false },
  ]);
});

test('the table keeps diagnostics on stderr', () => {
  const result = simulate('registry-partial', ['list']);
  assert.equal(
    result.stdout,
    'NAME     ON SD  STATE    PID\nno-ipc   yes    unknown  -\noverlay  yes    active   140\n',
  );
  assert.match(result.stderr, /^Incomplete inventory/);
});

test('console text cannot emit terminal control sequences', () => {
  const path = join(scratch, 'escape.json');
  writeFileSync(path, JSON.stringify({
    registry: { available: true, complete: true, plugins: [] },
    sd: { available: true, plugins: ['a\u001b[2Jb'] },
  }));
  assert.doesNotMatch(simulate(path, ['list']).stdout, /\u001b/);
});

test('an invalid PID is rejected', () => {
  for (const pid of [140, '0', '18446744073709551616']) {
    const path = join(scratch, 'pid.json');
    writeFileSync(path, JSON.stringify({
      registry: { available: true, complete: true, plugins: [{ name: 'overlay', pid }] },
      sd: { available: true, plugins: [] },
    }));
    const result = simulate(path);
    assert.equal(result.code, 1);
    assert.equal(JSON.parse(result.stdout).error.code, 'invalid_response');
  }
});

test('the address is saved, and options override it', () => {
  const env = { XDG_CONFIG_HOME: join(scratch, 'config') };
  assert.equal(real(['config', 'address', '127.0.0.1:1'], env).code, 0);
  const saved = JSON.parse(readFileSync(join(scratch, 'config/kaihen-remote-devtools/config.json'), 'utf8'));
  assert.deepEqual(saved, { address: '127.0.0.1:1' });

  assert.match(real(['list'], env).stderr, /127\.0\.0\.1:1 /);
  const withEnv = { ...env, KAIHEN_CONSOLE: '127.0.0.2:1' };
  assert.match(real(['list'], withEnv).stderr, /127\.0\.0\.2:1 /);
  assert.match(real(['list', '--console', '127.0.0.3:1'], withEnv).stderr, /127\.0\.0\.3:1 /);
});

test('invalid addresses are refused', () => {
  for (const address of ['http://host', 'user@host', 'host/path', 'host:99999', '']) {
    assert.equal(real(['list', '--console', address]).code, 2, address);
  }
});

test('the fs-heap command is disabled while its server endpoints stay', () => {
  assert.doesNotMatch(real(['--help']).stdout, /fs-heap/);
  const result = real(['fs-heap', 'info', '0x40000000', '--json']);
  assert.equal(result.code, 1);
  assert.equal(JSON.parse(result.stdout).error.code, 'fs_heap_disabled');
});

test('failures have distinct exit codes and JSON errors', () => {
  assert.equal(real([]).code, 2);
  assert.equal(real(['deploy']).code, 2);
  assert.equal(real(['list']).code, 2);
  assert.equal(real(['list', '--nope']).code, 2);
  assert.equal(real(['--help']).code, 0);

  for (const args of [['start'], ['stop', 'a', 'b'], ['upload', 'a'], ['download'], ['screenshot', 'a', 'b']]) {
    assert.equal(real(args).code, 2, args.join(' '));
  }
  const unreachable = real(['stop', 'overlay', '--json', '--console', '127.0.0.1:1']);
  assert.equal(unreachable.code, 1);
  assert.equal(JSON.parse(unreachable.stdout).error.code, 'console_unreachable');
});
