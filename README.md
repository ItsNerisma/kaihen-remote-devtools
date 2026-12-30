<div align="center">

# kaiHEN-remote-devtools

**Minimal remote devtools to ease the development on Switch 2**

[Install](#install) · [Everyday use](#everyday-use) · [Documentation](docs/README.md) · [Troubleshooting](#troubleshooting) · [Build](#build-from-source) · [Credits](#credits)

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
   npm install -g https://github.com/ItsNerisma/kaihen-remote-devtools/releases/download/v0.4.0/kaihen-remote-devtools-0.4.0.tgz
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

Update a plugin and read its log:

```sh
khtools upload my-plugin.nso /kaihen/plugins/my-plugin/ --overwrite
khtools restart my-plugin
khtools download /switch/my-plugin/logs/2026-12-27.log
```

Show what happens on the screen:

```sh
khtools screenshot
khtools video start
khtools video stop my-video.mp4
```

Drive the console without touching a controller:

```sh
khtools input HOME 1000 RIGHT RIGHT A
```

## Documentation

The [documentation](docs/README.md) gives the syntax, limits and errors of each command.

| Page | What you can do |
| --- | --- |
| [Plugins](docs/plugins.md) | List, start, stop, restart and update plugins |
| [Files](docs/files.md) | Upload, download and delete files on the SD card |
| [Screen capture](docs/capture.md) | Take screenshots and record videos (videos need FFmpeg) |
| [Controller input](docs/input.md) | Send button and stick sequences |
| [Memory](docs/memory.md) | Read and watch the running application's memory |
| [CPU monitor](docs/monitor.md) | Watch the load of each CPU core |
| [Configuration and scripting](docs/scripting.md) | Choose the console, get JSON output, check exit codes |

## Troubleshooting

**`khtools` cannot reach the console.** Check the address, and that the plugin is running. If the console just woke up, give it up to 30 seconds.

For anything else, see [Troubleshooting](docs/troubleshooting.md).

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
