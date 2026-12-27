import { CliError } from './errors.js';

/**
 * Raw snapshot supplied by the console (or by a test fixture):
 *
 *   registry: { available: true, complete: boolean, plugins: [{ name, pid }] }
 *             or { available: false, reason }
 *   sd:       { available: true, plugins: [name] } or { available: false, reason }
 *
 * `complete` is false when the registry may omit running plugins, such as
 * those beyond kaiHEN's own limit. PIDs are 64-bit, so they travel as decimal
 * strings: a JSON number would lose precision. A null PID means that kaiHEN
 * started the plugin but cannot tell whether it still runs.
 */

const MAX_PID = 2n ** 64n - 1n;

function invalid(detail) {
  return new CliError('invalid_response', `The console sent an invalid inventory: ${detail}.`);
}

function checkName(name) {
  if (typeof name !== 'string' || name === '') throw invalid('missing plugin name');
  return name;
}

function checkPid(pid) {
  if (pid === null) return null;
  if (typeof pid !== 'string' || !/^[1-9]\d{0,19}$/.test(pid) || BigInt(pid) > MAX_PID) {
    throw invalid('bad PID');
  }
  return pid;
}

function checkSource(source, label) {
  if (source?.available === false) return;
  if (source?.available !== true || !Array.isArray(source.plugins)) {
    throw invalid(`bad ${label} section`);
  }
}

/** The SD card ignores ASCII case, so names that differ only by case match. */
function nameKey(name) {
  return name.replace(/[A-Z]/g, (letter) => letter.toLowerCase());
}

/**
 * Merges both sources by plugin name. `installed` and `active` are true, false
 * or null; null means unknown and is never a substitute for false.
 */
export function mergeInventory(snapshot) {
  const { registry, sd } = snapshot ?? {};
  checkSource(registry, 'registry');
  checkSource(sd, 'SD');
  if (registry.available && typeof registry.complete !== 'boolean') {
    throw invalid('bad registry section');
  }

  const entries = new Map();
  const entryFor = (rawName) => {
    const name = checkName(rawName);
    const key = nameKey(name);
    if (!entries.has(key)) entries.set(key, { name, pids: [], sdCount: 0 });
    return entries.get(key);
  };
  // The SD card comes first so that its spelling of a name is the one shown.
  for (const name of sd.available ? sd.plugins : []) entryFor(name).sdCount += 1;
  for (const plugin of registry.available ? registry.plugins : []) {
    entryFor(plugin?.name).pids.push(checkPid(plugin.pid));
  }

  const activeWhenAbsent = registry.available && registry.complete ? false : null;
  const plugins = [...entries.keys()].sort().map((key) => {
    const { name, pids, sdCount } = entries.get(key);
    const running = pids.some((pid) => pid !== null);
    return {
      name,
      installed: sd.available ? sdCount > 0 : null,
      active: running || (pids.length > 0 ? null : activeWhenAbsent),
      pid: pids.length === 1 ? pids[0] : null,
      // Two entries share the name, so no action can safely target it.
      ambiguous: pids.length > 1 || sdCount > 1,
    };
  });

  const problems = [];
  if (!registry.available) {
    problems.push({ source: 'registry', code: 'unavailable', message: registry.reason ?? 'no reason given' });
  } else if (!registry.complete) {
    problems.push({ source: 'registry', code: 'partial', message: 'some running plugins may be missing' });
  }
  if (!sd.available) {
    problems.push({ source: 'sd', code: 'unavailable', message: sd.reason ?? 'no reason given' });
  }
  for (const plugin of plugins) {
    if (registry.available && registry.complete && plugin.active === null) {
      problems.push({ source: 'registry', code: 'unknown_state', message: `kaiHEN cannot tell whether ${plugin.name} still runs` });
    }
  }
  return { complete: problems.length === 0, plugins, problems };
}
