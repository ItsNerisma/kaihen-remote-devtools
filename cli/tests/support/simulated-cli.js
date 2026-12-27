// Runs the real command line against the JSON snapshot named by TEST_SNAPSHOT.
import { readFile } from 'node:fs/promises';

import { run } from '../../src/cli.js';

process.exitCode = await run(process.argv.slice(2), {
  env: process.env,
  stdout: process.stdout,
  stderr: process.stderr,
  readInventory: async () => JSON.parse(await readFile(process.env.TEST_SNAPSHOT, 'utf8')),
});
