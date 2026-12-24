#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="2.0.0"
# The agent skills have their own version, and a release that does not change them keeps the latest one.
SKILL_VERSION="2.0.0"
ARCHITECTURE="arm64"
APP_INPUT="${VIDCHOPPER_APP:-$ROOT_DIR/build/macos-gui-release/VidChopper.app}"
CLI_INPUT=""
BUNDLE_CLI_INPUT=""
MCP_INPUT=""
SKILLS_DIR="$ROOT_DIR/packaging/releases/agent-skills/v$SKILL_VERSION"
OUTPUT_DIR="${VIDCHOPPER_OUTPUT_DIR:-$ROOT_DIR/dist/macos}"
DO_SIGN=0

usage() {
    cat <<'USAGE'
Usage: tools/package-macos-app.sh [options]

Create a local arm64 VidChopper disk image. The app bundle carries VidChopperCLI
and VidChopperMCP in Contents/MacOS, and the three agent skills and
vidchopper-install.json in Contents/Resources. This script does not notarize,
publish, alter Gatekeeper settings, or bundle ffmpeg/ffprobe.

Options:
  --app PATH           Use PATH as the built VidChopper.app.
  --bundle-cli PATH    VidChopperCLI to place in the app bundle
                       (default: VidChopperCLI beside the app).
  --mcp PATH           VidChopperMCP to place in the app bundle
                       (default: VidChopperMCP beside the app).
  --cli PATH           Add a CLI executable, directory, or .tar.gz archive
                       to the disk image next to the app.
  --sign               Apply an ad-hoc signature to the app bundle.
  --output-dir PATH    Write the DMG and checksum under PATH.
  --help               Show this help.
USAGE
}

while (($# > 0)); do
    case "$1" in
        --app|--cli|--bundle-cli|--mcp|--output-dir)
            if (($# < 2)); then
                echo "$1 requires a path" >&2
                exit 2
            fi
            case "$1" in
                --app) APP_INPUT="$2" ;;
                --cli) CLI_INPUT="$2" ;;
                --bundle-cli) BUNDLE_CLI_INPUT="$2" ;;
                --mcp) MCP_INPUT="$2" ;;
                --output-dir) OUTPUT_DIR="$2" ;;
            esac
            shift
            ;;
        --sign)
            DO_SIGN=1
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

for required_command in codesign ditto file hdiutil otool shasum tar; do
    if ! command -v "$required_command" >/dev/null 2>&1; then
        echo "Missing required command: $required_command" >&2
        exit 1
    fi
done

if [[ ! -d "$APP_INPUT" || ! -x "$APP_INPUT/Contents/MacOS/VidChopper" ]]; then
    echo "VidChopper.app not found or incomplete: $APP_INPUT" >&2
    exit 1
fi
if [[ "$(uname -m)" != "$ARCHITECTURE" ]]; then
    echo "The local app package requires an arm64 Apple Silicon host." >&2
    exit 1
fi
if ! file "$APP_INPUT/Contents/MacOS/VidChopper" | grep -Eq 'arm64'; then
    echo "Application executable is not arm64: $APP_INPUT" >&2
    exit 1
fi

APP_DIR="$(cd "$(dirname "$APP_INPUT")" && pwd)"
BUNDLE_CLI_INPUT="${BUNDLE_CLI_INPUT:-${VIDCHOPPER_CLI:-$APP_DIR/VidChopperCLI}}"
MCP_INPUT="${MCP_INPUT:-${VIDCHOPPER_MCP:-$APP_DIR/VidChopperMCP}}"
for bundled in "$BUNDLE_CLI_INPUT" "$MCP_INPUT"; do
    if [[ ! -x "$bundled" ]]; then
        echo "Executable not found: $bundled (pass --bundle-cli and --mcp)" >&2
        exit 1
    fi
    if ! file "$bundled" | grep -Eq 'arm64'; then
        echo "Executable is not arm64: $bundled" >&2
        exit 1
    fi
    if otool -L "$bundled" | grep -Eqi 'ffmpeg|ffprobe|/opt/homebrew|/usr/local/opt'; then
        echo "$bundled links to ffmpeg or a developer-local library path." >&2
        exit 1
    fi
done

STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/vidchopper-app-package.XXXXXX")"
# The stage directory holds a full copy of the package; remove it on every exit, including failures.
trap 'rm -rf "$STAGE_DIR"' EXIT
IMAGE_ROOT="$STAGE_DIR/VidChopper-$VERSION"
PACKAGE_APP="$IMAGE_ROOT/VidChopper.app"
mkdir -p "$IMAGE_ROOT"
ditto "$APP_INPUT" "$PACKAGE_APP"

if command -v macdeployqt >/dev/null 2>&1 \
    && [[ ! -d "$PACKAGE_APP/Contents/Frameworks/QtCore.framework" ]]; then
    # Homebrew's macdeployqt signs unless told not to; the one from the Qt installers never signs on its own and does
    # not know the flag. The bundle is signed once, below, with --sign.
    deploy_flags=(-always-overwrite)
    if macdeployqt 2>&1 | grep -q -- '-no-codesign'; then
        deploy_flags+=(-no-codesign)
    fi
    macdeployqt "$PACKAGE_APP" "${deploy_flags[@]}"
fi

if [[ ! -d "$PACKAGE_APP/Contents/Frameworks/QtCore.framework" ]]; then
    echo "The app has no Qt inside. Put the folder with macdeployqt on PATH." >&2
    exit 1
fi

# Some Qt distributions expose optional plugins even when the framework that
# backs the plugin is not installed. Keep only plugins whose @rpath framework
# can be satisfied by the deployed bundle.
OPTIONAL_PLUGIN_REQUIREMENTS=(
    "PlugIns/iconengines/libqsvgicon.dylib:QtSvg.framework"
    "PlugIns/imageformats/libqpdf.dylib:QtPdf.framework"
    "PlugIns/platforminputcontexts/libqtvirtualkeyboardplugin.dylib:QtVirtualKeyboard.framework"
)
for requirement in "${OPTIONAL_PLUGIN_REQUIREMENTS[@]}"; do
    plugin_path="${requirement%%:*}"
    framework_name="${requirement#*:}"
    if [[ -e "$PACKAGE_APP/Contents/$plugin_path" \
        && ! -d "$PACKAGE_APP/Contents/Frameworks/$framework_name" ]]; then
        rm -f "$PACKAGE_APP/Contents/$plugin_path"
    fi
done

# The command line, the MCP server, the agent skills and the install manifest live inside the bundle.
BUNDLE_MACOS="$PACKAGE_APP/Contents/MacOS"
BUNDLE_RESOURCES="$PACKAGE_APP/Contents/Resources"
ditto "$BUNDLE_CLI_INPUT" "$BUNDLE_MACOS/VidChopperCLI"
ditto "$MCP_INPUT" "$BUNDLE_MACOS/VidChopperMCP"
chmod +x "$BUNDLE_MACOS/VidChopperCLI" "$BUNDLE_MACOS/VidChopperMCP"
for bundled in VidChopperCLI VidChopperMCP; do
    version_output="$("$BUNDLE_MACOS/$bundled" --version)"
    if [[ "$version_output" != *"$VERSION"* ]]; then
        echo "$bundled did not report version $VERSION: $version_output" >&2
        exit 1
    fi
done
"$ROOT_DIR/tools/package-agent-skills.sh" "$SKILLS_DIR" "$BUNDLE_RESOURCES/skills"

# Seal the bundle, then describe it. The manifest lists the command line and the MCP server with the SHA-256 of
# their final bytes. It does not list VidChopper itself: the manifest sits in the sealed resources, and the
# bundle's signature covers the main executable, so a hash of that executable recorded in the manifest could not
# be both final and inside the seal. Re-sealing is checked below to leave the listed hashes unchanged.
if ((DO_SIGN == 1)); then
    codesign --force --sign - "$BUNDLE_MACOS/VidChopperCLI"
    codesign --force --sign - "$BUNDLE_MACOS/VidChopperMCP"
    codesign --force --deep --sign - "$PACKAGE_APP"
fi
"$BUNDLE_MACOS/VidChopperCLI" agent manifest --root "$PACKAGE_APP/Contents" \
    --cli MacOS/VidChopperCLI --mcp MacOS/VidChopperMCP \
    --skill Resources/skills/vidchopper --skill Resources/skills/vidchopper-cli --skill Resources/skills/vidchopper-mcp \
    > "$BUNDLE_RESOURCES/vidchopper-install.json"
if ((DO_SIGN == 1)); then
    codesign --force --deep --sign - "$PACKAGE_APP"
    codesign --verify --deep --strict "$PACKAGE_APP"
fi
if ! "$BUNDLE_MACOS/VidChopperCLI" agent status --search "$PACKAGE_APP" | grep -q '"integrity": *"verified"'; then
    echo "The packaged app does not verify against its vidchopper-install.json." >&2
    exit 1
fi

if otool -L "$PACKAGE_APP/Contents/MacOS/VidChopper" \
    | grep -Eq '/Users/[^/]+/homebrew|/opt/homebrew|/usr/local/opt'; then
    echo "Packaged app still links to a developer-local library path." >&2
    exit 1
fi

ln -s /Applications "$IMAGE_ROOT/Applications"
cp "$ROOT_DIR/LICENSE" "$IMAGE_ROOT/LICENSE"
cp "$ROOT_DIR/packaging/macos/app/README.txt" "$IMAGE_ROOT/README.txt"
cp "$ROOT_DIR/packaging/macos/app/THIRD_PARTY_NOTICES.txt" "$IMAGE_ROOT/THIRD_PARTY_NOTICES.txt"
cp "$ROOT_DIR/packaging/macos/app/TRUST_GUIDANCE.txt" "$IMAGE_ROOT/TRUST_GUIDANCE.txt"

if [[ -n "$CLI_INPUT" ]]; then
    CLI_DEST="$IMAGE_ROOT/VidChopperCLI"
    case "$CLI_INPUT" in
        *.tar.gz|*.tgz)
            tar -xzf "$CLI_INPUT" -C "$IMAGE_ROOT"
            ;;
        *)
            if [[ -d "$CLI_INPUT" ]]; then
                ditto "$CLI_INPUT" "$CLI_DEST"
            elif [[ -x "$CLI_INPUT" ]]; then
                mkdir -p "$CLI_DEST"
                ditto "$CLI_INPUT" "$CLI_DEST/VidChopperCLI"
                cp "$ROOT_DIR/packaging/macos/cli/THIRD_PARTY_NOTICES.txt" "$CLI_DEST/THIRD_PARTY_NOTICES.txt"
                cp "$ROOT_DIR/packaging/macos/cli/Install CLI.command" "$CLI_DEST/Install CLI.command"
                chmod +x "$CLI_DEST/Install CLI.command"
            else
                echo "CLI input is not an executable, directory, or tar archive: $CLI_INPUT" >&2
                exit 1
            fi
        esac
fi

mkdir -p "$OUTPUT_DIR"
DMG_PATH="$OUTPUT_DIR/VidChopper-$VERSION-macos-$ARCHITECTURE.dmg"
CHECKSUM_PATH="$DMG_PATH.sha256"
if [[ -e "$DMG_PATH" ]]; then
    mv "$DMG_PATH" "$DMG_PATH.previous.$(date +%Y%m%d-%H%M%S)"
fi
if [[ -e "$CHECKSUM_PATH" ]]; then
    mv "$CHECKSUM_PATH" "$CHECKSUM_PATH.previous.$(date +%Y%m%d-%H%M%S)"
fi
hdiutil create -volname "VidChopper $VERSION" -srcfolder "$IMAGE_ROOT" -format UDZO -ov "$DMG_PATH"
dmg_hash="$(shasum -a 256 "$DMG_PATH" | awk '{ print $1 }')"
printf '%s *%s\n' "$dmg_hash" "$(basename "$DMG_PATH")" > "$CHECKSUM_PATH"

echo "Created $DMG_PATH"
echo "Checksum: $CHECKSUM_PATH"
if ((DO_SIGN == 1)); then
    echo "The app bundle is ad-hoc signed; it is not notarized or published."
else
    echo "The app bundle is unsigned; use --sign for an ad-hoc local signature."
fi
