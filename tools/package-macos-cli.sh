#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
USER_HOME="${HOME:?HOME must be set}"
VERSION="1.5.0"
# The agent skills have their own version, and a release that does not change them keeps the latest one.
SKILL_VERSION="1.4.2"
ARCHITECTURE="arm64"
CLI_BINARY="${VIDCHOPPER_CLI:-$ROOT_DIR/build/macos-gui-release/VidChopperCLI}"
MCP_BINARY="${VIDCHOPPER_MCP:-$ROOT_DIR/build/macos-gui-release/VidChopperMCP}"
SKILLS_DIR="$ROOT_DIR/packaging/releases/agent-skills/v$SKILL_VERSION"
OUTPUT_DIR="${VIDCHOPPER_OUTPUT_DIR:-$ROOT_DIR/dist/macos}"
INSTALL_DIR="${VIDCHOPPER_CLI_INSTALL_DIR:-$USER_HOME/.local/bin}"
DO_BUILD=0
DO_INSTALL=0

usage() {
    cat <<'USAGE'
Usage: tools/package-macos-cli.sh [options]

Package the locally built arm64 VidChopperCLI and VidChopperMCP, the three agent
skills and vidchopper-install.json, without ffmpeg or ffprobe.

Options:
  --build             Build the macOS GUI + CLI preset first.
  --install           Install copies as ~/.local/bin/vidchopper and ~/.local/bin/vidchopper-mcp.
  --output-dir PATH   Write the archive and checksum under PATH.
  --cli PATH          Use PATH as the CLI executable.
  --mcp PATH          Use PATH as the MCP server executable.
  --help              Show this help.
USAGE
}

while (($# > 0)); do
    case "$1" in
        --build)
            DO_BUILD=1
            ;;
        --install)
            DO_INSTALL=1
            ;;
        --output-dir|--cli|--mcp)
            if (($# < 2)); then
                echo "$1 requires a path" >&2
                exit 2
            fi
            case "$1" in
                --output-dir) OUTPUT_DIR="$2" ;;
                --cli) CLI_BINARY="$2" ;;
                --mcp) MCP_BINARY="$2" ;;
            esac
            shift
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        *)
            echo "Unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
    shift
done

if ((DO_BUILD == 1)); then
    cmake --build --preset macos-gui-release --parallel "${VIDCHOPPER_BUILD_JOBS:-4}"
fi

if [[ ! -x "$CLI_BINARY" ]]; then
    echo "CLI executable not found or not executable: $CLI_BINARY" >&2
    echo "Build it with script/build_and_run.sh or pass --cli PATH." >&2
    exit 1
fi
if [[ ! -x "$MCP_BINARY" ]]; then
    echo "MCP executable not found or not executable: $MCP_BINARY" >&2
    echo "Build it with the macos-gui-release preset or pass --mcp PATH." >&2
    exit 1
fi
if [[ "$(uname -m)" != "$ARCHITECTURE" ]]; then
    echo "The local CLI package requires an arm64 Apple Silicon host." >&2
    exit 1
fi
if ! command -v codesign >/dev/null 2>&1; then
    echo "Missing required command: codesign" >&2
    exit 1
fi
for executable in "$CLI_BINARY" "$MCP_BINARY"; do
    if ! file "$executable" | grep -Eq 'arm64'; then
        echo "Executable is not arm64: $executable" >&2
        exit 1
    fi
    if otool -L "$executable" | grep -Eqi 'ffmpeg|ffprobe'; then
        echo "$executable unexpectedly links to ffmpeg or ffprobe; those tools must remain external." >&2
        exit 1
    fi
done

CLI_VERSION_OUTPUT="$($CLI_BINARY --version)"
if [[ "$CLI_VERSION_OUTPUT" != *"$VERSION"* ]]; then
    echo "CLI did not report version $VERSION: $CLI_VERSION_OUTPUT" >&2
    exit 1
fi

MCP_VERSION_OUTPUT="$($MCP_BINARY --version)"
if [[ "$MCP_VERSION_OUTPUT" != *"$VERSION"* ]]; then
    echo "MCP server did not report version $VERSION: $MCP_VERSION_OUTPUT" >&2
    exit 1
fi

mkdir -p "$OUTPUT_DIR"
STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/vidchopper-cli-package.XXXXXX")"
# The stage directory holds a full copy of the package; remove it on every exit, including failures.
trap 'rm -rf "$STAGE_DIR"' EXIT
PACKAGE_DIR="$STAGE_DIR/VidChopperCLI"
mkdir -p "$PACKAGE_DIR"
ditto "$CLI_BINARY" "$PACKAGE_DIR/VidChopperCLI"
chmod +x "$PACKAGE_DIR/VidChopperCLI"
codesign --force --sign - "$PACKAGE_DIR/VidChopperCLI"
codesign --verify --strict "$PACKAGE_DIR/VidChopperCLI"
ditto "$MCP_BINARY" "$PACKAGE_DIR/VidChopperMCP"
chmod +x "$PACKAGE_DIR/VidChopperMCP"
codesign --force --sign - "$PACKAGE_DIR/VidChopperMCP"
codesign --verify --strict "$PACKAGE_DIR/VidChopperMCP"
cp "$ROOT_DIR/LICENSE" "$PACKAGE_DIR/LICENSE"
cp "$ROOT_DIR/packaging/macos/cli/THIRD_PARTY_NOTICES.txt" "$PACKAGE_DIR/THIRD_PARTY_NOTICES.txt"
cp "$ROOT_DIR/packaging/macos/cli/Install CLI.command" "$PACKAGE_DIR/Install CLI.command"
chmod +x "$PACKAGE_DIR/Install CLI.command"
printf '%s\n' "$CLI_VERSION_OUTPUT" > "$PACKAGE_DIR/VERSION.txt"

# The three agent skills and the install manifest. The manifest is written last, after the executables are final,
# so its SHA-256 values are those of the shipped bytes.
"$ROOT_DIR/tools/package-agent-skills.sh" "$SKILLS_DIR" "$PACKAGE_DIR/skills"
"$PACKAGE_DIR/VidChopperCLI" agent manifest --root "$PACKAGE_DIR" \
    --cli VidChopperCLI --mcp VidChopperMCP \
    --skill skills/vidchopper --skill skills/vidchopper-cli --skill skills/vidchopper-mcp \
    > "$PACKAGE_DIR/vidchopper-install.json"

ARCHIVE_PATH="$OUTPUT_DIR/VidChopper-$VERSION-macos-$ARCHITECTURE-cli.tar.gz"
CHECKSUM_PATH="$ARCHIVE_PATH.sha256"
if [[ -e "$ARCHIVE_PATH" ]]; then
    mv "$ARCHIVE_PATH" "$ARCHIVE_PATH.previous.$(date +%Y%m%d-%H%M%S)"
fi
if [[ -e "$CHECKSUM_PATH" ]]; then
    mv "$CHECKSUM_PATH" "$CHECKSUM_PATH.previous.$(date +%Y%m%d-%H%M%S)"
fi
tar -C "$STAGE_DIR" -czf "$ARCHIVE_PATH" VidChopperCLI
archive_hash="$(shasum -a 256 "$ARCHIVE_PATH" | awk '{ print $1 }')"
printf '%s *%s\n' "$archive_hash" "$(basename "$ARCHIVE_PATH")" > "$CHECKSUM_PATH"

if ((DO_INSTALL == 1)); then
    mkdir -p "$INSTALL_DIR"
    install_stage="$(mktemp -d "$INSTALL_DIR/.vidchopper-install.XXXXXX")"
    for pair in VidChopperCLI:vidchopper VidChopperMCP:vidchopper-mcp; do
        ditto "$PACKAGE_DIR/${pair%%:*}" "$install_stage/${pair#*:}"
        chmod +x "$install_stage/${pair#*:}"
        installed_binary="$INSTALL_DIR/${pair#*:}"
        if [[ -e "$installed_binary" || -L "$installed_binary" ]]; then
            mv "$installed_binary" "$installed_binary.previous.$(date +%Y%m%d-%H%M%S)"
        fi
        mv "$install_stage/${pair#*:}" "$installed_binary"
        echo "Installed ${pair%%:*} at $installed_binary"
    done
    rmdir "$install_stage"
fi

echo "Created $ARCHIVE_PATH"
echo "Checksum: $CHECKSUM_PATH"
