# VidChopper

VidChopper is a local desktop application for turning one source video into chapter clips with `ffmpeg`. It is built in modern C++ on Qt 6 Widgets, with fast native execution, a dark-first interface, GPU-aware encoder selection, and a testable core that stays usable even when the full Qt SDK is not installed locally.

The same engine runs from the command line (`VidChopperCLI`) and from an MCP server (`VidChopperMCP`), so a local agent such as Claude Code, Claude Desktop or Codex can cut videos on your computer without the desktop app. When the app is open, the agent can edit the chapters in its window while you watch and edit along.

## 2.0.0 Release Boundary

`2.0.0` is a Windows 10/11 x64, Apple Silicon macOS and Ubuntu x86-64 release. Agents can edit the chapters of the open window while the person watches ([live editing](docs/live-editing.md)). The MCP tool contract is version 2, because `start_export` now exports in the open window when it shows the same chapters. The existing commands and the ChapterFile format are the same as in 1.5.0. It publishes a Windows ZIP, a macOS DMG and Mac CLI archive, a Linux `.deb`, AppImage and CLI archive, and adjacent checksums after the exact packages pass the local verification, the packaged-archive checks on each platform and the agent qualification runs recorded in the release evidence. Intel Macs and Linux on arm64 are not qualified.

`v2.0.0` is the current stable release. See the [2.0.0 support matrix](docs/support-matrix.md), [macOS installation guide](docs/local-macos-install.md), [Linux installation guide](docs/local-linux-install.md), and [release evidence record](docs/2.0.0-release-evidence.md) for the exact boundary and the checks that ran.

## Apple Silicon macOS Download

Download the stable [Apple Silicon DMG](https://github.com/devin-thomas/vid-chopper/releases/download/v2.0.0/VidChopper-2.0.0-macos-arm64.dmg) or [standalone Mac CLI archive](https://github.com/devin-thomas/vid-chopper/releases/download/v2.0.0/VidChopper-2.0.0-macos-arm64-cli.tar.gz). The [macOS installation guide](docs/local-macos-install.md) covers checksum verification, the per-app Gatekeeper approval flow, and optional no-sudo CLI installation. `ffmpeg` and `ffprobe` remain separate local dependencies.

The app bundle holds `VidChopperCLI` and `VidChopperMCP` next to the app in `VidChopper.app/Contents/MacOS`. The standalone archive holds the same two programs and `Install CLI.command`, which installs them as `~/.local/bin/vidchopper` and `~/.local/bin/vidchopper-mcp` without `sudo`.

## Linux Download

On Ubuntu 24.04 or 26.04 (x86-64), download the [`.deb` package](https://github.com/devin-thomas/vid-chopper/releases/download/v2.0.0/VidChopper-2.0.0-linux-x64.deb) and run `sudo apt install ./VidChopper-2.0.0-linux-x64.deb` in the same folder. It installs the app, `vidchopper`, `vidchopper-mcp`, the agent skills and Ubuntu's FFmpeg. There is also an [AppImage](https://github.com/devin-thomas/vid-chopper/releases/download/v2.0.0/VidChopper-2.0.0-linux-x64.AppImage) with the app only, and a [command-line archive](https://github.com/devin-thomas/vid-chopper/releases/download/v2.0.0/VidChopper-2.0.0-linux-x64-cli.tar.gz). The [Linux installation guide](docs/local-linux-install.md) covers all three.

## Windows Download

If you want to run VidChopper on Windows 10/11 x64 without building from source, use the stable `v2.0.0` GitHub release zip:

- [Download the `v2.0.0` Windows x64 release zip](https://github.com/devin-thomas/vid-chopper/releases/download/v2.0.0/VidChopper-2.0.0-windows-x64.zip)
- [Browse all GitHub releases](https://github.com/devin-thomas/vid-chopper/releases)
- [Open the canonical documentation](https://vidchopper.app/docs)

The release zip is a portable build that includes `VidChopper.exe`, `VidChopperCLI.exe`,
`VidChopperMCP.exe`, `vidchopper-install.json`, the three agent skills under `skills`, `yaml-cpp.dll`, the required Qt runtime files, and the Microsoft Visual C++ runtime. It does **not**
bundle `ffmpeg` or `ffprobe`, so those still need to be on `PATH` or chosen in the app under
**File > Settings > FFmpeg**.

### Quick Start

1. Download and unzip `VidChopper-2.0.0-windows-x64.zip`.
2. Launch `VidChopper.exe`.
3. Install `ffmpeg` and `ffprobe` separately, or choose their locations in the app under **File > Settings > FFmpeg**.
4. To let a local agent use VidChopper, open **Help > Connect an agent** in the app, or run `VidChopperCLI.exe agent status` and follow [Connect an agent](#connect-an-agent).

## Project Status - 2.0.0 Stable

The 2.0.0 documentation and evidence boundary covers:

- Cumulative Windows 10/11 x64 and Apple Silicon macOS packages built from one set of compiled sources
- A Qt 6 desktop shell for loading a video, importing embedded chapters, editing chapter timing and names, choosing output locations, and exporting clips
- A C++ core library for chapter validation, timestamp parsing and formatting, file naming, output planning, and `ffmpeg` command construction
- `VidChopperCLI`, with a create-only safe mode (`--non-destructive`) for agents and scripts
- `VidChopperMCP`, a stdio MCP server with 20 tools, and an `agent` command that registers it with Claude Code, Claude Desktop or Codex
- Three agent skills (`vidchopper`, `vidchopper-cli`, `vidchopper-mcp`) in every package and at `https://vidchopper.app/agents/`
- Cross-platform source and CI contracts for native configuration, external FFmpeg/ffprobe tools, and backend-neutral encoder resolution
- In the app, automatic preference for HEVC NVENC on Windows/Linux and HEVC VideoToolbox on Apple Silicon only after a usable capability test, with x264 as the universal fallback
- A staged test suite split into fast unit-level coverage and slower `ffmpeg` integration coverage
- A Vite + React + TypeScript + Tailwind site in `docs/` for the canonical product, release, and CLI documentation surface, published to `vidchopper.app` through Cloudflare Pages

The stable `v2.0.0` release ships the GUI, the CLI and the MCP server on one shared cross-platform probe/export engine,
packages `VidChopperCLI.exe` and `VidChopperMCP.exe` beside the Windows GUI, and keeps the Apple Silicon DMG and standalone CLI archive.
Its exact packages passed the local verification and the agent qualification runs recorded in the release evidence.
Linear's
[vid-chopper project](https://linear.app/devin-main/project/vid-chopper-d0e76dad962c) is the
authoritative roadmap; repository progress documents are dated snapshots.

## Key Features

- Load a local video and probe it with `ffprobe`
- Start from embedded chapter metadata when present, or generate an evenly distributed starter layout with a default of six chapters
- Work together with an agent in the open window: its edits appear at once, stale edits are refused, and one Undo takes back a whole agent step
- See the frames on both sides of every cut, drag a cut along the filmstrip, or step it one frame at a time
- Edit chapter names and times in the chapter list, split or remove chapters, and undo any edit
- Open a JSON or YAML ChapterFile in the app, and save the current chapters as JSON
- Work in either millisecond timestamps (`HH:MM:SS.mmm`) or frame timestamps (`HH:MM:SS:FF`)
- Enforce a 255 chapter maximum and a one-second minimum chapter length
- Default export folder generation beside the source file, with manual override support
- Export clips one after another with progress for each clip, and continue a cancelled or failed export with only the clips that are left
- Optional check of every finished clip's length
- Settings for encoding, naming, container choice, seek mode, manifest output, metadata handling, and tool paths
- Checked settings persistence: malformed or out-of-range values fall back to documented UI defaults with a log diagnostic, and write failures remain visible instead of appearing successful
- Always-dark interface without exposing theme switching
- An optional **Connect an agent** window (Help menu) that shows whether the server and FFmpeg are found, shows each client change before making it, and adds or removes only the `vidchopper` entry
- A command-line safe mode that never overwrites, replaces, skips or renames anything that exists and reports a taken path before any work starts
- An MCP server whose exports are create-only: no tool can overwrite or delete a file, and the server opens no network port

## Command Line

`VidChopperCLI` runs the same probe, plan and export engine as the desktop app. On a Mac where `Install CLI.command`
has run, the command is `vidchopper`.

```text
VidChopperCLI <input-video> <chapters.json|chapters.yaml> [options]
VidChopperCLI <input-video> --embedded [options]
VidChopperCLI chop <input-video> <chapters.json|chapters.yaml> [options]
VidChopperCLI live list|open|show|edit|undo|select|output|export|cancel|frames
VidChopperCLI agent status|register|unregister|manifest
```

`live` edits the chapters of an open VidChopper window and prints JSON. [Live editing](docs/live-editing.md) has its rules,
and `VidChopperCLI live --help` its options.

Add `--non-destructive` when an agent or a script runs the export. Safe mode creates new files only: nothing that
exists is overwritten, replaced, skipped or renamed, no settings file is written, and nothing asks for confirmation.
Every output path is checked before FFmpeg starts, and a path that is already taken stops the run with exit code 1
before anything is created.

```sh
vidchopper talk.mp4 talk.chapters.json --non-destructive --dry-run --output-directory talk-clips
vidchopper talk.mp4 talk.chapters.json --non-destructive --output-directory talk-clips --json
```

```powershell
& "C:\Tools\VidChopper\VidChopperCLI.exe" "C:\Media\talk.mp4" "C:\Media\talk.chapters.json" --non-destructive --dry-run --output-directory "C:\Media\talk-clips"
```

| Safe mode flag | Meaning |
| --- | --- |
| `--non-destructive` | Turn on safe mode. |
| `--output-directory <path>` | Write clips and manifests to this folder instead of the ChapterFile's `output.folder`. |
| `--execution-id <id>` | Name the run (letters, digits and `-`, up to 64 characters). Manifest file names contain it. |
| `--json` | Print one JSON result on stdout instead of text. |

Exit codes are `0` done, `1` rejected before any work (a bad argument or a collision), `2` failed after work started
(clips already published are kept and listed) and `3` FFmpeg or ffprobe missing or unusable. Options that ask for
the opposite, such as `--overwrite`, `--force` or `-y`, are rejected in safe mode. Without `--non-destructive` the
command line behaves as in 1.2.0. [CLI safe mode](docs/cli-safe-mode.md) lists every field of the JSON result and
every error code.

## MCP Server

`VidChopperMCP` is a native MCP server over stdio. It opens no network port, needs no desktop app, and no tool can
overwrite or delete a file. Run `VidChopperMCP --describe` to print its tool list.

| Tool | What it does |
| --- | --- |
| `get_capabilities` | Reports the version, whether FFmpeg and ffprobe are ready, the encoders and the limits. Call it first. |
| `probe_video` | Reads a video's duration, frame rate, streams and embedded chapters. |
| `read_chapter_file` | Reads and checks an existing ChapterFile. |
| `generate_chapters` | Splits a video into N equal chapters without writing anything. |
| `validate_chapters` | Checks chapters against a video without exporting. |
| `save_chapter_file` | Writes chapters to a new ChapterFile. |
| `plan_export` | Previews the clips, paths and manifests of an export without creating anything. |
| `get_window` | Reads the open VidChopper window: its video, chapters, revision and export. |
| `open_in_window` | Opens a video in the window, and starts the app when it is not running. |
| `edit_chapters` | Changes chapters in the window. The person sees it at once and can undo it in one step. |
| `undo_edit` | Takes back the agent's own latest edit. |
| `show_chapter` | Shows the person a chapter in the window. |
| `set_window_output` | Chooses the folder and format for this window. |
| `get_frames` | Returns frames as pictures, for example on both sides of a cut. |
| `start_export` | Starts an export and returns a `run_id`. It runs in the open window when that shows the same chapters, and in the background otherwise. |
| `list_export_jobs` | Lists this session's export runs with their state and progress. |
| `get_export_status` | Follows one run: state, progress and the clip being encoded. |
| `cancel_export` | Stops a run. Clips already published are kept. |
| `get_export_result` | Lists every clip and manifest a run created, with collisions and errors. |
| `verify_outputs` | Probes each finished clip again and compares its length with the plan. |

## Connect an Agent

`VidChopperCLI` and `VidChopperMCP` both accept the `agent` command. It finds the installed VidChopper, checks that
the MCP server starts, and adds one `vidchopper` entry to Claude Code, Claude Desktop or Codex for the current user.

```sh
vidchopper agent status
vidchopper agent register --client claude-code --dry-run
vidchopper agent register --client claude-code
```

`--client` takes `claude-code`, `claude-desktop` or `codex`. `--dry-run` prints the exact command or file diff and
changes nothing. Registering twice changes nothing, and `agent unregister --client <name>` removes only VidChopper's
entry. Open a new session afterwards (quit and reopen Claude Desktop) so the client loads the server. The desktop
app's **Help > Connect an agent** window does the same and shows each change before making it. [Agent
connection](docs/agent-connection.md) covers discovery, the install manifest and each client.

## Contributing

Before writing code, read [`CODING_STYLE.md`](CODING_STYLE.md) — the repository's coding-style and
engineering guide. It is the source of truth for conventions (trailing return types, project type
aliases, designated initializers, aggressive `const`/`constexpr`, modern C++20 idioms, the Qt-free
core boundary, the hand-rolled test harness, and the `clang-format`/`clang-tidy` gates) and is
expected to be followed rigorously.

Use [`GLOSSARY.md`](GLOSSARY.md) for canonical domain vocabulary and the
[architecture decision record index](knowledge/architecture/decisions/README.md) for accepted system
boundaries and rationale. The
[shared engine and Qt boundary guide](docs/shared-engine-boundary-guide.md) is the implementation
contract for the stable `1.0.0` convergence. The preserved CLI architecture PDF is historical; its
[Markdown companion](docs/vidchopper_cli_architecture_plan.md) points to the current sources of truth.

For the broader project handoff, workflow notes, feature-progress tracking, and future-agent guidance,
start with [`knowledge/README.md`](knowledge/README.md).

## Build and Test From Source

### Source Build Prerequisites

- Windows 10/11 x64, macOS arm64, or Ubuntu x86-64 for the corresponding source/CI lane
- C++20-capable MSVC, Clang, or GCC toolchain
- CMake 3.28+
- vcpkg with the repository's pinned `nlohmann-json` and `yaml-cpp` manifest dependencies
- `ffmpeg` and `ffprobe` on `PATH`, or paths configured through the settings boundary described in [`docs/cli-settings.md`](docs/cli-settings.md)
- Qt 6.9 desktop libraries for the full GUI compile; Unix GUI smoke uses the CI/offscreen lane

Follow [`docs/build-from-source.md`](docs/build-from-source.md) for clean-checkout commands on Windows,
macOS, and Linux. A source build is not a substitute for the exact packaged-archive checks described in
the support matrix.

### Local Core-Only Validation

The repository intentionally separates the non-Qt core from the GUI shell. That allows fast local verification on machines that have MSVC and `ffmpeg`, but not the Qt SDK.

The repository-owned verification scripts are the canonical local workflow. See
[`docs/verification.md`](docs/verification.md) for tier contents, remediation, and the optional pre-push hook.
The manager-facing
[verification and release engineering guide](docs/verification-and-release-engineering.md) defines the
evidence required for review, candidate approval, publication, remote acceptance, and rollback.

```powershell
.\tools\bootstrap.ps1
.\tools\verify.ps1 -Tier Quick
.\tools\verify.ps1 -Tier Full
.\tools\verify.ps1 -Tier Release
```

Set up the pinned vcpkg toolchain once, then keep `VCPKG_ROOT` set for the preset commands:

```powershell
git clone https://github.com/microsoft/vcpkg.git .vcpkg
.\.vcpkg\bootstrap-vcpkg.bat -disableMetrics
$env:VCPKG_ROOT = (Resolve-Path .vcpkg).Path
```

On macOS or Linux, bootstrap vcpkg with `./.vcpkg/bootstrap-vcpkg.sh -disableMetrics` and export
`VCPKG_ROOT` to that checkout. The presets use this environment variable for manifest-mode dependency
resolution and never store a machine-specific path. GUI presets also require `CMAKE_PREFIX_PATH` to
point to the supplied pinned Qt 6 desktop SDK.

The CLI's Qt-free ChapterFile loader accepts `.json`, `.yaml`, and `.yml` files, applies the documented output and encoder overrides, and validates the resulting chapters before export planning.

The CLI probes inputs, plans and exports chapters, supports dry runs, reports bounded progress, and writes
per-job JSON/CSV manifests. Run `VidChopperCLI.exe --version` to confirm the installed package version.
The setup, ChapterFile, safe mode, MCP, dry-run, export, manifest, error, and safety guides are at
[`https://vidchopper.app/docs`](https://vidchopper.app/docs).

```powershell
cmake --preset core-release
cmake --build --preset core-release
ctest --test-dir build/core-release -C Release -L fast --output-on-failure
ctest --test-dir build/core-release -C Release -L slow --output-on-failure
```

The Windows presets retain the Visual Studio generator. `unix-core-release` is generator-neutral and
uses `build/unix-core-release`; `macos-gui-release` and `linux-gui-release` use the local default
generator and write to deterministic platform-specific build directories:

```sh
cmake --preset unix-core-release
cmake --build --preset unix-core-release
ctest --test-dir build/unix-core-release -L fast --output-on-failure

cmake --preset macos-gui-release    # macOS with CMAKE_PREFIX_PATH set
cmake --build --preset macos-gui-release
ctest --test-dir build/macos-gui-release -L qt --output-on-failure

cmake --preset linux-gui-release    # Linux with CMAKE_PREFIX_PATH set
cmake --build --preset linux-gui-release
ctest --test-dir build/linux-gui-release -L qt --output-on-failure
```

### Full GUI Build

The GUI target is enabled when Qt 6 is available to CMake.

```powershell
cmake --preset windows-gui-release
cmake --build --preset windows-gui-release
ctest --test-dir build/windows-gui-release -C Release -L qt --output-on-failure
```

### Release Packaging

The 2.0.0 packages were built and checked on local machines, not by a hosted workflow run:

- `tools/package-windows.ps1`, `tools/package-macos-app.sh --sign` and `tools/package-macos-cli.sh` assemble the ZIP, the DMG and the standalone Mac archive
- `tools/verify-release-archive.ps1 -E2eTestDirectory` and `tools/verify-macos-candidate.sh` check those exact bytes, including safe mode, agent registration and the MCP end-to-end tests
- `packaging/releases/2.0.0.json` records each asset's size and SHA-256, and the [release evidence](docs/2.0.0-release-evidence.md) records the checks that ran

The published release asset is the intended end-user download. Building from source is only necessary for development, debugging, or local modification work.

## Test Strategy

The test suite is intentionally staged so the majority of checks run quickly and continuously, while a smaller number of heavier checks validate the real media pipeline.

- `fast`: pure C++ unit-level tests for timestamp parsing, chapter planning, file-name sanitization, and command generation
- `slow`: an `ffmpeg`-backed integration test that synthesizes a sample video, exports chapter clips, and verifies output durations
- `qt`: persisted-settings boundary tests for conversion failures, supported ranges, malformed files, and write access errors

This split exists because the export path depends on external media tooling, while most correctness issues can be caught in pure logic tests with near-zero runtime.

## CLI, Tool, and Encoder Contract

The current CLI flags are the only flags documented as released behavior: `--embedded`, `--dry-run`,
`--config`, `--config-path`, `--portable`, `--crf`, `--cq`, `--preset`, `--threads`,
`--aggregate-json`, `--aggregate-csv`, `--stop-on-first-error`, `--use-gui-config`, `--version`, and
`--help`/`-h`, plus the safe mode flags `--non-destructive`, `--output-directory`, `--execution-id` and `--json`.
`chop` is an optional first word before the input, `live` works in an open window, and `agent` selects the agent command. The ChapterFile path is a positional argument. `--config` and `--config-path` select
one explicit CLI settings file; `--portable` selects the deterministic sidecar beside the executable.
Those modes cannot be combined. There are no `--ffmpeg` or `--ffprobe` flags; use the current
[CLI reference](docs/cli-config-schema.md) and [settings reference](docs/cli-settings.md).

VidChopper accepts external FFmpeg and ffprobe from a configured path, `PATH`, common Homebrew locations,
and standard Unix locations, then validates that each executable runs `-version` and reports a supported
version. The 2.0.0 source range is FFmpeg/ffprobe `6.1` through major `9.x`; `6.0` and `10.x` or newer are
unqualified and blocked. The published 1.1.0 foundation remains qualified through major `8.x`.
VidChopper never downloads or auto-installs these tools.

Auto, x264, and HEVC NVENC retain their existing persisted meanings. `--crf` changes x264 quality and
`--cq` changes NVENC quality only when that backend is selected; neither flag selects an encoder.
Automatic hardware selection requires a real capability test. If Auto hardware probing fails, the run
records the reason and resolves to x264 before export. An explicit hardware selection fails visibly
instead of silently changing the stored preference. HEVC VideoToolbox is supported on qualified Apple
Silicon Macs in 2.0.0.

## Agent Skills

Three skills in `.agents/skills/` let an agent connect to a local VidChopper and cut videos: `vidchopper` (start
here; it connects the agent and chooses between the command line and MCP), `vidchopper-cli` (the command line in
safe mode) and `vidchopper-mcp` (the MCP server tools). Each works on its own and runs on the user's computer.
They ship in every package (`skills` beside the Windows programs, `Contents/Resources/skills` in the Mac app) and
are hosted at [`https://vidchopper.app/agents/`](https://vidchopper.app/agents/vidchopper/SKILL.md), one by one and as one
download. `packaging/agent-skills/README.md` explains installing them as one package. See
[agent connection](docs/agent-connection.md) for the commands behind the connect step.

## Design Notes

### Why Qt Widgets Instead of QML

VidChopper targets a utility-style desktop workflow where dense tables, settings forms, explicit menus, and direct process orchestration matter more than animated scene composition. Qt Widgets keeps that interaction model straightforward and keeps native startup and runtime costs low.

### Why the Core is Separated from the GUI

The chapter domain, timestamp handling, and command planning are not inherently graphical concerns. Keeping that logic in `src/core/` makes the code easier to reason about, easier to test, and easier to port later to other front ends or automation flows.

### Why Re-Encode by Default

Chapter boundaries can fall between keyframes. Re-encoding with x264 or HEVC NVENC makes those boundaries reliable instead of depending on keyframe-aligned stream copy behavior. The settings still expose seek and audio tradeoffs for users who want different operating characteristics.

## Current Limitations

- The GUI build depends on a Qt 6 SDK; the repository can validate the core without Qt, but not the full GUI executable
- Intel macOS and Linux on arm64 are not supported in 2.0.0
- Export currently runs sequentially, which is simpler and safer for accurate progress tracking than concurrent multi-process encoding
- Frame-mode editing uses the probed video frame rate rounded to a whole-number display FPS for the table editor
- Existing embedded chapters are imported as editable start/end segments, but advanced source metadata mapping is intentionally conservative
- The current public package contains the GUI, CLI and MCP server executables, but ffmpeg/ffprobe remain separate dependencies
- `agent register` covers Claude Code, Claude Desktop and Codex; other MCP clients need their entry added by hand
- The macOS app and CLI are ad-hoc signed, not notarized, so a browser download needs the one-time per-app approval in System Settings

## Repository Structure

- `src/core/`: domain logic, timestamp handling, chapter planning, naming, and `ffmpeg` command construction
- `src/services/`: shared Qt-free process execution and `ffprobe` metadata parsing
- `src/request/`: the shared request engine that turns a CLI or MCP request into a checked export plan
- `src/live/`: live editing without Qt: the rules of a shared window, the local connection and the agent's side of it
- `src/cli/`: Qt-free command parsing, settings, ChapterFile loading, dry-run planning, safe mode, and export execution
- `src/mcp/`: the `VidChopperMCP` stdio server and its 20 tools
- `src/acquisition/`: install discovery, the install manifest, client registration behind the `agent` command and the MCP setup screen
- `src/qt/`: Qt application shell, settings persistence, chapter table model, queued probe adapter, GPU detection, and export coordination
- `tests/`: staged native tests
- `.agents/skills/`: the `vidchopper`, `vidchopper-cli` and `vidchopper-mcp` agent skills; `packaging/agent-skills/` holds their install README
- `docs/`: canonical Vite + React + TypeScript + Tailwind product/docs site and legacy Pages build
- `docs/support-matrix.md`: 2.0.0 support boundary on Windows, macOS and Linux
- `docs/2.0.0-release-evidence.md`: exact packages, the checks that ran on each machine, and the agent qualification runs
- `packaging/windows/`: bundled release notes and third-party runtime notices for the portable zip
- `.github/workflows/`: CI and release packaging definitions

## Licensing

This repository is released under the MIT License. Qt and FFmpeg remain separate dependencies with their own licensing terms and distribution obligations. If you distribute a built application, review the relevant Qt and FFmpeg license requirements rather than treating this repository license as the only obligation in scope.
