# khtools wiki

`khtools` controls a Switch 2 from your PC, through the kaihen-remote-devtools plugin that runs on the console. To install both, see [Install](../README.md#install).

`kaihen-remote-devtools` is another name for the same command. `khtools --help` prints a summary of every command.

## [Plugins](plugins.md)

```text
khtools list
khtools start|stop|restart|kill <name>
```

Manage kaiHEN plugins and update them from your PC.

## [Files](files.md)

```text
khtools upload <file> <sd-path>
khtools download <sd-path> [dest]
khtools delete <sd-path> [--recursive]
```

Copy files to and from the SD card, or delete them.

## [Screen capture](capture.md)

```text
khtools screenshot [dest]
khtools video start [--60fps]
khtools video stop [dest]
```

Save what the console displays, as a JPEG or an MP4.

## [Controller input](input.md)

```text
khtools input <action>...
khtools input --file <path>
khtools input disconnect
```

Drive the console with the attached Joy-Con 2 or a virtual controller.

## [Memory](memory.md)

```text
khtools memory info <address>
khtools memory read <address> <size> [dest]
khtools memory watch start --address <address> --size <size>
khtools memory watch stop [dest]
```

Read and watch the running application's memory.

## [CPU monitor](monitor.md)

```text
khtools monitor [--interval <ms>] [--duration <ms>]
```

Watch the load of each CPU core.

## [Configuration and scripting](scripting.md)

```text
khtools config address <host>
```

Choose the console, get JSON output and check exit codes.

## [Troubleshooting](troubleshooting.md)

Error messages, the plugin's log, and what to check when the console does not answer.
