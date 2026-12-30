# Configuration and scripting

[Documentation](README.md) › Configuration and scripting

## Console address

`khtools` takes the first address it finds:

1. `--console <host[:port]>`, for one command;
2. the `KAIHEN_CONSOLE` environment variable, for a whole script;
3. the saved address.

```sh
khtools config address 192.168.1.20
```

The address is saved in `~/.config/kaihen-remote-devtools/config.json` (under `XDG_CONFIG_HOME` if it is set). The default port is 8888.

> [!WARNING]
> The plugin has no password. Anyone on your network can control the console, so only use it on a network you trust.

## Common options

| Option | What it does |
| --- | --- |
| `--console <host[:port]>` | Uses another console for this command |
| `--json` | Writes the result as JSON on standard output |
| `--overwrite` | Replaces an existing destination file |
| `-h`, `--help` | Shows the help |

## JSON output

With `--json`, most results carry `"ok": true`. A failure writes this object on standard output, and the message on standard error:

```json
{"ok":false,"error":{"code":"file_not_found","message":"No such file on the SD card."}}
```

Test `error.code` in scripts: messages can change. An incomplete result, such as a partial `list`, has `"ok": false` without `error`.

## Exit codes

| Code | Meaning |
| --- | --- |
| `0` | Done, or already in the state you asked for |
| `1` | Failed |
| `2` | Incorrect usage |
| `3` | Incomplete or unknown result: check before trying again |

## One command at a time

The console handles one command at a time, so a long transfer delays the others. A video does not.
