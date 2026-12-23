#!/usr/bin/env bash
# Builds the Linux x86-64 desktop packages: the .deb with the app, the command line, the MCP server and the skills, and
# the AppImage with the app. Run it on Ubuntu 24.04, the oldest supported release, after tools/package-linux-cli.sh.
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="1.5.0"
BUILD_DIR="$ROOT_DIR/build/linux-gui-release"
QT_DIR="${Qt6_ROOT:-}"
CLI_ARCHIVE="$ROOT_DIR/dist/linux/VidChopper-$VERSION-linux-x64-cli.tar.gz"
OUTPUT_DIR="${VIDCHOPPER_OUTPUT_DIR:-$ROOT_DIR/dist/linux}"
APPIMAGE_RUNTIME="${VIDCHOPPER_APPIMAGE_RUNTIME:-}"
APPIMAGE_RUNTIME_URL="https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64"
APPIMAGE_RUNTIME_SHA256="2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d"
# Every packaged file gets this time, so packaging the same programs twice gives the same bytes.
SOURCE_EPOCH="${SOURCE_DATE_EPOCH:-$(git -C "$ROOT_DIR" log -1 --format=%ct)}"
DO_BUILD=0

usage() {
    cat <<'USAGE'
Usage: tools/package-linux-app.sh [options]

Package VidChopper for Linux x86-64 as a .deb and an AppImage, with Qt and without ffmpeg or ffprobe. Qt6_ROOT names the
Qt folder the app was built with. The command line and the MCP server come from the command-line archive, so every Linux
package carries the same programs.

Options:
  --build                  Configure and build the linux-gui-release preset first.
  --cli-archive PATH       The archive from tools/package-linux-cli.sh (default: in dist/linux).
  --appimage-runtime PATH  The AppImage runtime file, instead of downloading the pinned release.
  --output-dir PATH        Write the packages and checksums under PATH (default: dist/linux).
  --help                   Show this help.
USAGE
}

fail() {
    echo "$1" >&2
    exit 1
}

while (($# > 0)); do
    case "$1" in
        --build)
            DO_BUILD=1
            ;;
        --cli-archive | --appimage-runtime | --output-dir)
            if (($# < 2)); then
                echo "$1 requires a path" >&2
                exit 2
            fi
            case "$1" in
                --cli-archive) CLI_ARCHIVE="$2" ;;
                --appimage-runtime) APPIMAGE_RUNTIME="$2" ;;
                --output-dir) OUTPUT_DIR="$2" ;;
            esac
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
    fail "The Linux packages are built on Linux x86-64."
fi
for required_command in curl desktop-file-validate dpkg-deb dpkg-shlibdeps ldd mksquashfs patchelf sha256sum strip; do
    command -v "$required_command" >/dev/null 2>&1 || fail "Missing required command: $required_command"
done
[[ -d "$QT_DIR/plugins/platforms" ]] || fail "Set Qt6_ROOT to the Qt folder the app is built with."
[[ -f "$CLI_ARCHIVE" ]] || fail "Command-line archive not found: $CLI_ARCHIVE. Build it with tools/package-linux-cli.sh."
if ((DO_BUILD == 1)); then
    (
        cd "$ROOT_DIR"
        cmake --fresh --preset linux-gui-release
        cmake --build --preset linux-gui-release --target VidChopper --parallel "${VIDCHOPPER_BUILD_JOBS:-4}"
    )
fi
[[ -x "$BUILD_DIR/VidChopper" ]] || fail "Executable not found: $BUILD_DIR/VidChopper. Build it with --build."

STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/vidchopper-app-package.XXXXXX")"
trap 'rm -rf "$STAGE_DIR"' EXIT

# ---- The app with its libraries, shared by both packages --------------------------------------------------------------

APP="$STAGE_DIR/app"
mkdir -p "$APP/lib" "$APP/plugins" "$APP/licenses"
strip -o "$APP/VidChopper" "$BUILD_DIR/VidChopper"
patchelf --set-rpath "\$ORIGIN/lib" "$APP/VidChopper"
printf '[Paths]\nPrefix = .\nLibraries = lib\nPlugins = plugins\n' > "$APP/qt.conf"

# X11 and Wayland windows, drawing without a screen, the desktop's own file dialogs, input methods, and the pictures
# the window shows.
PLUGINS=(
    platforms/libqxcb.so platforms/libqwayland-generic.so platforms/libqwayland-egl.so platforms/libqoffscreen.so
    platformthemes/libqgtk3.so platformthemes/libqxdgdesktopportal.so
    platforminputcontexts/libcomposeplatforminputcontextplugin.so platforminputcontexts/libibusplatforminputcontextplugin.so
    xcbglintegrations/libqxcb-egl-integration.so xcbglintegrations/libqxcb-glx-integration.so
    wayland-shell-integration/libxdg-shell.so wayland-decoration-client/libbradient.so
    wayland-graphics-integration-client/libqt-plugin-wayland-egl.so
    imageformats/libqjpeg.so imageformats/libqsvg.so iconengines/libqsvgicon.so
)
for plugin in "${PLUGINS[@]}"; do
    [[ -f "$QT_DIR/plugins/$plugin" ]] || fail "This Qt has no $plugin."
    mkdir -p "$APP/plugins/$(dirname "$plugin")"
    cp "$QT_DIR/plugins/$plugin" "$APP/plugins/$plugin"
done

# The Qt libraries those files need, and the X11 helper libraries that a desktop does not always have. Everything else
# comes from the system.
declare -A LIBRARY_PACKAGES=()
while IFS= read -r library; do
    cp -L "$library" "$APP/lib/$(basename "$library")"
    if [[ "$library" != "$QT_DIR"/* ]]; then
        owner="$(dpkg-query --search "$(basename "$library")" | sed -n '1s/:.*//p')"
        LIBRARY_PACKAGES["$owner"]=1
        patchelf --set-rpath "\$ORIGIN" "$APP/lib/$(basename "$library")"
    fi
done < <(
    LD_LIBRARY_PATH="$QT_DIR/lib" ldd "$BUILD_DIR/VidChopper" "${PLUGINS[@]/#/$QT_DIR/plugins/}" \
        | awk -v qt="$QT_DIR/lib/" '$2 == "=>" && (index($3, qt) == 1 || $1 ~ /^libxcb-|^libxkbcommon/) { print $3 }' | sort -u
)
[[ -f "$APP/lib/libQt6Widgets.so.6" && -f "$APP/lib/libxcb-cursor.so.0" ]] || fail "The library list is incomplete."

cp "$ROOT_DIR/LICENSE" "$ROOT_DIR/packaging/linux/app/README.txt" \
    "$ROOT_DIR/packaging/linux/app/THIRD_PARTY_NOTICES.txt" "$APP/"
cp /usr/share/common-licenses/LGPL-3 "$APP/licenses/lgpl-3.txt"
cp /usr/share/common-licenses/GPL-3 "$APP/licenses/gpl-3.txt"
cp "$(compgen -G '/usr/share/doc/libicu[0-9]*/copyright' | head -n 1)" "$APP/licenses/icu.txt"
for package in "${!LIBRARY_PACKAGES[@]}"; do
    case "$package" in
        libxkbcommon*) name="libxkbcommon" ;;
        *) name="$package" ;;
    esac
    cp "/usr/share/doc/$package/copyright" "$APP/licenses/$name.txt"
done
mkdir "$STAGE_DIR/cli"
tar -xzf "$CLI_ARCHIVE" -C "$STAGE_DIR/cli" --strip-components=1
cp "$STAGE_DIR"/cli/licenses/* "$APP/licenses/"

reported="$(env -i HOME="$STAGE_DIR" "$STAGE_DIR/cli/VidChopperCLI" --version)"
[[ "$reported" == "VidChopperCLI $VERSION" ]] || fail "Expected VidChopperCLI $VERSION, got: $reported"
if grep -aq "$QT_DIR\|$ROOT_DIR" "$APP/VidChopper"; then
    fail "VidChopper names a folder of the machine that built it."
fi
normalize() {
    find "$1" -type d -exec chmod 755 {} +
    find "$1" -type f -exec chmod 644 {} +
    find "$1" -type f \( -name 'VidChopper' -o -name 'VidChopperCLI' -o -name 'VidChopperMCP' \) -exec chmod 755 {} +
    find "$1" -exec touch --no-dereference --date="@$SOURCE_EPOCH" {} +
}
mkdir -p "$OUTPUT_DIR"
publish() {
    local built="$1" name="$2" path
    for path in "$OUTPUT_DIR/$name" "$OUTPUT_DIR/$name.sha256"; do
        if [[ -e "$path" ]]; then
            mv "$path" "$path.previous.$(date +%Y%m%d-%H%M%S)"
        fi
    done
    mv "$built" "$OUTPUT_DIR/$name"
    (cd "$OUTPUT_DIR" && sha256sum --binary "$name" > "$name.sha256")
    echo "Created $OUTPUT_DIR/$name"
    cat "$OUTPUT_DIR/$name.sha256"
}

# ---- AppImage ---------------------------------------------------------------------------------------------------------

APPDIR="$STAGE_DIR/VidChopper.AppDir"
mkdir -p "$APPDIR/usr/share/icons/hicolor/256x256/apps"
cp -r "$APP" "$APPDIR/vidchopper"
rm "$APPDIR/vidchopper/licenses/gcc-runtime.txt"
ln -s vidchopper/VidChopper "$APPDIR/AppRun"
sed 's|^Exec=.*|Exec=VidChopper|' "$ROOT_DIR/packaging/linux/app/vidchopper.desktop" > "$APPDIR/vidchopper.desktop"
printf 'X-AppImage-Version=%s\n' "$VERSION" >> "$APPDIR/vidchopper.desktop"
desktop-file-validate "$APPDIR/vidchopper.desktop"
cp "$ROOT_DIR/resources/app_icon.png" "$APPDIR/vidchopper.png"
cp "$ROOT_DIR/resources/app_icon.png" "$APPDIR/usr/share/icons/hicolor/256x256/apps/vidchopper.png"
ln -s vidchopper.png "$APPDIR/.DirIcon"
normalize "$APPDIR"

if [[ -z "$APPIMAGE_RUNTIME" ]]; then
    APPIMAGE_RUNTIME="$STAGE_DIR/runtime"
    curl --fail --silent --show-error --location --retry 3 --output "$APPIMAGE_RUNTIME" "$APPIMAGE_RUNTIME_URL"
fi
echo "$APPIMAGE_RUNTIME_SHA256  $APPIMAGE_RUNTIME" | sha256sum --check --status || fail "The AppImage runtime is not the pinned one."
env -u SOURCE_DATE_EPOCH mksquashfs "$APPDIR" "$STAGE_DIR/app.squashfs" -root-owned -noappend -no-xattrs -comp zstd \
    -Xcompression-level 19 -mkfs-time "$SOURCE_EPOCH" -all-time "$SOURCE_EPOCH" -quiet -no-progress
cat "$APPIMAGE_RUNTIME" "$STAGE_DIR/app.squashfs" > "$STAGE_DIR/VidChopper.AppImage"
chmod 755 "$STAGE_DIR/VidChopper.AppImage"
publish "$STAGE_DIR/VidChopper.AppImage" "VidChopper-$VERSION-linux-x64.AppImage"

# ---- Ubuntu package ----------------------------------------------------------------------------------------------------

DEB="$STAGE_DIR/deb"
INSTALLED="$DEB/opt/vidchopper"
mkdir -p "$DEB/DEBIAN" "$DEB/opt" "$DEB/usr/bin" "$DEB/usr/share/applications" "$DEB/usr/share/doc/vidchopper" \
    "$DEB/usr/share/icons/hicolor/256x256/apps"
cp -r "$APP" "$INSTALLED"
cp "$STAGE_DIR/cli/VidChopperCLI" "$STAGE_DIR/cli/VidChopperMCP" "$INSTALLED/"
cp -r "$STAGE_DIR/cli/skills" "$STAGE_DIR/cli/examples" "$INSTALLED/"
ln -s /opt/vidchopper/VidChopperCLI "$DEB/usr/bin/vidchopper"
ln -s /opt/vidchopper/VidChopperMCP "$DEB/usr/bin/vidchopper-mcp"
cp "$ROOT_DIR/packaging/linux/app/vidchopper.desktop" "$DEB/usr/share/applications/"
desktop-file-validate "$DEB/usr/share/applications/vidchopper.desktop"
cp "$ROOT_DIR/resources/app_icon.png" "$DEB/usr/share/icons/hicolor/256x256/apps/vidchopper.png"
cat "$ROOT_DIR/LICENSE" "$ROOT_DIR/packaging/linux/app/THIRD_PARTY_NOTICES.txt" \
    | sed 's|licenses/|/opt/vidchopper/licenses/|g' > "$DEB/usr/share/doc/vidchopper/copyright"

# What the system must provide. The GTK theme is only loaded on desktops that already have GTK.
mkdir -p "$STAGE_DIR/dependencies/debian"
printf 'Source: vidchopper\n\nPackage: vidchopper\nArchitecture: amd64\n' > "$STAGE_DIR/dependencies/debian/control"
mapfile -t elf_files < <(find "$INSTALLED" -type f \( -name '*.so*' -o -name 'VidChopper*' \) ! -name 'libqgtk3.so')
depends="$(cd "$STAGE_DIR/dependencies" \
    && dpkg-shlibdeps -O -l"$INSTALLED/lib" --ignore-missing-info "${elf_files[@]}" 2> "$STAGE_DIR/shlibdeps.log" \
    | sed -n 's/^shlibs:Depends=//p')"
if [[ "$depends" != *"libc6 (>= 2."* ]]; then
    cat "$STAGE_DIR/shlibdeps.log" >&2
    fail "The dependency list is incomplete: $depends"
fi

chmod 755 "$INSTALLED"/VidChopper*
"$INSTALLED/VidChopperCLI" agent manifest --root "$INSTALLED" --gui VidChopper --cli VidChopperCLI --mcp VidChopperMCP \
    --skill skills/vidchopper --skill skills/vidchopper-cli --skill skills/vidchopper-mcp \
    > "$STAGE_DIR/vidchopper-install.json"
mv "$STAGE_DIR/vidchopper-install.json" "$INSTALLED/vidchopper-install.json"
cat > "$DEB/DEBIAN/control" <<CONTROL
Package: vidchopper
Version: $VERSION
Architecture: amd64
Maintainer: VidChopper <127160473+devin-thomas@users.noreply.github.com>
Installed-Size: $(du -sk --apparent-size "$DEB" | cut -f 1)
Depends: $depends
Recommends: ffmpeg (>= 7:6.1)
Section: video
Priority: optional
Homepage: https://vidchopper.app
Description: Cut a video into chapters
 VidChopper cuts a video into one clip per chapter with FFmpeg. The window shows
 the frame on each side of every cut. The package also has the vidchopper command
 line and vidchopper-mcp, a local server for AI agents.
CONTROL
normalize "$DEB"
(cd "$DEB" && find opt usr -type f -print0 | sort -z | xargs -0 md5sum > DEBIAN/md5sums)
chmod 644 "$DEB/DEBIAN/md5sums"
SOURCE_DATE_EPOCH="$SOURCE_EPOCH" dpkg-deb --root-owner-group -Zxz --build "$DEB" "$STAGE_DIR/vidchopper.deb" >/dev/null
publish "$STAGE_DIR/vidchopper.deb" "VidChopper-$VERSION-linux-x64.deb"
