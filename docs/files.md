# Files

[Documentation](README.md) › Files

```text
khtools upload <file> <sd-path> [--overwrite]
khtools download <sd-path> [dest] [--overwrite]
khtools delete <sd-path> [--recursive]
```

Transfers take one file at a time.

## `upload`

Copies a file from the PC to the SD card.

```sh
khtools upload config.ini /switch/my-app/              # keeps the name config.ini
khtools upload config.ini /switch/my-app/settings.ini  # renames it
```

- End `<sd-path>` with `/` to keep the file's name.
- Missing folders are created.
- An existing file is replaced only with `--overwrite`. It stays intact until the whole new file is on the SD card.
- The file must be smaller than 4 GiB.

## `download`

Copies a file from the SD card to the PC.

```sh
khtools download /switch/my-plugin/logs/2026-12-27.log
khtools download /switch/my-app/settings.ini backup.ini
```

`dest` is a file or an existing folder. Without it, the file lands in the current folder. An existing file is replaced only with `--overwrite`.

## `delete`

Removes a file or an empty folder, **without asking for confirmation**. With `--recursive` (or `-r`), removes a folder and everything in it.

```sh
khtools delete /switch/my-app/settings.ini
khtools delete /switch/my-app --recursive
```

If a recursive delete fails partway, some files may already be gone.

## Paths

`<sd-path>` is absolute, such as `/switch/file.txt`. The console refuses:

- names that contain `\ : * ? " < > |`, or that end with a dot or a space;
- names longer than 240 characters, and paths longer than 700;
- for `upload` and `delete`, anything in `/Nintendo`;
- for `upload` and `delete`, names that end with `.kdt-part` or `.kdt-old`, which the plugin uses during a transfer.

## Errors

| Code | Meaning |
| --- | --- |
| `file_not_found` | No such file on the SD card |
| `file_exists` | The destination exists. Add `--overwrite` |
| `is_a_folder` | The path names a folder where a file is needed |
| `folder_not_empty` | Add `--recursive` to delete the folder and its content |
| `forbidden_path` | This path cannot be changed |
| `invalid_path` | The path breaks one of the [rules above](#paths) |
| `file_in_use` | Another program on the console has the file open |
| `no_space` | Not enough free space, on the SD card or on the PC |
| `delete_incomplete` | The folder was only partly deleted |
