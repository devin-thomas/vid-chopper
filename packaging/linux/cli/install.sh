#!/usr/bin/env bash
# Copies VidChopperCLI and VidChopperMCP to ~/.local/bin as vidchopper and vidchopper-mcp.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
USER_HOME="${HOME:?HOME must be set}"
INSTALL_DIR="${VIDCHOPPER_CLI_INSTALL_DIR:-$USER_HOME/.local/bin}"

# Each pair is <executable beside this installer>:<installed name>.
PAIRS=(VidChopperCLI:vidchopper VidChopperMCP:vidchopper-mcp)
for pair in "${PAIRS[@]}"; do
    if [[ ! -x "$SCRIPT_DIR/${pair%%:*}" ]]; then
        echo "Could not find an executable ${pair%%:*} beside this installer." >&2
        exit 1
    fi
done

mkdir -p "$INSTALL_DIR"
INSTALL_STAGE="$(mktemp -d "$INSTALL_DIR/.vidchopper-install.XXXXXX")"
trap 'rm -rf "$INSTALL_STAGE"' EXIT
for pair in "${PAIRS[@]}"; do
    cp "$SCRIPT_DIR/${pair%%:*}" "$INSTALL_STAGE/${pair#*:}"
    chmod 755 "$INSTALL_STAGE/${pair#*:}"
    TARGET_BINARY="$INSTALL_DIR/${pair#*:}"
    if [[ -e "$TARGET_BINARY" || -L "$TARGET_BINARY" ]]; then
        mv "$TARGET_BINARY" "$TARGET_BINARY.previous.$(date +%Y%m%d-%H%M%S)"
    fi
    mv "$INSTALL_STAGE/${pair#*:}" "$TARGET_BINARY"
    echo "Installed ${pair%%:*} at $TARGET_BINARY"
done

case ":${PATH:-}:" in
    *":$INSTALL_DIR:"*)
        echo "Run: vidchopper --version"
        ;;
    *)
        echo "Add this directory to PATH, then run: vidchopper --version"
        echo "  $INSTALL_DIR"
        ;;
esac
if ! command -v ffmpeg >/dev/null 2>&1 || ! command -v ffprobe >/dev/null 2>&1; then
    echo "FFmpeg 6.1 through 9.x is also needed. On Ubuntu: sudo apt install ffmpeg"
fi
