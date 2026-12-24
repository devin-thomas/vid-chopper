# 2.0.0 Support Matrix

`2.0.0` is a Windows, macOS and Linux release. An agent can edit the chapters of the open window while the person watches and edits too ([live editing](live-editing.md)). Its exact packages passed the checks recorded in the [2.0.0 evidence record](2.0.0-release-evidence.md).

## End-user boundary

| Platform and architecture | Qualification evidence | Public binary in 2.0.0 | End-user support in 2.0.0 |
| --- | --- | --- | --- |
| Windows 10/11 x64 | Core, CLI, MCP server, GUI, fast/slow/Qt tests, package regression, and exact packaged-archive checks | Windows portable ZIP and adjacent checksum | Yes |
| macOS 15+ arm64 | Core, CLI, MCP server, GUI, fast/slow/Qt tests, exact packaged DMG and CLI archive checks, and agent qualification runs on the installed package | DMG, standalone CLI archive, and adjacent checksums | Yes |
| Intel macOS | None | No | No |
| Ubuntu 24.04/26.04 x86-64 | Core, CLI, MCP server, GUI, fast/slow/Qt tests, and exact `.deb`, AppImage and CLI archive checks on clean systems of both releases | `.deb`, AppImage, CLI archive, and adjacent checksums | Yes |
| Other x86-64 Linux with glibc 2.38 or newer | None beyond Ubuntu | The AppImage and the CLI archive | Not tested |
| Linux arm64 | Source compatibility only | No | No |

Every release from 1.5.0 on ships for Windows, macOS and Linux at the same time. The release checks fail when a package of any of them is missing.

## Linux packages

- The `.deb` installs the app, `vidchopper`, `vidchopper-mcp` and the three agent skills under `/opt/vidchopper`, with a menu entry. It keeps Qt in its own folder and recommends Ubuntu's `ffmpeg` package. Removing it keeps settings and clips.
- The AppImage holds the app only and installs nothing. An agent cannot be connected to a running AppImage, because its folder disappears when the app closes; the app says what to install for that.
- The CLI archive needs only glibc and installs `vidchopper` and `vidchopper-mcp` into `~/.local/bin` without `sudo`.
- In the app, Auto uses HEVC NVENC on Linux after a real capability encode and otherwise resolves to x264.

## macOS package and trust contract

- The DMG contains the arm64 app, an Applications link, notices, trust guidance, and the standalone CLI directory. The app carries `VidChopperCLI`, `VidChopperMCP`, the three agent skills and `vidchopper-install.json`.
- The CLI archive installs `vidchopper` and `vidchopper-mcp` into `~/.local/bin` without `sudo` and does not edit shell startup files.
- The app and CLI are ad-hoc signed. They are not Developer ID signed or notarized.
- Browser-downloaded copies can require the documented per-app Finder/System Settings approval flow. VidChopper never disables Gatekeeper globally or removes quarantine metadata.
- FFmpeg and ffprobe remain external and are supported from 6.1 through major 9.x for the 2.0.0 boundary.
- In the app, Auto uses HEVC VideoToolbox on supported Apple Silicon after a real capability encode and otherwise resolves to x264 before export.

## Qualification lanes

Publication requires one set of compiled sources and exact hashes across every lane:

- Windows x64: the Full verification tier (formatting, static policy, build, fast, slow and Qt tests, the CLI fixtures, release metadata, skill contract, docs checks and the seeded GUI startup), then the packaged-archive checks on the exact ZIP: inventory, skills against their manifests, install manifest and discovery, the MCP server's tool list, a ChapterBuilder export, safe mode, registration against a throwaway client profile, and the end-to-end tests run with the package's own programs.
- macOS arm64: the Full verification tier, then the packaged-candidate checks on the exact DMG and CLI archive: checksums, inventory, signatures, dependency audit, relocated app launch, CLI and MCP exports, skills, install manifest, registration, safe mode and a VideoToolbox capability encode.
- Ubuntu x86-64: the Full verification tier with `clang-tidy`, then the packaged-candidate checks on the exact `.deb`, AppImage and CLI archive on clean 24.04 and 26.04 systems: checksums, inventory, dependency audit, install, the app on X11 and Wayland, the menu entry, CLI and MCP exports, skills, install manifest, registration, safe mode, and removal.
- Live editing: the exhaustive and random history checks, painting time with 255 chapters, and killing the server or the window during edits, on every platform.
- Agent qualification: a Haiku agent edits and exports in an open window while a scripted person edits too, and Haiku-driven scenarios (chapters from a file, from a transcript, an occupied output folder, the command line, a refused overwrite, a fresh user connecting through the skills, and a user who asks for MCP) run against the installed macOS package, and the first scenario runs against the Windows package.
- Local runs are the record. Hosted automation is not part of the release gate.

Any failed or missing check blocks publication. Building a replacement after qualification creates a new package and requires requalification.
