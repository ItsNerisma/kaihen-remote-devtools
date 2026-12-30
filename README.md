<div align="center">

# kaiHEN-remote-devtools

**Minimal remote devtools to ease the development on Switch 2**

[Install](#install) · [Everyday use](#everyday-use) · [Commands](#commands) · [Troubleshooting](#troubleshooting) · [Build](#build-from-source) · [Credits](#credits)

![khtools restarting sw2-home-tiles, with the notification card on the console](assets/demo.gif)

</div>

Update and restart your plugins, send controller input, inspect memory and CPU load, take screenshots, record videos and transfer files, all from your PC's terminal.

There are two parts to install: a kaiHEN plugin that runs on the console, and `khtools`, the command that talks to it over your local network.

## Install

You need Node.js 22 or later on the PC, and a recent kaiHEN on the console. The best choice is the latest [main](https://github.com/ouncebrew/kaihen), and the minimum is commit [4ca9fe7](https://github.com/ouncebrew/kaihen/commit/4ca9fe75f0c78b7e466dde5873c30b976a9fd130) (the `20261201.1` release is too old).

> [!WARNING]
> The plugin listens on port 8888 without a password. Anyone on your network can control it, so only use it on a network you trust.

1. Download `kaihen-remote-devtools.nso` from the [latest release](https://github.com/ItsNerisma/kaihen-remote-devtools/releases/latest) and put it in `/kaihen/plugins/kaihen-remote-devtools/` on the SD card. Restart the console.

2. Install `khtools` on the PC:

   ```sh
   npm install -g https://github.com/ItsNerisma/kaihen-remote-devtools/releases/download/v0.3.0/kaihen-remote-devtools-0.3.0.tgz
   ```

   You can now run `khtools` from any folder.

3. Save your console's IP address:

   ```sh
   khtools config address 192.168.1.20
   ```

4. Check that it answers:

   ```sh
   khtools list
   ```

   ```text
   NAME                    ON SD  STATE    PID
   kaihen-remote-devtools  yes    active   218
   my-plugin               yes    stopped  -
   ```

## Everyday use

### Update a plugin

```sh
khtools upload my-plugin.nso /kaihen/plugins/my-plugin/ --overwrite
khtools restart my-plugin
```

If your plugin does not handle kaiHEN's exit requests, `restart` ends it at once.

When `khtools` starts, stops, restarts or kills a plugin, a small card on the console's screen confirms it. Restarting kaihen-remote-devtools itself shows none.

### Download a log

```sh
khtools download /switch/my-plugin/logs/2026-12-27.log
```

The file lands in the current folder.

### Take a screenshot

```sh
khtools screenshot
```

You get a 1080p JPEG in the current folder, from a game or from the HOME menu. Overlays are included, but the cards of `khtools` close first, unless another plugin is drawing them. Nothing is added to the console's Album.

### Record a video

You need [FFmpeg](https://ffmpeg.org/download.html) on the PC. Start recording, do what you want to show, then stop:

```sh
khtools video start
khtools video stop my-video.mp4
```

The video is in 1080p at 30 FPS, without sound. For smoother movement, `khtools video start --60fps` records in 720p at 60 FPS.

You can update and restart plugins while you record, but not take a screenshot, and the cards of `khtools` do not appear. The PC receives the video in the background, so you can close the terminal. If the connection is lost, `video stop` still saves what arrived before.

### Inspect memory

Memory commands read the running application's code and data through kaiHEN. The
application needs an `ldr:ro` session, as games do while kaiHEN's attach module is
on. Heap memory is not readable.

```sh
khtools memory info 0x0A804120
khtools memory read 0x0A804120 64
khtools memory read 0x0A804120 4096 player.bin
```

`memory info` shows the region containing an address, its permissions and whether it
can be read. `memory read` prints a hexdump of up to 256 bytes, or saves up to 4 MiB
when you give a destination. A destination is never overwritten without `--overwrite`.

To watch a small value change while you reproduce something on the console:

```sh
khtools memory watch start --address 0x0A804120 --size 16 --interval 250
# reproduce the change on the console
khtools memory watch stop changes.jsonl
```

`watch` accepts 1 to 65,536 bytes and samples every 100 to 60,000 ms. Samples are
written as JSON Lines on the PC. If the console disappears during the watch, the
samples already received are still saved and the command returns code 3.

The `fs-heap` CLI command is disabled in this version because kaiHEN 1.0.0 cannot read the
FS heap (`0xd401`). Its code and HTTP endpoints remain for future support. The detailed
diagnostic contract is in [docs/DIAGNOSTICS.md](docs/DIAGNOSTICS.md).

### Monitor CPU load

```sh
khtools monitor
khtools monitor --interval 500 --duration 5000 --jsonl
```

`monitor` shows the load of each CPU core available to the plugin. It stops after
`--duration`, or with Ctrl-C. With `--jsonl`, it writes one JSON object per sample.
This needs kaiHEN 1.0.0 and its all-core plugin runtime; a plugin on the single-core
fallback reports only the cores it can actually sample.

### Control the console

Send a sequence to a virtual controller that stays connected between commands:

```sh
khtools input A
khtools input HOME 1000 RIGHT RIGHT A
khtools input ZL+A:500
khtools input hold:ZL A A release:ZL
khtools input LS_UP:1000
```

A button is pressed for 80 ms by default, with a 50 ms gap before the next action. A duration after `:` applies to the whole action, and a number on its own waits for that many milliseconds. `hold:<input>` keeps an input active until `release:<input>` or the end of the sequence. Inputs are `A B X Y L R ZL ZR PLUS MINUS L3 R3 HOME CAPTURE UP DOWN LEFT RIGHT`. `LS_*` and `RS_*` name the eight stick directions, such as `LS_UP`, `LS_DOWN_LEFT` or `RS_RIGHT`. Input names ignore case.

Run a sequence from a file, with spaces and line breaks separating actions and `#` for comments:

```sh
khtools input --file navigation.txt
```

Disconnect the virtual controller when you are done:

```sh
khtools input disconnect
```

The command answers when the sequence has finished, so a following `screenshot` sees its result. While a sequence runs, other commands wait for it to finish. The virtual controller stays connected at rest until `input disconnect` or the plugin exits.

### Copy any other file

`upload` and `download` work with any file on the SD card, not just plugins and logs:

```sh
khtools upload config.ini /switch/my-app/
```

End the SD path with `/` to keep the file's name. Missing folders are created for you, and if the transfer is cut, the previous file stays in place.

### Remove a plugin

End the plugin first, then delete its folder and everything in it. There is no confirmation, so check the path:

```sh
khtools kill my-plugin
khtools delete /kaihen/plugins/my-plugin --recursive
```

### Update kaihen-remote-devtools itself

Send the new build, then restart it:

```sh
khtools upload kaihen-remote-devtools.nso /kaihen/plugins/kaihen-remote-devtools/ --overwrite
khtools restart kaihen-remote-devtools
```

If the new build crashes, put a working NSO back on the SD card from your PC.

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
| `delete <sd-path>` | Deletes a file or an empty folder. Add `--recursive` for a full one |
| `screenshot [dest]` | Saves the console's screen as a JPEG |
| `memory info <address>` | Shows the application memory region containing an address |
| `memory read <address> <size> [dest]` | Reads application code or data, as a hexdump or a binary file |
| `memory watch start` | Starts sampling a small memory range every interval |
| `memory watch stop [dest]` | Stops sampling and saves the samples on the PC |
| `monitor` | Shows CPU load per core |
| `input <action>...` | Sends a sequence to the virtual controller |
| `input --file <path>` | Runs a sequence from a text file |
| `input disconnect` | Disconnects the virtual controller |
| `video start` | Starts recording the screen |
| `video stop [dest]` | Stops recording and saves an MP4 |
| `config address <host>` | Saves the console's address |

Without `[dest]`, files land in the current folder. `upload` and `delete` refuse to touch `/Nintendo`.

| Option | What it does |
| --- | --- |
| `--overwrite` | Replaces the file if it already exists |
| `--60fps` | Makes `video start` record in 720p at 60 FPS |
| `--file <path>` | Reads an input sequence from a text file |
| `--address <address>` | Memory address for `memory watch start` |
| `--size <bytes>` | Number of bytes for `memory watch start` |
| `--interval <ms>` | Sampling interval for `memory watch` and `monitor` |
| `--duration <ms>` | Stops `monitor` after this duration |
| `--jsonl` | Writes one JSON object per sample for `monitor` |
| `--recursive`, `-r` | Makes `delete` remove a folder and everything in it |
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

The console handles one command at a time, so a long transfer delays the others. A video does not.

## Troubleshooting

**`khtools` cannot reach the console.** Check the address, and that the plugin is running. If the console just woke up, give it up to 30 seconds.

**Something else went wrong.** Look at the plugin's own log on the SD card, in `/switch/kaihen-remote-devtools/logs/`.

## Build from source

You need devkitPro with devkitA64, `elf2nso` and libounce, plus libkaihen built from kaiHEN's `main` branch (1.0.0 or newer for the CPU monitor).

```sh
make
```

The plugin ends up in `build/kaihen/plugins/kaihen-remote-devtools/`. Copy that folder to `/kaihen/plugins/` on the SD card, then install `khtools` from the repository:

```sh
npm install -g ./cli
```

To test both parts on the PC, with a C compiler and Node.js:

```sh
make test
```

For a manual check on the console, `make -C tests/input_probe` builds a small NRO that displays the controller state and logs it to `/switch/input-probe/input-probe.log`.

## Credits

- **[OunceDVR](https://github.com/calbeeb/OunceDVR)**, by calbeeb and its contributors: screenshots and videos are built on it. The code that reads the console's screen is adapted from OunceDVR, the JPEG encoder is theirs, and so is the idea of sending only the parts of the image that change. OunceDVR itself thanks [rushinzz](https://github.com/rushinzz) for improving the capture method. [MIT license](third_party/ouncedvr/LICENSE).
- **[sw2-notify-lib](https://github.com/ItsNerisma/sw2-notify-lib)** draws the notifications. [MIT license](third_party/sw2-notify-lib/LICENSE), with its own [third-party licenses](third_party/sw2-notify-lib/THIRD_PARTY_LICENSES.md).
- **[kaiHEN](https://github.com/ouncebrew/kaihen)** runs the plugin and manages the others.

## License

[MIT](LICENSE)
