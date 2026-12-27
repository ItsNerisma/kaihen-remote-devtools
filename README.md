<div align="center">

# kaiHEN-devtools

**Minimal devtools to ease the development on Switch 2**

[![Release](https://img.shields.io/github/v/release/ItsNerisma/kaihen-devtools?style=flat-square)](https://github.com/ItsNerisma/kaihen-devtools/releases/latest)
[![License](https://img.shields.io/badge/license-MIT-blue?style=flat-square)](LICENSE)

[Install](#install) · [Everyday use](#everyday-use) · [Commands](#commands) · [Troubleshooting](#troubleshooting) · [Build](#build-from-source)

</div>

Send a new build to the console, restart the plugin, grab its log. The SD card stays in the console:

```sh
khtools upload my-plugin.nso /kaihen/plugins/my-plugin/ --overwrite
khtools restart my-plugin
khtools download /switch/my-plugin/logs/2026-12-27.log
```

There are two parts to install: a kaiHEN plugin that runs on the console, and `khtools`, the command that talks to it over your local network.

## Install

You need Node.js 22 or later on the PC, and a kaiHEN build newer than `20261201.1` on the console. That release cannot list, start or stop plugins. Until a newer one is out, build kaiHEN from its `main` branch.

> [!WARNING]
> The plugin listens on port 8888 without a password. Anyone on your network can control it, so only use it on a network you trust.

1. Download the zip from the [latest release](https://github.com/ItsNerisma/kaihen-devtools/releases/latest) and extract it at the root of the SD card. Restart the console.

2. Install `khtools` on the PC:

   ```sh
   npm install -g https://github.com/ItsNerisma/kaihen-devtools/releases/download/v0.1.0/kaihen-devtools-0.1.0.tgz
   ```

3. Save your console's IP address:

   ```sh
   khtools config address 192.168.1.20
   ```

4. Check that it answers:

   ```sh
   khtools list
   ```

   ```text
   NAME             ON SD  STATE    PID
   kaihen-devtools  yes    active   218
   my-plugin        yes    stopped  -
   ```

## Everyday use

### Update a plugin

```sh
khtools upload my-plugin.nso /kaihen/plugins/my-plugin/ --overwrite
khtools restart my-plugin
```

End the SD path with `/` to keep the file's name. Missing folders are created for you, and if the transfer is cut, the previous file stays in place.

`stop` and `restart` give your plugin time to clean up only if it accepts kaiHEN's exit requests. Otherwise kaiHEN ends it at once.

### Take a screenshot

```sh
khtools screenshot
```

You get a 1080p JPEG in the current folder, from a game or from the HOME menu.

The HOME menu needs a detour: the plugin simulates a press of the Capture button, sends you the photo, then deletes it from the Album. If the transfer fails, the photo stays in the Album. Game screenshots never go through it.

### Remove a plugin

`delete` takes one file or one empty folder at a time, does not ask for confirmation, and does not stop a running plugin. So end the plugin first, then delete its files. The `.nsp` is written by kaiHEN next to your NSO.

```sh
khtools kill my-plugin
khtools delete /kaihen/plugins/my-plugin/my-plugin.nso
khtools delete /kaihen/plugins/my-plugin/my-plugin.nsp
khtools delete /kaihen/plugins/my-plugin
```

### Update kaihen-devtools itself

It cannot stop itself, but it can restart itself on a new build:

```sh
khtools upload kaihen-devtools.nso /kaihen/plugins/kaihen-devtools/ --overwrite
khtools restart kaihen-devtools
```

kaiHEN refuses an incomplete NSO and keeps the old one running. It cannot tell that a complete build will crash. If that happens, put a working NSO back on the SD card from the PC.

## Commands

| Command | What it does |
| --- | --- |
| `list` | Shows your plugins, whether they are on the SD card, and whether they run |
| `start <name>` | Starts a stopped plugin |
| `stop <name>` | Asks a plugin to close |
| `restart <name>` | Stops a plugin, then starts the NSO on the SD card |
| `kill <name>` | Ends a plugin at once, with no cleanup |
| `upload <file> <sd-path>` | Copies a file to the SD card |
| `download <sd-path> [dest]` | Copies a file from the SD card |
| `delete <sd-path>` | Deletes a file or an empty folder |
| `screenshot [dest]` | Saves the console's screen as a JPEG |
| `config address <host>` | Saves the console's address |

Without `[dest]`, files land in the current folder. `upload` and `delete` refuse to touch `/Nintendo`.

| Option | What it does |
| --- | --- |
| `--overwrite` | Replaces the file if it already exists |
| `--console <host[:port]>` | Uses another console for this command |
| `--json` | Prints the result as JSON |
| `--help` | Shows the full help |

### In scripts

Set `KAIHEN_CONSOLE` to choose the console for a whole script, and check the exit code:

| Code | Meaning |
| --- | --- |
| `0` | Done, or already in the state you asked for |
| `1` | Failed |
| `2` | Incorrect usage |
| `3` | Incomplete or unknown result: check before trying again |

The console handles one command at a time, so a long transfer delays the others.

## Troubleshooting

**`khtools` cannot reach the console.** Check the address, and that the plugin is running. If the console just woke up, give it up to 30 seconds.

**Something else went wrong.** Look at the plugin's own log on the SD card, in `/switch/kaihen-devtools/logs/`. There is one file per day, in UTC.

## Build from source

You need devkitPro with devkitA64, `elf2nso` and libounce. You also need a libkaihen newer than the `20261201.1` package: until one is published, build it from kaiHEN's `main` branch.

```sh
make
```

The plugin ends up in `build/kaihen/plugins/kaihen-devtools/`. Copy that folder to `/kaihen/plugins/` on the SD card, then install `khtools` from the repository:

```sh
npm install -g ./cli
```

To test both parts on the PC, with a C compiler and Node.js:

```sh
make test
```

## License

[MIT](LICENSE)
