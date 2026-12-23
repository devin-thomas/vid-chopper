# VidChopper CLI settings

The command-line app has its own settings file so CLI preferences do not mutate or depend on GUI
preferences. The `1.2.0` release keeps this separation on every supported platform.

## Native locations

The file names are stable; the platform adapter chooses the native default root:

| Entry point | Windows | macOS | Linux |
| --- | --- | --- | --- |
| GUI | Existing adjacent `VidChopper.ini` behavior | `~/Library/Application Support/VidChopper/VidChopper.ini` | `$XDG_CONFIG_HOME/VidChopper/VidChopper.ini`, or `~/.config/VidChopper/VidChopper.ini` |
| CLI | Existing adjacent `VidChopperCLI.ini` behavior | Native config root plus `VidChopperCLI.ini` | Native config root plus `VidChopperCLI.ini` |

The current CLI settings API resolves both file names from the selected config boundary and keeps the
paths separate. The default boundary is native on macOS/Linux and adjacent to the executable on Windows.
Use `--config <path>` or its `--config-path <path>` alias to select one explicit CLI settings file, or
use `--portable` for the deterministic sidecar beside the executable. Explicit and portable modes cannot
be combined; an explicit settings file is the sole CLI settings store and does not import GUI settings.

Portable mode is explicit in the approved foundation contract. A portable executable uses a deterministic
sidecar location; a macOS app uses a file beside the outer `.app` bundle or an explicitly supplied
location, never `Contents/`. An explicit or portable path that cannot be created, read, or written is a
visible error. VidChopper must not silently switch to the native location.

## Files and ownership

| File | Owner | Read by default | Written by CLI |
| --- | --- | ---: | ---: |
| `VidChopperCLI.ini` | CLI | When present | Yes |
| `VidChopper.ini` | GUI | Only with `--use-gui-config` | No |

`--use-gui-config` is an explicit import, not a shared-settings mode. The CLI still owns and writes only
`VidChopperCLI.ini`; it never writes `VidChopper.ini`.

The ChapterFile path is the second positional argument in the direct form, not a settings-file path:

```text
VidChopperCLI.exe <input-video> <chapters.json|chapters.yaml> [options]
VidChopperCLI.exe <input-video> --embedded [options]
VidChopperCLI.exe chop <input-video> <chapters.json|chapters.yaml> [options]
```

There are no released `--ffmpeg` or `--ffprobe` flags. Tool paths remain settings-file fields. The
approved settings-boundary flags are `--config <path>`, `--config-path <path>`, and `--portable`.

Examples:

```powershell
& "C:\Tools\VidChopper\VidChopperCLI.exe" `
  "C:\Media\event.mp4" "C:\Media\event.chapters.json" `
  --config "C:\Media\event.cli.ini" --dry-run

& "C:\Tools\VidChopper\VidChopperCLI.exe" `
  "C:\Media\event.mp4" "C:\Media\event.chapters.json" `
  --portable --dry-run
```

## Precedence

Effective settings are resolved from lowest to highest precedence:

1. Built-in defaults from `ExportSettings`.
2. Optional GUI import from `VidChopper.ini`, only when `--use-gui-config` is passed.
3. CLI-owned settings from `VidChopperCLI.ini`.
4. ChapterFile `output` and `encoder` values.
5. Explicit supported CLI flags.

This keeps GUI settings out of normal CLI runs, lets a ChapterFile travel with a chapter plan, and leaves
one-run flags as the final override. Existing Windows settings remain readable, and the existing numeric
meanings of Auto, x264, and HEVC NVENC are not reset by the cross-platform resolver.

Dry runs read settings but never create or write either settings file. A normal run may create the CLI
settings file when it is missing. A settings-write failure is an error, not a reason to fall back silently.

Safe mode (`--non-destructive`) only reads settings, in every run: it never creates the settings file or its
folder. It also ignores a stored overwrite preference and always verifies output durations. See
[CLI safe mode](cli-safe-mode.md).

## Persisted CLI keys

The CLI settings file persists settings the CLI owns independently of a JSON/YAML ChapterFile:

```ini
x264_crf=18
nvenc_cq=22
x264_preset=slow
nvenc_preset=p5
ffmpeg_threads=0
stop_on_first_error=false
```

The compatibility key `preset=<name>` is accepted when reading settings and sets both
`x264_preset` and `nvenc_preset`. Unknown keys are ignored for forward compatibility.

The GUI import recognizes the corresponding `[encoding]`, `[tools]`, `[output]`, and `[execution]`
sections, including encoding values, `ffmpeg`/`ffprobe` paths, output patterns, overwrite mode, manifest
options, and stop-on-first-error.

## CLI flag overrides

The parser currently supports these options and ranges:

| Flag | Value | Meaning |
| --- | --- | --- |
| `--embedded` | none | Explicitly use chapters embedded in the source. |
| `--dry-run` | none | Probe and print the plan without exporting or writing settings. |
| `--config` | path | Use the supplied file as the sole CLI settings store for this run. |
| `--config-path` | path | Alias for `--config`. |
| `--portable` | none | Use the deterministic settings sidecar beside the executable. Cannot be combined with `--config`. |
| `--crf` | `0..51` | Override x264 CRF for this run. It does not select x264. |
| `--cq` | `0..51` | Override NVENC CQ when NVENC is selected. It does not select NVENC. |
| `--preset` | name | Apply the preset to the x264 and NVENC preset fields for this run. |
| `--threads` | `0..255` | Override FFmpeg threads; `0` leaves the FFmpeg default. |
| `--aggregate-json` | path | Write an aggregate JSON manifest. |
| `--aggregate-csv` | path | Write an aggregate CSV manifest. |
| `--stop-on-first-error` | none | Stop batch execution after the first failed item. |
| `--use-gui-config` | none | Explicitly import the GUI settings file. |
| `--non-destructive` | none | Safe mode: create new files only, never write settings, never ask. See [CLI safe mode](cli-safe-mode.md). |
| `--output-directory` | path | Safe mode only: write clips and manifests to this directory. |
| `--execution-id` | id | Safe mode only: name the run; manifest names contain it. |
| `--json` | none | Safe mode only: print one JSON result document on stdout. |
| `--version` | none | Print the installed CLI version. |
| `--help`, `-h` | none | Print the current usage text. |

## Tool paths and FFmpeg versions

The settings keys are `tools.ffmpegPath` and `tools.ffprobePath` when represented as INI sections:

```ini
[tools]
ffmpegPath=/opt/homebrew/bin/ffmpeg
ffprobePath=/opt/homebrew/bin/ffprobe
```

The foundation resolver checks an explicit configured path, then `PATH`, Homebrew locations such as
`/opt/homebrew/bin` and `/usr/local/bin`, and standard Unix locations such as `/usr/local/bin` and
`/usr/bin`. Candidates are normalized and checked once. The selected tool must exist, be executable,
launch `-version` successfully, have a parseable version, and be in the supported range `6.1` through
major `9.x`. Version `6.0` and major `10` or newer are blocked. A supported ffmpeg/ffprobe pair with
different versions continues only with a visible warning containing both paths and versions.

Missing-tool messages identify the exact path and include platform guidance: Homebrew on macOS and the
appropriate apt package on Ubuntu. VidChopper does not auto-install or download FFmpeg.

## Encoder semantics

The persisted values remain stable:

```text
Auto = 0
x264 = 1
HEVC NVENC = 2
```

On the command line and in the MCP server, Auto is x264 on every platform, so the same command makes the same kind of
file on every computer. In the desktop app, Auto is capability-driven: a real minimal encode is the final proof, and an
encoder listing is only an inexpensive prefilter. The app uses HEVC NVENC on Windows and Linux and HEVC VideoToolbox on
Apple Silicon when that encode passes, and x264 otherwise. Through 1.4.0 the encode used a picture smaller than NVENC
accepts, so the app's Auto never chose NVENC.

If the app's hardware test fails, record the reason, resolve to x264 before export, and show the resolved
backend in summaries and manifests where encoder data is present. If an explicit hardware backend
fails, block export with remediation and keep the stored preference unchanged. Do not retry a chapter
after it has started with a hardware backend by silently switching to x264.

`--crf` and `--cq` tune an already selected backend; they never select one. Backend-specific values must
not be interpreted as another backend's values.

## Examples

Windows packaged CLI:

```powershell
& "C:\Tools\VidChopper\VidChopperCLI.exe" `
  "C:\Media\source.mp4" `
  "C:\Media\chapters.json" `
  --use-gui-config --crf 20 --dry-run
```

macOS packaged or source-build CLI:

```sh
./VidChopperCLI \
  "/Volumes/Media/source.mp4" \
  "/Volumes/Media/chapters.yaml" \
  --dry-run
```

The macOS example applies to the standalone 1.2.0 CLI archive. Linux remains a source/CI qualification
environment rather than an end-user distribution or release asset.
