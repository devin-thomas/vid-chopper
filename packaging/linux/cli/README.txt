VidChopperCLI 2.0.0 Linux x86-64 package
========================================

This archive contains the Qt-free VidChopperCLI and VidChopperMCP executables
for Ubuntu 24.04 and 26.04 on x86-64, the three VidChopper agent skills,
example ChapterFiles with their JSON Schema, and vidchopper-install.json. The
executables need only the system's glibc 2.38 or newer.

FFmpeg and ffprobe are not included. Install version 6.1 through 9.x and keep
both on PATH, or set their paths in the CLI settings. On Ubuntu:

    sudo apt update && sudo apt install ffmpeg

Check the download and run the programs from the extracted folder:

    sha256sum -c VidChopper-2.0.0-linux-x64-cli.tar.gz.sha256
    tar -xzf VidChopper-2.0.0-linux-x64-cli.tar.gz
    ./VidChopperCLI/VidChopperCLI --version
    ./VidChopperCLI/VidChopperMCP --version

Cut a video with one of the example ChapterFiles after editing its times:

    ./VidChopperCLI/VidChopperCLI video.mp4 chapters.json --dry-run
    ./VidChopperCLI/VidChopperCLI video.mp4 chapters.json

install.sh copies the programs to ~/.local/bin/vidchopper and
~/.local/bin/vidchopper-mcp. It uses no sudo, keeps existing files as
timestamped previous copies, and prints PATH guidance without editing shell
startup files. To uninstall, delete those two files; your settings and clips
are not touched.

Settings are kept in $XDG_CONFIG_HOME/VidChopper, or ~/.config/VidChopper.
--config <path> uses one file instead, and --portable keeps the settings
beside the executable.

VidChopperMCP is a local stdio MCP server for agents. It opens no network port
and never overwrites or deletes a file. To connect an agent, tell it "Connect
to VidChopper", or run `vidchopper agent status` and
`vidchopper agent register --client <claude-code|claude-desktop|codex>`.

The `skills` folder holds the vidchopper, vidchopper-cli and vidchopper-mcp
skills and a manifest.json that lists the SHA-256 of every file. Copy the three
folders into the skills folder your agent reads; skills/README.md lists the
folders for Claude Code and Codex.

Review THIRD_PARTY_NOTICES.txt, the licenses folder and LICENSE before
redistributing these files.
