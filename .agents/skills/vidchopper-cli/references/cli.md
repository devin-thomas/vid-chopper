# CLI contract

Use this reference for VidChopperCLI 1.4.0 invocation, flags, platform settings, tool discovery, encoder
resolution, folders of videos, and failures. Safe mode (`--non-destructive`) is how an agent runs it.

## Contents

- [Invocation forms](#invocation-forms)
- [Flags](#flags)
- [Safe mode](#safe-mode)
- [Settings and tool discovery](#settings-and-tool-discovery)
- [Encoder resolution](#encoder-resolution)
- [Folders of videos](#folders-of-videos)
- [Platform boundary](#platform-boundary)
- [Exit codes](#exit-codes)
- [Older versions](#older-versions)

## Invocation forms

Use exactly one chapter source:

```text
VidChopperCLI <input-video> <chapters.json|chapters.yaml> --non-destructive [options]
VidChopperCLI <input-video> --embedded --non-destructive [options]
VidChopperCLI chop <input-video> <chapters.json|chapters.yaml> --non-destructive [options]
```

The Windows executable is `VidChopperCLI.exe`. The macOS app contains `VidChopperCLI`; the standalone installer
may expose it as `~/.local/bin/vidchopper`. The direct and `chop` forms behave the same. Use `--embedded` only
for chapters stored inside the video.

Use absolute, quoted paths. PowerShell:

```powershell
& "C:\Tools\VidChopper\VidChopperCLI.exe" `
  "C:\Media\event.mp4" "C:\Media\event.chapters.json" `
  --non-destructive --json
```

macOS:

```sh
~/.local/bin/vidchopper \
  "/Volumes/Media/event.mp4" \
  "/Volumes/Media/event.chapters.json" \
  --non-destructive --json
```

## Flags

| Flag | Value | Behavior |
| --- | --- | --- |
| `--non-destructive` | none | Safe mode: create-only, no confirmation, no settings written. |
| `--output-directory` | path | Write clips and manifests here. Safe mode only. |
| `--execution-id` | id | Name the run: letters, digits and `-`, up to 64 characters. Manifest names contain it. Safe mode only. |
| `--json` | none | Print one JSON result document instead of text. Safe mode only. |
| `--embedded` | none | Use chapters embedded in each input video. |
| `--dry-run` | none | Plan and check every path; create nothing. |
| `--config` | path | Use the file as the sole CLI settings store for this run. |
| `--config-path` | path | Alias for `--config`. |
| `--portable` | none | Use the settings sidecar beside the executable. Do not combine with `--config`. |
| `--crf` | `0..51` | Override x264 CRF for this run. Does not select x264. |
| `--cq` | `0..51` | Override NVENC CQ when NVENC is selected. Does not select NVENC. |
| `--preset` | name | Override the encoder preset. Does not select a backend. |
| `--threads` | `0..255` | Override ffmpeg threads; `0` is the ffmpeg default. |
| `--aggregate-json` | path | Write one run-level JSON manifest at exactly this new path. |
| `--aggregate-csv` | path | Write one run-level CSV manifest at exactly this new path. |
| `--stop-on-first-error` | none | Stop a batch after the first failed item. |
| `--use-gui-config` | none | Read GUI settings before CLI settings. They are only read. |
| `--version` | none | Print `VidChopperCLI <version>`. |
| `--help` | none | Print help; `-h` is the short form. |

There is no `--ffmpeg`, `--ffprobe` or overwrite-choosing flag. Tool paths are settings fields. Safe mode
rejects `-y`, `--yes`, `--overwrite`, `--overwrite-mode`, `--force`, `--replace`, `--skip-existing`, `--rename`,
`--no-confirm` and `--confirm`.

## Safe mode

`--non-destructive` applies the same create-only policy as the MCP server.

- Every output path is checked, and reserved across processes, before ffmpeg starts. If any path is taken, the run
  changes nothing and lists each collision with its path and reason.
- Clips are encoded in a private staging folder beside the destination, checked there, and published with an
  operating-system no-replace operation. ffmpeg never opens a final path.
- Clip durations are always verified, whatever the stored settings say.
- A stored overwrite preference is ignored; the result shows it as `policy.inherited_overwrite_preference`.
- Per-Job manifests are named `vidchopper-manifest-<execution id>-<job number>.json` (and `.csv` when enabled) in
  the job's output folder. Read the exact paths from the result.
- The same `--execution-id` on a dry run and the real run gives the same manifest names.

Collision reasons: `target-exists`, `input-alias`, `duplicate-planned-path`, `reserved-by-other-run`,
`parent-not-directory`, `inaccessible`, and `late-publication` (the path appeared during the run and was left
untouched).

JSON result fields: `schema_version`, `ok`, `exit_code`, `warnings`, `error` (`code`, `message`, `retryable`,
`details`), and `data` with `mode`, `status` (`succeeded`, `failed`, `planned`, `collision`, `rejected`),
`execution_id`, `policy`, `jobs[]` (each with `source`, `output_directory`, `encoder`, `clips[]`), `artifacts[]`,
`summary`, `media_paths`, `manifest_paths` and `skipped_sources[]`. A clip has `chapter`, `name`, `start_ms`,
`end_ms`, `expected_duration_ms`, `path`, `state` (`planned`, `collision`, `created`, `failed`, `not_created`) and,
after a run, `verified` and `actual_duration_ms`.

Error codes: `INVALID_ARGUMENT`, `INVALID_CHAPTER_SOURCE`, `SOURCE_NOT_FOUND`, `OUTPUT_PLAN_REJECTED` (exit 1),
`OUTPUT_COLLISION` (exit 1, or 2 when the path appeared mid-run), `OUTPUT_NOT_ADMITTED` (1), `PROBE_FAILED` and
`TOOL_UNAVAILABLE` (3), `EXPORT_FAILED`, `VERIFICATION_FAILED` and `MANIFEST_WRITE_FAILED` (2).

The guarantee holds for ordinary operating-system and file-system conditions. A GUI or ordinary CLI run can
still overwrite its own outputs later; safe mode cannot constrain other programs.

## Settings and tool discovery

Settings location:

- Windows default: `VidChopperCLI.ini` beside the executable.
- macOS default: `~/Library/Application Support/VidChopper/VidChopperCLI.ini`.
- `--config` and `--config-path` select one explicit file. `--portable` selects the sidecar. Do not combine them.

Precedence, lowest to highest: built-in CLI defaults, GUI settings (only with `--use-gui-config`),
`VidChopperCLI.ini`, ChapterFile `output` and `encoder` fields, command-line flags, then the fixed safe-mode
policy. Safe mode only reads the settings file, so a first run on a new computer leaves no file behind.

FFmpeg and ffprobe are external. VidChopper supports 6.1 through 9.x. Discovery uses configured paths, `PATH`,
Homebrew locations on macOS, and standard Unix locations. The program must exist, launch `-version`, report a
supported version and match its kind. VidChopper never downloads or installs them.

## Encoder resolution

- Windows Auto uses HEVC NVENC only after its real capability encode passes; otherwise x264.
- Apple Silicon macOS Auto uses HEVC VideoToolbox only after its real capability encode passes; otherwise x264.
- An explicitly chosen hardware encoder that fails blocks the export. It is never replaced by x264 mid-run.
- `--crf`, `--cq` and `--preset` tune the encoder; they do not choose it.

The result's `encoder` shows what was used.

## Folders of videos

Take the whole folder into account before choosing a mode. The supported modes are:

- N videos with one shared ChapterFile;
- N videos with N ChapterFiles in another folder, paired by exact file-name stem; or
- a video or folder with `--embedded`.

Video extensions are `.mp4`, `.mkv` and `.mov`; ChapterFile extensions are `.json`, `.yaml` and `.yml`. The CLI
rejects 1:N, duplicate stems, missing pairs, orphan ChapterFiles and partial scans. With `--embedded` it skips
videos that have no chapters and lists them in `data.skipped_sources[]`; tell the user which were skipped.

## Platform boundary

VidChopperCLI is published for Windows 10/11 x64, macOS 15 or newer on Apple Silicon and, from version 1.5.0,
Ubuntu 24.04 and 26.04 on x86-64. Intel macOS and Linux arm64 packages are not part of the release. On Ubuntu the
`.deb` package installs `vidchopper` and `vidchopper-mcp` for every user, and the command-line archive's `install.sh`
places them in `~/.local/bin` without `sudo`. The AppImage holds the desktop app only. The macOS app and CLI are ad-hoc signed, not notarized: a browser download
may need the one-app approval in System Settings, Privacy and Security. Never disable Gatekeeper or remove
quarantine metadata. The standalone installer places `~/.local/bin/vidchopper` without `sudo` and does not edit
shell startup files.

## Exit codes

| Code | Meaning |
| ---: | --- |
| `0` | Success. For a dry run: the plan is valid and no path collides. |
| `1` | Rejected before any work: usage, input, ChapterFile, or a collision. |
| `2` | Failed after work started: ffmpeg, verification, a path that appeared mid-run, or a manifest write. Published clips are kept. |
| `3` | ffprobe or ffmpeg is missing or cannot start. |

The exit code alone is not a success claim. Read `data.status` and the clip states.

## Older versions

A program older than 1.4.0 has no `--non-destructive`, `--output-directory`, `--execution-id` or `--json`. Its
ordinary run overwrites existing files by default. Never pass it those flags, and do not describe it as
non-destructive. The unchanged 1.2.0 skill is at `https://vidchopper.app/agents/vidchopper-cli/v1.2.0/SKILL.md`.
