VidChopperCLI 1.4.0 macOS arm64 package
=======================================

This archive contains the Qt-free VidChopperCLI and VidChopperMCP executables
for Apple Silicon Macs running macOS 15 or newer, the three VidChopper agent
skills, and vidchopper-install.json. It does not contain ffmpeg or ffprobe.
Install compatible copies separately and keep them on PATH or configure their
paths through the CLI settings contract.

The executables report their version with:

    ./VidChopperCLI --version
    ./VidChopperMCP --version

Double-click `Install CLI.command` or run it from Terminal to install copies
as `~/.local/bin/vidchopper` and `~/.local/bin/vidchopper-mcp`. It uses no
sudo, preserves existing files as timestamped previous copies, and prints PATH
guidance without editing shell startup files.

VidChopperMCP is a local stdio MCP server for agents. It opens no network port
and never overwrites or deletes a file. To connect an agent, tell it "Connect
to VidChopper", or run `vidchopper agent status` and
`vidchopper agent register --client <claude-code|claude-desktop|codex>`.

The `skills` folder holds the vidchopper, vidchopper-cli and vidchopper-mcp
skills and a manifest.json that lists the SHA-256 of every file. Copy the three
folders into the skills folder your agent reads; skills/README.md lists the
folders for Claude Code and Codex.

The executables are ad-hoc signed, not Developer ID signed or notarized. Review
THIRD_PARTY_NOTICES.txt and LICENSE before using or redistributing them.
