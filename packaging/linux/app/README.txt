VidChopper 1.5.0 for Linux x86-64
=================================

VidChopper cuts a video into chapters. It runs on Ubuntu 24.04 and 26.04
(x86-64), and needs glibc 2.38 or newer on other systems.

Ubuntu package
--------------
    sudo apt install ./VidChopper-1.5.0-linux-x64.deb

It installs the app, the `vidchopper` command line, the `vidchopper-mcp`
server for agents and the three agent skills under /opt/vidchopper, and adds
VidChopper to the applications menu. apt installs FFmpeg with it unless you
turned recommended packages off.

    sudo apt remove vidchopper

removes all of it. Your settings in ~/.config and your clips stay.

AppImage
--------
    chmod +x VidChopper-1.5.0-linux-x64.AppImage
    ./VidChopper-1.5.0-linux-x64.AppImage

The AppImage holds the app only and installs nothing. For the command line and
the MCP server, use the .deb package or the archive
VidChopper-1.5.0-linux-x64-cli.tar.gz.

FFmpeg
------
FFmpeg and ffprobe are not included. VidChopper needs version 6.1 through 9.x
of both, on PATH or chosen in Settings, under FFmpeg. On Ubuntu:

    sudo apt install ffmpeg

Agents
------
VidChopperMCP is a local stdio MCP server. It opens no network port and never
overwrites or deletes a file. To connect an agent, open VidChopper and choose
Help, then Connect an agent.

See THIRD_PARTY_NOTICES.txt, the licenses folder and LICENSE for licensing.
