# 1.4.0 Support Matrix

`1.4.0` is a cumulative Windows and Apple Silicon macOS release. It adds the safe command-line mode, the `VidChopperMCP` server and three agent skills to the packages first shipped in 1.2.0. Its exact packages passed the checks recorded in the [1.4.0 evidence record](1.4.0-release-evidence.md).

## End-user boundary

| Platform and architecture | Qualification evidence | Public binary in 1.4.0 | End-user support in 1.4.0 |
| --- | --- | --- | --- |
| Windows 10/11 x64 | Core, CLI, MCP server, GUI, fast/slow/Qt tests, package regression, and exact packaged-archive checks | Windows portable ZIP and adjacent checksum | Yes |
| macOS 15+ arm64 | Core, CLI, MCP server, GUI, fast/slow/Qt tests, exact packaged DMG and CLI archive checks, and agent qualification runs on the installed package | DMG, standalone CLI archive, and adjacent checksums | Yes |
| Intel macOS | None | No | No |
| Ubuntu 24.04/26.04 x86-64 | Native core/CLI tests and GUI compile/launch smoke | No | No; planned for 1.3.0 |
| Linux arm64 | Source compatibility only; separate 1.3.0 qualification is pending | No | No; planned for 1.3.0 |

Linux build and CI results prove source portability only. They are not release assets, installation packages, or an end-user support claim.

## macOS package and trust contract

- The DMG contains the arm64 app, an Applications link, notices, trust guidance, and the standalone CLI directory. The app carries `VidChopperCLI`, `VidChopperMCP`, the three agent skills and `vidchopper-install.json`.
- The CLI archive installs `vidchopper` and `vidchopper-mcp` into `~/.local/bin` without `sudo` and does not edit shell startup files.
- The app and CLI are ad-hoc signed. They are not Developer ID signed or notarized.
- Browser-downloaded copies can require the documented per-app Finder/System Settings approval flow. VidChopper never disables Gatekeeper globally or removes quarantine metadata.
- FFmpeg and ffprobe remain external and are supported from 6.1 through major 9.x for the 1.4.0 boundary.
- Auto uses HEVC VideoToolbox on supported Apple Silicon after a real capability encode and otherwise resolves to x264 before export.

## Qualification lanes

Publication requires one set of compiled sources and exact hashes across every lane:

- Windows x64: the Full verification tier (formatting, static policy, build, fast, slow and Qt tests, the CLI fixtures, release metadata, skill contract, docs checks and the seeded GUI startup), then the packaged-archive checks on the exact ZIP: inventory, skills against their manifests, install manifest and discovery, the MCP server's tool list, a ChapterBuilder export, safe mode, registration against a throwaway client profile, and the end-to-end tests run with the package's own programs.
- macOS arm64: the Full verification tier, then the packaged-candidate checks on the exact DMG and CLI archive: checksums, inventory, signatures, dependency audit, relocated app launch, CLI and MCP exports, skills, install manifest, registration, safe mode and a VideoToolbox capability encode.
- Agent qualification: Haiku-driven scenarios (chapters from a file, from a transcript, an occupied output folder, the command line, a refused overwrite, a fresh user connecting through the skills, and a user who asks for MCP) run against the installed macOS package, and the first scenario runs against the Windows package.
- Local runs are the record. Hosted automation is not part of the release gate.

Any failed or missing check blocks publication. Building a replacement after qualification creates a new package and requires requalification.
