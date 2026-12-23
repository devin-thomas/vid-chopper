# Linux Command-Line and MCP Evidence

This record documents the first Linux x86-64 archive of `VidChopperCLI` and `VidChopperMCP`: what was checked, on which systems, and
what the checks found. Every check is a local run in a Linux container; no hosted workflow run is part of the record. The archive was a
candidate that reported version 1.4.0 and was never published. The Linux packages of 1.5.0 were built again from later sources; their
hashes and checks are in the [1.5.0 evidence record](1.5.0-release-evidence.md).

## Candidate identity

- Source commit: `8daea1e` on branch `linux-command-line-and-mcp`. The commit after it changes only this document.
- Built on Ubuntu 24.04 with GCC 13.3, CMake 3.28 and the vcpkg baseline of `vcpkg.json`, by `tools/package-linux-cli.sh --build`.

| Asset | Size in bytes | SHA-256 |
| --- | ---: | --- |
| `VidChopper-1.4.0-linux-x64-cli.tar.gz` | 3,417,083 | `9e795d74df97436bdbceb51420b9077242bf5860482027b8f0e5f8ee1bad5f88` |

The archive holds `VidChopperCLI`, `VidChopperMCP`, `install.sh`, `README.txt`, `LICENSE`, `THIRD_PARTY_NOTICES.txt`, `licenses/` (yaml-cpp,
nlohmann-json and the GCC runtime libraries, which are compiled in), `examples/` (two ChapterFiles and their JSON Schema), `skills/` with
its manifest, `VERSION.txt` and `vidchopper-install.json`. The programs load only glibc, 2.38 or newer. FFmpeg and ffprobe are not
bundled. Packaging the same programs twice gave the same bytes.

## Checks that ran

### Ubuntu 24.04 x86-64: GCC 13.3, Clang 18, Qt 6.9.3, FFmpeg 6.1.1

- `tools/verify.sh --tier Full` passed with no skipped stage: pinned `clang-format`, static policy with `clang-tidy` over `src/core`, core
  and CLI build, 57 fast tests, 6 slow tests with real FFmpeg, the 2 CLI end-to-end fixtures, the Qt GUI build, 9 Qt tests and the
  seeded GUI startup, drawn off screen.
- All 63 core, CLI and MCP tests passed with AddressSanitizer and UndefinedBehaviorSanitizer (`linux-asan`), and again with
  ThreadSanitizer (`linux-tsan`). yaml-cpp was built with the same sanitizers.
- The six libFuzzer targets of `tests/fuzz` ran for an hour each on 8 processors, 1.67 billion inputs in all, with no finding. In the
  last ten minutes no target gained more than 0.2% edge coverage. Registering in 3,943 generated Codex `config.toml` files was compared
  with Python's TOML reader: every other value stayed the same, and removing the entry gave back the original values.
- `tools/media-matrix.py --large`: all 31 cases passed. They cover constant, 23.976, 59.94 and variable frame rates, one key frame in 40
  seconds, open GOPs, timestamps that do not start at zero, ten-bit HEVC, VP9 and Opus, subtitles, eight audio layouts and codecs, a
  path close to 4096 bytes, file names full of punctuation, 255 and 256 chapters, damaged embedded chapters and a source of more than
  4 GiB. Each clip was compared with its source: its pictures, its length, and that copied audio is an unbroken run of the source's own
  packets.
- The 63 tests also passed in the package's own build, with the archive's programs under test in the MCP, CLI and agent end-to-end tests.

### The archive on clean systems

`tools/verify-linux-candidate.sh` passed on exactly these bytes on both supported releases, in containers that held nothing but the base
system. The `--bare` part ran before FFmpeg was installed.

| System | glibc | FFmpeg and ffprobe | Result |
| --- | --- | --- | --- |
| Ubuntu 24.04.5 LTS | 2.39 | 6.1.1 | passed |
| Ubuntu 26.04.1 LTS | 2.43 | 8.0.1 | passed |

It checks the checksum, inventory, versions and help, the message when FFmpeg is missing, the libraries the programs need, that they name no
folder of the build machine, the skills and install manifest, registration and removal in a throwaway Claude Desktop profile, a dry run
that creates nothing, a two-clip export with Unicode names whose clips are measured and decoded, the XDG and portable settings, a
safe-mode export whose repeat exits 1 and changes nothing, that FFmpeg 5.1 is refused, a two-clip export through the MCP server over
stdio with no socket open, and `install.sh`.

## Defects found and fixed

Each fix has a regression test. "Seen on main" says what the source of `main` did with that test or input.

| Defect | Platforms | Seen on main | Found by |
| --- | --- | --- | --- |
| A message of nested brackets ended the MCP server: copying it recursed once per level | all | crash | review, then a test |
| A request with many unknown properties kept an MCP worker busy for time that grows with the square of their number, and could not be cancelled | all | 200,000 properties not checked in 120 s | review, then a test |
| A number too large for a double (`1e999`) in a ChapterFile or in ffprobe's output ended the CLI with an uncaught exception | all | uncaught `out_of_range` | review, then the fuzzers |
| A finished export lost its manifest and ended in an uncaught exception when a path, or the 512-byte tail of FFmpeg's messages, was not valid UTF-8 | all | uncaught `type_error` | review, then a test |
| `Ctrl+C`, a closed terminal or a kill of the CLI left ffmpeg encoding | all | ffmpeg still ran 60 s later | real run |
| A child process inherited the output pipes of another started at the same moment, so a short ffprobe run waited for a long export | macOS, Linux | 4 of 8,363 short runs took 2 s; none of 17,103 after the fix | review, then a test |
| Why ffmpeg failed was missing from the error and the manifest: only the first 4096 bytes of its messages were kept, and a source with many chapters fills them | all | the message ended inside the chapter list | real run |
| Export progress stopped after 1 MiB of progress lines, about half an hour of encoding one clip | all | the callback saw only the first bytes | review, then a test |
| A job that failed before its first chapter (an output folder that cannot be made, a name too long) printed no reason and counted no failure | all | `exported=0, failed=0` | real run |
| A Matroska clip lasted as long as a subtitle on screen at the cut, and failed duration verification | all | 9.0 s clip for a 2.5 s chapter | media matrix |
| One embedded chapter with no length made the whole video unreadable; an untitled chapter in an MP4 blocked the export | all | "unsupported or missing ffprobe metadata" | media matrix |
| The default output folder was refused for a source called, for example, `Q: notes.mp4`, or with a backslash in its name | macOS, Linux | "must be a single folder name" | media matrix |
| ffprobe's durations were read with the decimal point of the user's locale, which Qt applies to the whole process | macOS, Linux (GUI) | no duration parsed with `de_DE` | review, then a test |
| A tool behind a multi-program launcher (a snap's `ffmpeg`) was resolved to the launcher and refused | macOS, Linux | tool not found | review, then a test |
| A chapter title or file name containing "already exists" turned a finished export into a failure | all | export reported as refused | review, then a test |
| Two `chapters` lists in one YAML ChapterFile were joined without a word | all | both lists exported | review, then a test |
| Subtitles in a Matroska clip came late by the chapter's start time | all | 30 s late in a chapter that starts at 30 s | media matrix |
| Claude Desktop's configuration was only looked for in `~/.config` | Linux | ignored `XDG_CONFIG_HOME` | review, then a test |
| `--use-gui-config` kept the quotes and doubled backslashes QSettings writes around some values | all | quotes in file names | review, then a test |
| Help and the "Rerun exactly" advice named `VidChopperCLI.exe` on every platform | macOS, Linux | a command that does not exist | packaging check |
| An unreadable client configuration file with a missing value was refused with an empty reason | all | "not valid JSON: ." | fuzzer |

Test problems fixed on the way, with no effect on the product: `test_install_manifest` read an empty optional and crashed, the tests that
wait for another process's file could read it before its text arrived, `test_mcp_runs_e2e` counted its own shell as a running ffmpeg,
the setup dialog test had no Linux layout for its fake machine, and `verify.sh` built the macOS preset on Linux.

## Not done

- WSL2, native Linux arm64 in Docker Desktop and the Steam Deck need those machines and were not checked.
- HEVC NVENC was not tested on Linux: the containers have no NVIDIA GPU. Auto resolved to x264.
- FFmpeg gives an MP4 made from a variable-rate MP4 a constant frame rate by repeating pictures. Every picture is there and on time.
