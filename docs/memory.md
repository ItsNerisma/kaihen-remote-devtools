# Memory

[Documentation](README.md) › Memory

```text
khtools memory info <address>
khtools memory read <address> <size> [dest] [--overwrite]
khtools memory watch start --address <address> --size <size> [--interval <ms>]
khtools memory watch stop [dest] [--overwrite]
```

These commands read the running application's code and data through kaiHEN. They never write to its memory.

## Requirements

The application needs an `ldr:ro` session, as games do while kaiHEN's attach module is on. **Heap memory is not readable.**

Addresses and sizes are decimal, or hexadecimal with the `0x` prefix.

## `memory info`

Shows the memory region that contains an address.

```sh
khtools memory info 0x0A804120
```

```text
Address    : <the address you asked about>
Region     : <first address> - <last address>
Size       : <size> bytes
Type       : <region type, such as CodeStatic>
Permissions: <r, w, x or ->
Readable   : <yes or no>
```

With `--json`, addresses and sizes are strings, so that 64-bit values keep their precision.

## `memory read`

Reads exactly `<size>` bytes. The range must stay within one readable region.

```sh
khtools memory read 0x0A804120 64                # hexdump
khtools memory read 0x0A804120 4096 player.bin   # binary file
```

| Output | Maximum size |
| --- | --- |
| Hexdump on the terminal | 256 bytes |
| File | 4 MiB |

The offsets on the left of a hexdump count from `<address>`. A file is saved only if every byte arrived.

## `memory watch`

Samples a small range while you reproduce something on the console.

```sh
khtools memory watch start --address 0x0A804120 --size 16 --interval 250
# reproduce the change on the console
khtools memory watch stop changes.jsonl
```

| Option | Range | Default |
| --- | --- | --- |
| `--size` | 1 to 65,536 bytes | required |
| `--interval` | 100 to 60,000 ms | 500 ms |

`start` returns after a first successful read, and a background process keeps sampling on the PC. The interval counts from the end of one read to the start of the next. Only one watch can exist at a time.

`stop` saves the samples as JSON Lines, one per line:

```json
{"t_ms":253,"address":"0xa804120","size":16,"hex":"<32 hexadecimal digits>"}
```

It also prints the number of samples and the bytes that differ **between the first and the last sample**, up to 16 of them. A byte that changed and then changed back is only visible in the file.

Samples are not an atomic snapshot: the application keeps running while it is read.

If the console stops answering during a watch, `stop` saves the samples already received and exits with code 3.

## FS heap

The `fs-heap` command is disabled and fails with `fs_heap_disabled`: kaiHEN 1.0.0 cannot read the FS heap.

## Errors

| Code | Meaning |
| --- | --- |
| `memory_no_application` | No application is running |
| `memory_unavailable` | The console cannot give access to application memory |
| `memory_unmapped` | The address is not mapped |
| `memory_not_readable` | The region cannot be read, such as the heap |
| `memory_invalid_range` | The range crosses a region boundary |
| `memory_watch_running` | A watch is running or not saved yet |
| `no_memory_watch` | There is no watch to stop |
