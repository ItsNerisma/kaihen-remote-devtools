#!/usr/bin/env node
import { run } from '../src/cli.js';
import { readConsoleInventory } from '../src/console.js';

process.exitCode = await run(process.argv.slice(2), {
  env: process.env,
  stdout: process.stdout,
  stderr: process.stderr,
  readInventory: readConsoleInventory,
});
