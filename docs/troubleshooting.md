# Troubleshooting

[Documentation](README.md) › Troubleshooting

## `khtools` cannot reach the console

Check the [address](scripting.md#console-address), and that the plugin is running. If the console just woke up, give it up to 30 seconds.

## Connection errors

| Code | Meaning |
| --- | --- |
| `console_unreachable` | No connection. Check the address and the plugin |
| `timeout` | No answer in time. The console may be busy with another command |
| `connection_lost` | The connection dropped, and the operation did not complete |
| `transfer_interrupted` | Data is missing from a transfer |
| `unknown_result` | The connection dropped before the answer. The operation may have succeeded: check before trying again |
| `invalid_response` | Something other than kaihen-remote-devtools answered |

Each command page lists its own errors. See the [index](README.md).

## The plugin's log

For anything else, read the log on the SD card, one file per UTC day:

```text
/switch/kaihen-remote-devtools/logs/YYYY-MM-DD.log
```

If the console still answers, `khtools download` can fetch it.

## The plugin no longer starts

If a new build of kaihen-remote-devtools crashes, put a working NSO back in `/kaihen/plugins/kaihen-remote-devtools/` from your PC.
