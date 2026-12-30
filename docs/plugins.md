# Plugins

[Documentation](README.md) › Plugins

```text
khtools list
khtools start <name>
khtools stop <name>
khtools restart <name>
khtools kill <name>
```

`<name>` is the plugin's folder name in `/kaihen/plugins/` on the SD card. Case is ignored.

## `list`

Shows each plugin, whether it is on the SD card, and whether it runs.

```text
NAME                    ON SD  STATE    PID
kaihen-remote-devtools  yes    active   218
my-plugin               yes    stopped  -
```

`unknown` in a column means that the console could not tell. `(ambiguous)` after a name means that two entries share it. If part of the list is missing or unknown, `list` prints the reason and exits with code 3.

## `start`, `stop`, `restart`, `kill`

| Command | What it does | If already in that state |
| --- | --- | --- |
| `start` | Starts a stopped plugin | Succeeds and changes nothing |
| `stop` | Asks the plugin to close. kaiHEN ends it at once if it does not handle exit requests | Succeeds and changes nothing |
| `restart` | Stops the plugin as `stop` does, then starts the NSO on the SD card | A stopped plugin is started |
| `kill` | Ends the plugin at once, with no cleanup | Succeeds and changes nothing |

A card on the console's screen confirms each change. No card appears during a video recording, or when kaihen-remote-devtools restarts itself.

If a started plugin does not report that it is ready within 5 seconds, `khtools` prints a warning.

## Update a plugin

Send the new NSO, then restart the plugin. An upload alone never starts or restarts anything.

```sh
khtools upload my-plugin.nso /kaihen/plugins/my-plugin/ --overwrite
khtools restart my-plugin
```

kaiHEN refuses an incomplete NSO and keeps the running plugin.

## Remove a plugin

End the plugin first, then delete its folder. `delete` does not ask for confirmation, so check the path.

```sh
khtools kill my-plugin
khtools delete /kaihen/plugins/my-plugin --recursive
```

## Update kaihen-remote-devtools itself

```sh
khtools upload kaihen-remote-devtools.nso /kaihen/plugins/kaihen-remote-devtools/ --overwrite
khtools restart kaihen-remote-devtools
```

`restart` waits up to 30 seconds for the plugin to come back with a new PID.

The plugin cannot `stop` or `kill` itself, because nothing would be left to start it again. If a new build crashes, put a working NSO back on the SD card from your PC.

## Errors

| Code | Meaning |
| --- | --- |
| `unknown_plugin` | No plugin with this name is running or on the SD card |
| `busy` | kaiHEN is busy with another plugin action or a game launch |
| `still_running` | The plugin still runs 5 seconds after being asked to close. Try again, or use `kill` |
| `bad_plugin_file` | The NSO on the SD card is incomplete. Nothing was stopped |
| `plugin_exited` | The plugin exited before it was ready |
| `self_protected` | kaihen-remote-devtools cannot stop or kill itself |
| `unknown_state` | kaiHEN cannot tell which process is this plugin. Restart the console |
| `unknown_result` | The action may or may not have happened. Run `list` before trying again |
