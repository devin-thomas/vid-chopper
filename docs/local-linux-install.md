# Install VidChopper on Linux

VidChopper runs on Ubuntu 24.04 and 26.04 on x86-64. Other x86-64 systems with glibc 2.38 or newer can use the AppImage and the
command-line archive, which are tested on Ubuntu. There is no package for arm64.

| Download | What it has | Installs |
| --- | --- | --- |
| `VidChopper-2.0.0-linux-x64.deb` | The app, the command line, the MCP server and the agent skills | `/opt/vidchopper`, a menu entry, `vidchopper` and `vidchopper-mcp` |
| `VidChopper-2.0.0-linux-x64.AppImage` | The app | Nothing |
| `VidChopper-2.0.0-linux-x64-cli.tar.gz` | The command line, the MCP server and the agent skills | `~/.local/bin/vidchopper` and `~/.local/bin/vidchopper-mcp`, with `install.sh` |

Each file has a checksum beside it on the [release page](https://github.com/devin-thomas/vid-chopper/releases/tag/v2.0.0). Download both
into one folder and check it there:

```sh
sha256sum -c VidChopper-2.0.0-linux-x64.deb.sha256
```

## Ubuntu package

```sh
sudo apt install ./VidChopper-2.0.0-linux-x64.deb
```

Keep the `./`, which tells apt to install the file. apt also installs Ubuntu's `ffmpeg` package. VidChopper is then in the applications
menu, and `vidchopper --version` works in a new terminal. To update, install the newer package the same way.

```sh
sudo apt remove vidchopper
```

removes the programs and the menu entry. Your settings in `~/.config` and your clips stay.

## AppImage

```sh
chmod +x VidChopper-2.0.0-linux-x64.AppImage
./VidChopper-2.0.0-linux-x64.AppImage
```

The AppImage mounts itself with FUSE, through the `fusermount3` program of the `fuse3` package. Without it, start the file with
`--appimage-extract-and-run`. To connect an agent, install the Ubuntu package or the command-line archive: the AppImage's own folder
exists only while the app is open.

## Command-line archive

```sh
tar -xzf VidChopper-2.0.0-linux-x64-cli.tar.gz
./VidChopperCLI/install.sh
```

`install.sh` uses no `sudo` and does not edit your shell's startup files. It says so when `~/.local/bin` is not on your `PATH`.

## FFmpeg

VidChopper needs `ffmpeg` and `ffprobe` 6.1 through 9.x, and none of the downloads contains them. On Ubuntu they come with
`sudo apt install ffmpeg`. To use another copy, choose it in the app under File, Settings, FFmpeg, or in the command line's settings.

In the app, Automatic uses an NVIDIA graphics card when a short test with it works, and x264 otherwise. The command line uses x264
by default.
