#!/usr/bin/env bash
# Builds the Linux x86-64 command-line and MCP archive. Run it on Ubuntu 24.04, the oldest supported release, so the
# programs also run on newer ones.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="1.5.0"
# The agent skills have their own version, and a release that does not change them keeps the latest one.
SKILL_VERSION="1.4.2"
BUILD_DIR="$ROOT_DIR/build/linux-package"
CLI_BINARY="$BUILD_DIR/VidChopperCLI"
MCP_BINARY="$BUILD_DIR/VidChopperMCP"
PORT_LICENSES="$BUILD_DIR/vcpkg_installed/x64-linux/share"
GCC_LICENSE="${VIDCHOPPER_GCC_LICENSE:-/usr/share/doc/gcc-13-base/copyright}"
SKILLS_DIR="$ROOT_DIR/packaging/releases/agent-skills/v$SKILL_VERSION"
OUTPUT_DIR="${VIDCHOPPER_OUTPUT_DIR:-$ROOT_DIR/dist/linux}"
# Every file in the archive gets this time, so packaging the same programs twice gives the same bytes.
SOURCE_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$ROOT_DIR" log -1 --format=%ct)}"
DO_BUILD=0

usage() {
    cat <<'USAGE'
Usage: tools/package-linux-cli.sh [options]

Package VidChopperCLI and VidChopperMCP for Linux x86-64 with their licenses, the three agent skills, example
ChapterFiles and vidchopper-install.json, without ffmpeg or ffprobe.

Options:
  --build             Configure and build the linux-package preset first.
  --output-dir PATH   Write the archive and checksum under PATH (default: dist/linux).
  --help              Show this help.
USAGE
}

while (($# > 0)); do
    case "$1" in
        --build)
            DO_BUILD=1
            ;;
        --output-dir)
            if (($# < 2)); then
                echo "$1 requires a path" >&2
                exit 2
            fi
            OUTPUT_DIR="$2"
            shift
            ;;
        --help | -h)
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

if [[ "$(uname -s)" != "Linux" || "$(uname -m)" != "x86_64" ]]; then
    echo "The Linux package is built on Linux x86-64." >&2
    exit 1
fi
if ((DO_BUILD == 1)); then
    (
        cd "$ROOT_DIR"
        cmake --fresh --preset linux-package
        cmake --build --preset linux-package --parallel "${VIDCHOPPER_BUILD_JOBS:-4}"
    )
fi
for executable in "$CLI_BINARY" "$MCP_BINARY"; do
    if [[ ! -x "$executable" ]]; then
        echo "Executable not found: $executable. Build it with --build." >&2
        exit 1
    fi
done
for license in "$PORT_LICENSES/yaml-cpp/copyright" "$PORT_LICENSES/nlohmann-json/copyright" "$GCC_LICENSE"; do
    if [[ ! -s "$license" ]]; then
        echo "License text not found: $license" >&2
        exit 1
    fi
done

STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/vidchopper-cli-package.XXXXXX")"
trap 'rm -rf "$STAGE_DIR"' EXIT
PACKAGE_DIR="$STAGE_DIR/VidChopperCLI"
mkdir -p "$PACKAGE_DIR/licenses" "$PACKAGE_DIR/examples"
for executable in "$CLI_BINARY" "$MCP_BINARY"; do
    packaged="$PACKAGE_DIR/$(basename "$executable")"
    strip -o "$packaged" "$executable"
    reported="$("$packaged" --version)"
    if [[ "$reported" != "$(basename "$executable") $VERSION" ]]; then
        echo "Expected $(basename "$executable") $VERSION, got: $reported" >&2
        exit 1
    fi
done
cp "$ROOT_DIR/LICENSE" "$PACKAGE_DIR/LICENSE"
cp "$ROOT_DIR/packaging/linux/cli/README.txt" "$ROOT_DIR/packaging/linux/cli/THIRD_PARTY_NOTICES.txt" \
    "$ROOT_DIR/packaging/linux/cli/install.sh" "$PACKAGE_DIR/"
cp "$PORT_LICENSES/yaml-cpp/copyright" "$PACKAGE_DIR/licenses/yaml-cpp.txt"
cp "$PORT_LICENSES/nlohmann-json/copyright" "$PACKAGE_DIR/licenses/nlohmann-json.txt"
cp "$GCC_LICENSE" "$PACKAGE_DIR/licenses/gcc-runtime.txt"
cp "$ROOT_DIR/examples/chapter-config.json" "$ROOT_DIR/examples/chapter-config.yaml" \
    "$ROOT_DIR/docs/schemas/chapter-config.schema.json" "$PACKAGE_DIR/examples/"
printf '%s\n' "$("$PACKAGE_DIR/VidChopperCLI" --version)" > "$PACKAGE_DIR/VERSION.txt"
"$ROOT_DIR/tools/package-agent-skills.sh" "$SKILLS_DIR" "$PACKAGE_DIR/skills"

find "$PACKAGE_DIR" -type d -exec chmod 755 {} +
find "$PACKAGE_DIR" -type f -exec chmod 644 {} +
chmod 755 "$PACKAGE_DIR/VidChopperCLI" "$PACKAGE_DIR/VidChopperMCP" "$PACKAGE_DIR/install.sh"

# Written last, after the executables are final, so its SHA-256 values are those of the shipped bytes.
"$PACKAGE_DIR/VidChopperCLI" agent manifest --root "$PACKAGE_DIR" \
    --cli VidChopperCLI --mcp VidChopperMCP \
    --skill skills/vidchopper --skill skills/vidchopper-cli --skill skills/vidchopper-mcp \
    > "$PACKAGE_DIR/vidchopper-install.json"
chmod 644 "$PACKAGE_DIR/vidchopper-install.json"

mkdir -p "$OUTPUT_DIR"
ARCHIVE_NAME="VidChopper-$VERSION-linux-x64-cli.tar.gz"
for path in "$OUTPUT_DIR/$ARCHIVE_NAME" "$OUTPUT_DIR/$ARCHIVE_NAME.sha256"; do
    if [[ -e "$path" ]]; then
        mv "$path" "$path.previous.$(date +%Y%m%d-%H%M%S)"
    fi
done
tar -C "$STAGE_DIR" --sort=name --mtime="@$SOURCE_EPOCH" --owner=0 --group=0 --numeric-owner \
    -cf - VidChopperCLI | gzip -9 -n > "$OUTPUT_DIR/$ARCHIVE_NAME"
(cd "$OUTPUT_DIR" && sha256sum --binary "$ARCHIVE_NAME" > "$ARCHIVE_NAME.sha256")

echo "Created $OUTPUT_DIR/$ARCHIVE_NAME"
cat "$OUTPUT_DIR/$ARCHIVE_NAME.sha256"
