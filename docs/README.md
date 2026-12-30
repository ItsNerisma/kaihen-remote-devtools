# khtools documentation

`khtools` controls a Switch 2 from your PC, through the kaihen-remote-devtools plugin that runs on the console. To install both, see [Install](../README.md#install).

`kaihen-remote-devtools` is another name for the same command.

## Commands

| Page | Commands | Use it to |
| --- | --- | --- |
| [Plugins](plugins.md) | `list`, `start`, `stop`, `restart`, `kill` | Manage kaiHEN plugins and update them |
| [Files](files.md) | `upload`, `download`, `delete` | Work with files on the SD card |
| [Screen capture](capture.md) | `screenshot`, `video` | Save what the console displays |
| [Controller input](input.md) | `input` | Drive the console with a virtual controller |
| [Memory](memory.md) | `memory` | Read the running application's memory |
| [CPU monitor](monitor.md) | `monitor` | Watch the load of each CPU core |

## Reference

- [Configuration and scripting](scripting.md): console address, common options, JSON output, exit codes
- [Troubleshooting](troubleshooting.md): error messages and what to check

`khtools --help` prints a summary of every command.
