#!/usr/bin/env bash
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
for pair in "${PAIRS[@]}"; do
    ditto "$SCRIPT_DIR/${pair%%:*}" "$INSTALL_STAGE/${pair#*:}"
    chmod +x "$INSTALL_STAGE/${pair#*:}"
    TARGET_BINARY="$INSTALL_DIR/${pair#*:}"
    if [[ -e "$TARGET_BINARY" || -L "$TARGET_BINARY" ]]; then
        mv "$TARGET_BINARY" "$TARGET_BINARY.previous.$(date +%Y%m%d-%H%M%S)"
    fi
    mv "$INSTALL_STAGE/${pair#*:}" "$TARGET_BINARY"
    echo "Installed ${pair%%:*} 1.4.0 at $TARGET_BINARY"
done
rmdir "$INSTALL_STAGE"
case ":${PATH:-}:" in
    *":$INSTALL_DIR:"*)
        echo "Run: vidchopper --version"
        ;;
    *)
        echo "Add this directory to PATH, then run: vidchopper --version"
        echo "  $INSTALL_DIR"
        ;;
esac
