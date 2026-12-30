# CPU monitor

[Documentation](README.md) › CPU monitor

```text
khtools monitor [--interval <ms>] [--duration <ms>] [--jsonl]
```

Shows the load of each CPU core available to the plugin, until Ctrl-C or the end of `--duration`.

```sh
khtools monitor
khtools monitor --interval 500 --duration 5000 --jsonl
```

| Option | Range | Default |
| --- | --- | --- |
| `--interval` | 100 to 60,000 ms | 500 ms |
| `--duration` | 1 to 2,147,483,647 ms | until Ctrl-C |
| `--jsonl` | one JSON object per sample | text |

`--json` has the same effect as `--jsonl`.

## Output

The values below are an example.

```text
CPU  t=512 ms  average 31.5%
  core 0:  42.0%  [########............]
  core 1:  21.0%  [####................]
  core 2: unavailable
```

A core shown as `unavailable` was not measured. Its load is `null` in JSON, not zero. The average covers the measured cores only.

## Requirements

Monitoring needs kaiHEN 1.0.0 or later, and its all-core plugin runtime to report every core. A plugin on the single-core fallback reports only the cores it can sample.

## Errors

| Code | Meaning |
| --- | --- |
| `cpu_unavailable` | No core can be sampled on this console |
| `cpu_failed` | Sampling failed. The message gives the reason |
