# Plugins

[Wiki](README.md) › Plugins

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

```sh
khtools list
```

```text
NAME                    ON SD  STATE    PID
kaihen-remote-devtools  yes    active   218
my-plugin               yes    stopped  -
```

- `unknown` in a column means that the console could not tell.
- `(ambiguous)` after a name means that two entries share it.
- If part of the list is missing or unknown, `list` prints the reason and exits with code 3.

## `start`

Starts a stopped plugin.

```sh
khtools start my-plugin
```

```text
my-plugin is active, PID 231
```

- A running plugin is left as it is, and the command succeeds.

## `stop`

Asks a plugin to close.

```sh
khtools stop my-plugin
```

```text
my-plugin is stopped
```

- kaiHEN ends the plugin at once if it does not handle exit requests.
- A stopped plugin is left as it is, and the command succeeds.
- kaihen-remote-devtools cannot stop itself.

## `restart`

Stops a plugin as `stop` does, then starts the NSO on the SD card.

```sh
khtools restart my-plugin
```

```text
my-plugin is active, PID 232
```

- A stopped plugin is started.
- kaihen-remote-devtools can restart itself. The command waits up to 30 seconds for the new PID.

## `kill`

Ends a plugin at once, with no cleanup.

```sh
khtools kill my-plugin
```

```text
my-plugin is stopped
```

- A stopped plugin is left as it is, and the command succeeds.
- kaihen-remote-devtools cannot kill itself.

## Notifications

A card on the console's screen confirms each change. No card appears during a video recording, or when kaihen-remote-devtools restarts itself.

If a started plugin does not report that it is ready within 5 seconds, `khtools` prints a warning.

## Common tasks

### Update a plugin

[Upload](files.md#upload) the new NSO, then restart the plugin. An upload alone never starts or restarts anything.

```sh
khtools upload my-plugin.nso /kaihen/plugins/my-plugin/ --overwrite
khtools restart my-plugin
```

kaiHEN refuses an incomplete NSO and keeps the running plugin.

### Remove a plugin

End the plugin, then [delete](files.md#delete) its folder. `delete` does not ask for confirmation, so check the path.

```sh
khtools kill my-plugin
khtools delete /kaihen/plugins/my-plugin --recursive
```

### Update kaihen-remote-devtools itself

```sh
khtools upload kaihen-remote-devtools.nso /kaihen/plugins/kaihen-remote-devtools/ --overwrite
khtools restart kaihen-remote-devtools
```

If the new build crashes, put a working NSO back on the SD card from your PC.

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
