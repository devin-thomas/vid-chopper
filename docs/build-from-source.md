# Build VidChopper 2.0.0 from Source

This guide covers builds on Windows, Apple Silicon macOS and Linux.

## Prerequisites

- CMake 3.28 or newer.
- A C++20 compiler: MSVC 2022 on Windows, Apple Clang on macOS, or GCC/Clang on Linux.
- The repository-pinned vcpkg baseline from `vcpkg.json`, with `nlohmann-json` and `yaml-cpp` installed
  through the manifest.
- Qt 6.9 for GUI compilation. The GUI smoke lane supplies the appropriate offscreen environment.
- External `ffmpeg` and `ffprobe`. The 2.0.0 contract supports versions 6.1 through major 9.x;
  neither tool is bundled or auto-installed.

The full GUI build is optional for the core/CLI source lane. Keep the checkout and all generated build
directories local.

## Apple Silicon macOS

On an Apple Silicon Mac, bootstrap the prerequisites above and run:

```sh
./script/build_and_run.sh --verify
```

This installs the deployed bundle at `~/Applications/VidChopper.app` and launches it. Use
`./script/build_and_run.sh --no-launch` to stage without opening the app. For the full local workflow,
including the published DMG trust flow and optional CLI install, see [macOS 2.0.0 Installation](local-macos-install.md).

## Bootstrap dependencies

On Windows, use the repository bootstrap and set `VCPKG_ROOT` in the same PowerShell session:

```powershell
pwsh -NoProfile -File tools/bootstrap.ps1
$env:VCPKG_ROOT = (Resolve-Path .vcpkg).Path
```

On macOS or Linux, use the upstream vcpkg bootstrap script and the repository manifest:

```sh
git clone https://github.com/microsoft/vcpkg.git .vcpkg
./.vcpkg/bootstrap-vcpkg.sh -disableMetrics
export VCPKG_ROOT="$PWD/.vcpkg"
"$VCPKG_ROOT/vcpkg" install --x-manifest-root="$PWD"
```

The checked-in `vcpkg.json` remains the dependency source of truth. Do not replace its baseline with a
floating system package or a second dependency manager.

## Core and CLI

Configure a clean, Qt-free build with the repository toolchain file. Use the shell syntax for the target
platform.

Windows PowerShell:

```powershell
cmake -S . -B build/foundation-core `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DVIDCHOPPER_BUILD_CLI=ON `
  -DVIDCHOPPER_BUILD_GUI=OFF `
  -DVIDCHOPPER_BUILD_TESTS=ON
cmake --build build/foundation-core --config Release
ctest --test-dir build/foundation-core -C Release -L fast --output-on-failure
```

macOS and Linux:

```sh
cmake -S . -B build/foundation-core \
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  -DVIDCHOPPER_BUILD_CLI=ON \
  -DVIDCHOPPER_BUILD_GUI=OFF \
  -DVIDCHOPPER_BUILD_TESTS=ON
cmake --build build/foundation-core --config Release
ctest --test-dir build/foundation-core -C Release -L fast --output-on-failure
```

The CLI executable is `VidChopperCLI.exe` on Windows and `VidChopperCLI` on Unix-like build hosts. The
CLI flag surface is defined by `src/cli/cli_arguments.cpp`; use `--help` from the built executable rather
than assuming a future flag exists.

The stdio MCP server is built by the same configure with `VIDCHOPPER_BUILD_MCP=ON` (the default and the
presets' value). It produces `VidChopperMCP` (`VidChopperMCP.exe` on Windows), which needs no Qt, no GUI and no
runtime beyond FFmpeg and ffprobe. `VidChopperMCP --version` prints the version and `VidChopperMCP --describe`
prints a JSON descriptor of the server and its tools; with no flag it serves the Model Context Protocol on
stdin and stdout and writes diagnostics to stderr. `tools/mcp-inspector-smoke.sh <path to VidChopperMCP>` checks
the built server with the official MCP Inspector CLI when Node.js is installed; it is a check only and no part of
the product depends on it.

The server runs exports in the background (`start_export`, `get_export_status`, `cancel_export`,
`get_export_result`, `list_export_jobs`, `verify_outputs`). `--max-concurrent-exports <1 to 8>` sets how many
exports encode at once (default 2); more wait in a queue of 16. When the server ends, by end of input or by SIGTERM,
SIGINT or SIGHUP (on Windows, Ctrl+C, Ctrl+Break or closing its console), it cancels every export and waits until each ffmpeg process has been stopped, keeping the clips
that were finished. If the server is killed outright, a guardian process (macOS and Linux) or a job object
(Windows) stops ffmpeg. Output reservations keep their state in one small registry file per destination folder and
hold one open handle per process, so the number of clips in a batch does not change how many files the server has
open.

## Verify on macOS and Linux

`tools/verify.sh` is the Unix counterpart of `tools/verify.ps1`. Run it from the repository root with
`VCPKG_ROOT` set and the pinned `clang-format` and `clang-tidy` from `tools/verification-requirements.txt`
on `PATH` or in `.venv-tools/bin`:

```sh
tools/verify.sh --tier Quick
tools/verify.sh --tier Full
```

Quick checks formatting, the static policy greps (including the Qt-free boundary over `src/core`,
`src/services`, `src/request`, `src/acquisition`, `src/cli` and `src/mcp`) and the pinned `clang-tidy` configuration, then builds the
`unix-core-release` preset and runs the `fast` tests. On Linux it also analyzes `src/core` with `clang-tidy`;
the pinned `clang-tidy` cannot parse the macOS SDK's libc++ headers, so macOS checks the configuration only,
as Windows does. Full adds the `slow` ffmpeg tests and the CLI end-to-end fixtures, and runs the GUI build and
`qt` tests when Qt 6.9 is installed (`Qt6_ROOT`); otherwise it reports those stages as skipped. The Release
tier, the release-metadata checks and the docs lane stay in `tools/verify.ps1`. Each stage prints its wall
time, and the script ends with a stage summary. Set `VIDCHOPPER_VERIFY_JOBS` to limit build parallelism and
`VCPKG_DEFAULT_BINARY_CACHE` to choose the vcpkg binary cache directory.

On Linux the Full tier also opens a generated video in the real window, drawn off screen. Run the tests as an ordinary
user: root can write to folders and run files that the tests expect to be refused, so those scenarios are skipped or fail.

## Sanitizers, fuzzing and media checks on Linux

Three presets build the core, the command line and the MCP server with Clang 18 and instrumented dependencies
(`tools/triplets`):

```sh
cmake --preset linux-asan && cmake --build --preset linux-asan --parallel     # addresses and undefined behavior
ctest --test-dir build/linux-asan --output-on-failure
cmake --preset linux-tsan && cmake --build --preset linux-tsan --parallel     # data races
ctest --test-dir build/linux-tsan --output-on-failure
cmake --preset linux-fuzz && cmake --build --preset linux-fuzz --parallel     # libFuzzer targets
build/linux-fuzz/vidchopper_fuzz_mcp_request -fork=8 -max_total_time=600 /tmp/corpus tests/fuzz/corpus/mcp_request
```

`tests/fuzz` has one target for each kind of text that comes from outside: `timecode`, `chapter_file`, `settings_file`,
`ffprobe_output`, `client_config` (the configuration files of the agent clients and the install manifest) and
`mcp_request`. Each target also checks what the reader promises about the data it accepts, and `tests/fuzz/corpus` holds
its first inputs. libFuzzer adds what it finds to the first folder it is given.

`tools/media-matrix.py build/unix-core-release/VidChopperCLI` cuts generated videos that are awkward in one way each
(variable frame rate, one key frame, audio layouts, subtitles, path names, 255 chapters and more) and compares every
clip with its source, picture by picture. `--large` adds a source of more than 4 GiB.

## Linux command-line archive

`tools/package-linux-cli.sh --build` makes `dist/linux/VidChopper-<version>-linux-x64-cli.tar.gz` and its checksum. Build
it on Ubuntu 24.04, so that it also runs on newer releases. The programs need only glibc. Packaging the same programs
twice gives the same bytes. `tools/verify-linux-candidate.sh` checks an archive on a clean machine, first with `--bare`
before FFmpeg is installed and then in full, and writes the evidence as JSON.

## Linux app packages

`tools/package-linux-app.sh --build` makes the `.deb` and the AppImage in `dist/linux`, with the programs of the command-line
archive, which has to be built first. Run it on Ubuntu 24.04 with `Qt6_ROOT` set to Qt 6.9.3. Qt sits in the package's own folder
and is found through the programs' relative search path, so nothing is registered with the system and FFmpeg starts in an
unchanged environment. `tools/verify-linux-app-candidate.sh` installs, opens and removes both on a clean machine, as root, and
writes the evidence as JSON. Use a throwaway container or virtual machine for it.

## GUI compile and smoke evidence

With Qt 6.9 installed, configure a GUI build by pointing CMake at the Qt installation that contains
`lib/cmake/Qt6`:

```sh
cmake -S . -B build/foundation-gui \
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  -DQt6_ROOT="$QT6_ROOT" \
  -DVIDCHOPPER_BUILD_CLI=ON \
  -DVIDCHOPPER_BUILD_GUI=ON \
  -DVIDCHOPPER_BUILD_TESTS=OFF \
  -DVIDCHOPPER_BUILD_QT_TESTS=ON
cmake --build build/foundation-gui --config Release
ctest --test-dir build/foundation-gui -C Release -L qt --output-on-failure
```

On Windows, use the same CMake definitions in an x64 Native Tools PowerShell session. The Unix CI lanes
add their platform-appropriate offscreen setting, start the GUI, wait for the ready marker, and terminate
cleanly. Do not add a new GUI command-line flag to reproduce that smoke test; the lane wrapper is the
source of truth.

A successful source GUI compile/smoke lane is not a substitute for the exact packaged-candidate gate.
End-user support on every platform requires the published, qualified 2.0.0 packages.

## Tool and encoder checks

Run the external tools separately before a real media test:

```sh
ffmpeg -version
ffprobe -version
```

The resolver checks an explicit configured executable first, then `PATH`, common Homebrew locations such
as `/opt/homebrew/bin` and `/usr/local/bin`, and standard Unix locations such as `/usr/local/bin` and
`/usr/bin`. It normalizes duplicate candidates, verifies executability, runs `-version`, parses the
version, and blocks versions below 6.1 or at major 10 and above. The current 2.0.0 source accepts major
9.x. A supported ffmpeg/ffprobe
version mismatch remains a visible warning with both paths and versions.

Auto encoder selection must use a real minimal capability encode before hardware export. Auto chooses
usable HEVC VideoToolbox on Apple Silicon only in the `2.0.0` contract; Windows/Linux use usable HEVC
NVENC when available; all other cases resolve to x264. A failed Auto capability test records the reason
and falls back to x264 before export. An explicit hardware failure blocks export and never silently
changes the stored preference.

## Evidence boundary

Record the source commit, OS/version/architecture, compiler, Qt version, FFmpeg and ffprobe paths and
versions, lane outcome, and any failure or retest note in the [2.0.0 release evidence record](2.0.0-release-evidence.md).

The sanitizer, fuzzing and media checks of the Linux command line are in the
[Linux command-line evidence record](linux-command-line-evidence.md).
