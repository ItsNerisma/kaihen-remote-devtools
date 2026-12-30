# khtools wiki

`khtools` controls a Switch 2 from your PC, through the kaihen-remote-devtools plugin that runs on the console. To install both, see [Install](../README.md#install).

`kaihen-remote-devtools` is another name for the same command. `khtools --help` prints a summary of every command.

## Plugins

```text
khtools list
khtools start|stop|restart|kill <name>
```

Manage kaiHEN plugins and update them from your PC.

→ [Plugins](plugins.md)

## Files

```text
khtools upload <file> <sd-path>
khtools download <sd-path> [dest]
khtools delete <sd-path> [--recursive]
```

Copy files to and from the SD card, or delete them.

→ [Files](files.md)

## Screen capture

```text
khtools screenshot [dest]
khtools video start [--60fps]
khtools video stop [dest]
```

Save what the console displays, as a JPEG or an MP4.

→ [Screen capture](capture.md)

## Controller input

```text
khtools input <action>...
khtools input --file <path>
khtools input disconnect
```

Drive the console with a virtual controller.

→ [Controller input](input.md)

## Memory

```text
khtools memory info <address>
khtools memory read <address> <size> [dest]
khtools memory watch start --address <address> --size <size>
khtools memory watch stop [dest]
```

Read and watch the running application's memory.

→ [Memory](memory.md)

## CPU monitor

```text
khtools monitor [--interval <ms>] [--duration <ms>]
```

Watch the load of each CPU core.

→ [CPU monitor](monitor.md)

## Configuration and scripting

```text
khtools config address <host>
```

Choose the console, get JSON output and check exit codes.

→ [Configuration and scripting](scripting.md)

## Troubleshooting

Error messages, the plugin's log, and what to check when the console does not answer.

→ [Troubleshooting](troubleshooting.md)
