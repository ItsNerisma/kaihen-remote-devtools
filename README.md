# kaihen-devtools

Manage kaiHEN plugins on a Switch 2 from your PC's terminal: update a plugin,
restart it, fetch its logs or take a screenshot.

It has two parts: a kaiHEN plugin that runs on the console, and a command-line
tool that talks to it over the local network.

> **Status:** early version, tested on one Switch 2.

## Install

The console needs a kaiHEN build newer than `20261201.1`, which cannot list,
start or stop plugins. Until one is released, build kaiHEN from its `main`
branch.

1. Download `kaihen-devtools-0.1.0.zip` from the
   [latest release](https://github.com/ItsNerisma/kaihen-devtools/releases/latest),
   extract it at the root of the SD card, then restart the console. You can also
   [build the plugin](#build-the-plugin) yourself.
2. On the PC, with Node.js 22 or later, install the `khtools` command, also
   available as `kaihen-devtools`:

   ```sh
   npm install -g https://github.com/ItsNerisma/kaihen-devtools/releases/download/v0.1.0/kaihen-devtools-0.1.0.tgz
   khtools config address 192.168.1.20   # your console's IP address
   khtools list
   ```

   ```
   NAME             ON SD  STATE    PID
   kaihen-devtools  yes    active   218
   my-plugin        yes    stopped  -
   ```

> **Warning:** the plugin listens on port 8888 without authentication. Anyone on
> the network can control it, so use it only on a network you trust.

## Update a plugin

```sh
khtools upload my-plugin.nso /kaihen/plugins/my-plugin/ --overwrite
khtools restart my-plugin
khtools download /switch/my-plugin/logs/2026-12-27.log
```

## Update kaihen-devtools itself

```sh
khtools upload build/kaihen/plugins/kaihen-devtools/kaihen-devtools.nso /kaihen/plugins/kaihen-devtools/ --overwrite
khtools restart kaihen-devtools
```

kaiHEN refuses an incomplete NSO and keeps the running one. It cannot detect a
build that crashes: in that case, copy a working NSO to the SD card from the PC.

## Commands

| Command | What it does |
| --- | --- |
| `list` | Shows each plugin's name, state and PID, and whether it is on the SD card |
| `start <name>` | Starts a stopped plugin |
| `stop <name>` | Asks a plugin to close |
| `restart <name>` | Stops a plugin, then starts the NSO on the SD card |
| `kill <name>` | Ends a plugin at once, without letting it clean up |
| `upload <file> <sd-path>` | Copies a file to the SD card and creates missing folders |
| `download <sd-path> [dest]` | Copies a file from the SD card, to the current folder by default |
| `delete <sd-path>` | Removes a file or an empty folder, without asking. Refuses `/Nintendo` |
| `screenshot [dest]` | Saves the screen of a game or the HOME menu as a 1080p JPEG on the PC |
| `config address <host>` | Saves the console's address |

| Option | What it does |
| --- | --- |
| `--overwrite` | Lets `upload`, `download` or `screenshot` replace an existing file |
| `--console <host[:port]>` | Uses another console for this command. `KAIHEN_CONSOLE` does the same for a whole script |
| `--json` | Writes the result as JSON, for scripts |
| `--help` | Shows the full help |

Good to know:

- `stop` and `restart` let a plugin clean up only if it accepts kaiHEN's exit
  requests. kaiHEN ends the others at once.
- An SD path that ends with `/` keeps the file's name. `upload` refuses
  `/Nintendo`.
- `delete` does not stop a running plugin. To remove one, run `kill`, delete its
  NSO and the `<name>.nsp` that kaiHEN wrote next to it, then delete its folder.
- An interrupted transfer leaves the previous file in place.
- On the HOME menu, `screenshot` simulates a press of the Capture button, then
  deletes the photo from the Album once sent. If the transfer fails, the photo
  stays there. A game's screenshot never goes through the Album.
- The console handles one command at a time, so a long transfer delays the
  others.
- kaihen-devtools cannot stop itself, but it can
  [restart itself](#update-kaihen-devtools-itself).

Exit codes: `0` success or already in the requested state, `1` failure,
`2` incorrect usage, `3` incomplete or unknown result.

## If something fails

- **Cannot reach the console:** check its address, and that the plugin is
  running. After sleep, it can take up to 30 seconds to answer.
- **Anything else:** the plugin's own log is on the SD card, in
  `/switch/kaihen-devtools/logs/`, with one file per UTC day.

## Build the plugin

You need:

- devkitPro with devkitA64, `elf2nso` and libounce
- libkaihen newer than the `20261201.1` package. Until one is published, build it
  from kaiHEN's `main`

```sh
make          # builds build/kaihen/plugins/kaihen-devtools/kaihen-devtools.nso
make check    # checks the C syntax only
make test     # tests both parts on the PC; needs a C compiler and Node.js
```

Copy the `kaihen-devtools` folder from `build/kaihen/plugins/` to
`/kaihen/plugins/` on the SD card. To install the command-line tool from the
repository, run `npm install -g ./cli`.

## License

[MIT](LICENSE)
