VidChopper for Windows 10/11 x64
================================

This portable zip contains the compiled VidChopper desktop app, the required Qt runtime files, and the Microsoft Visual C++ runtime files needed to launch it on a 64-bit Windows machine.

The archive includes `VidChopper.exe`, `VidChopperCLI.exe` and `VidChopperMCP.exe`. The CLI supports chapter planning, dry runs, exports, progress reporting, and JSON/CSV manifests. `--non-destructive` runs an export that never overwrites, replaces or skips anything that exists.
Run `VidChopperCLI.exe --version` to confirm the packaged release version.

MCP server and agent skills
---------------------------
`VidChopperMCP.exe` is a local stdio MCP server for agents. It opens no network port and never overwrites or deletes a file.
`vidchopper-install.json` lists the executables and the skill folders with their SHA-256 hashes, and an agent checks it before it runs anything.

To connect an agent, open VidChopper, choose Help, then Connect an agent, or tell the agent "Connect to VidChopper". An agent can also run
`VidChopperCLI.exe agent status` and `VidChopperCLI.exe agent register --client <claude-code|claude-desktop|codex>` itself.

The `skills` folder holds the three VidChopper skills (`vidchopper`, `vidchopper-cli` and `vidchopper-mcp`) with `skills\manifest.json`.
Copy the three folders into the skills folder your agent reads; `skills\README.md` lists the folders for Claude Code and Codex.
The skills keep media local and never upload a video, a ChapterFile or a path.

Quick start
-----------
1. Extract the zip to any writable folder.
2. Run VidChopper.exe.
3. Make sure ffmpeg and ffprobe are installed, then either:
   - keep them on PATH, or
   - choose their locations in VidChopper under File, Settings, FFmpeg.

What is not bundled
-------------------
- ffmpeg.exe
- ffprobe.exe

VidChopper uses ffprobe to inspect source videos and ffmpeg to export chapter clips. The app can launch without them, but exporting does not work until those tools are available.

Project page
------------
https://github.com/devin-thomas/vid-chopper

Documentation rollout
---------------------
The canonical route is staged at https://vidchopper.app/docs. Until the production rollout is
live-validated, use the documentation in the source repository.
