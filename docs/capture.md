# Screen capture

[Documentation](README.md) › Screen capture

```text
khtools screenshot [dest] [--overwrite]
khtools video start [--60fps]
khtools video stop [dest] [--overwrite]
```

Captures go straight to the PC. Nothing is added to the console's Album.

## `screenshot`

Saves the screen as a 1080p JPEG, from a game or from the HOME menu.

```sh
khtools screenshot
khtools screenshot menu.jpg
```

Without `dest`, the file is named like `screenshot-20261229-094500.jpg` and lands in the current folder.

Overlays are included. The cards of `khtools` close before the capture, unless another plugin is drawing them.

## `video`

Video needs [FFmpeg](https://ffmpeg.org/download.html) on the PC.

```sh
khtools video start
# do what you want to show
khtools video stop my-video.mp4
```

| Mode | Resolution | Frame rate |
| --- | --- | --- |
| default | 1080p | 30 FPS |
| `--60fps` | 720p | 60 FPS |

The video has no sound. Without `dest`, the file is named like `video-20261229-094500.mp4`.

### While you record

- A background process receives the video, so you can close the terminal.
- Other commands still work, except `screenshot`.
- The cards of `khtools` do not appear.
- Only one recording can exist at a time. Run `video stop` before starting another.

### If something goes wrong

- If the connection is lost, `video stop` saves what arrived before and exits with code 3.
- If FFmpeg fails, the recording is kept. Run `video stop` again.

The recording waits in `~/.local/state/kaihen-remote-devtools/video/` (under `XDG_STATE_HOME` if it is set) until `video stop` saves it.

## Errors

| Code | Meaning |
| --- | --- |
| `ffmpeg_missing` | Install FFmpeg, and check that `ffmpeg -version` works in the same terminal |
| `ffmpeg_failed` | FFmpeg could not create the MP4. The recording is kept |
| `video_running` | A video is recording or not saved yet |
| `no_video` | There is nothing to stop or save |
| `capture_failed` | The console could not capture its screen |
| `file_exists` | The destination exists. Add `--overwrite` |
