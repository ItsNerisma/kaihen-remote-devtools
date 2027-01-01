# Controller input

[Wiki](README.md) › Controller input

```text
khtools input <action>...
khtools input --file <path>
khtools input disconnect
```

Sends a sequence to a virtual controller on the console.

```sh
khtools input A
khtools input HOME 1000 RIGHT RIGHT A
khtools input ZL+A:500
khtools input hold:ZL A A release:ZL
khtools input LS_UP:1000
```

## Inputs

| Kind | Names |
| --- | --- |
| Buttons | `A` `B` `X` `Y` `L` `R` `ZL` `ZR` `PLUS` `MINUS` `L3` `R3` `HOME` `CAPTURE` |
| D-pad | `UP` `DOWN` `LEFT` `RIGHT` |
| Left stick | `LS_UP` `LS_DOWN` `LS_LEFT` `LS_RIGHT` `LS_UP_LEFT` `LS_UP_RIGHT` `LS_DOWN_LEFT` `LS_DOWN_RIGHT` |
| Right stick | `RS_UP` `RS_DOWN` `RS_LEFT` `RS_RIGHT` `RS_UP_LEFT` `RS_UP_RIGHT` `RS_DOWN_LEFT` `RS_DOWN_RIGHT` |

Names ignore case.

## Actions

| Syntax | What it does |
| --- | --- |
| `A` | Presses for 80 ms |
| `A:500` | Presses for 500 ms |
| `ZL+A` | Presses together. A duration goes at the end and applies to all: `ZL+A:500` |
| `1000` | Waits 1000 ms. Held inputs stay active |
| `hold:ZL` | Keeps the input active until `release:ZL` or the end of the sequence |
| `release:ZL` | Releases a held input |

A 50 ms gap separates two presses that follow each other. A wait replaces the gap.

`hold` and `release` take no time of their own: a sequence needs at least one press or wait.

You cannot combine `UP` with `DOWN`, `LEFT` with `RIGHT`, or two directions of the same stick.

## Sequence files

```sh
khtools input --file navigation.txt
```

Spaces and line breaks separate actions. `#` starts a comment, up to the end of the line.

```text
# Open the second title from the HOME menu
HOME 1000
RIGHT A
```

## Timing and connection

The command answers when the sequence has finished, so a following `screenshot` sees its result. Other commands wait while a sequence runs.

The virtual controller stays connected at rest between commands. Disconnect it when you are done:

```sh
khtools input disconnect
```

It also disconnects when the plugin exits.

## When an application accepts one player only

Some applications accept a single controller. If yours is already connected, the console refuses the virtual one. `khtools` then turns off player 1's controller, takes its place and tells you. It never does so when the virtual controller is accepted.

To use your own controller again, run `khtools input disconnect`, then press one of its buttons. While the virtual controller is connected, the application refuses yours.

If the virtual controller is still refused, the command fails with `input_refused` and sends no input. Turn your controller off yourself, then try again.

## Limits

| Limit | Value |
| --- | --- |
| Duration of one press or wait | 1 to 60,000 ms |
| Duration of a sequence | 60,000 ms |
| State changes in a sequence | 1,024 |
| Sequence file | 64 KiB |

An invalid sequence is rejected before anything is sent. Codes `input_interrupted`, `input_apply_failed` and `input_cleanup_failed` mean that the console may have played only part of the sequence; `khtools` then exits with code 3.
