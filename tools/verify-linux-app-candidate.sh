#!/usr/bin/env bash
# Checks the exact bytes of the Linux .deb and AppImage on a clean Ubuntu machine: installs the package, opens the app
# from both on X11 and Wayland, exports with the installed command line, and removes the package again. Needs root and
# changes the machine, so run it in a throwaway container or virtual machine. The candidate files are never modified.
set -euo pipefail

VERSION=""
DEB_PATH=""
APPIMAGE_PATH=""
EVIDENCE_PATH=""

usage() {
    cat <<'USAGE'
Usage: tools/verify-linux-app-candidate.sh --version VERSION --deb PATH --appimage PATH --evidence PATH

Run as root on a clean Ubuntu 24.04 or 26.04 without FFmpeg. Screenshots are written beside the evidence file.
USAGE
}

while (($# > 0)); do
    case "$1" in
        --version | --deb | --appimage | --evidence)
            if (($# < 2)); then
                echo "$1 requires a value" >&2
                exit 2
            fi
            case "$1" in
                --version) VERSION="$2" ;;
                --deb) DEB_PATH="$(realpath "$2")" ;;
                --appimage) APPIMAGE_PATH="$(realpath "$2")" ;;
                --evidence) EVIDENCE_PATH="$2" ;;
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
if [[ -z "$VERSION" || -z "$DEB_PATH" || -z "$APPIMAGE_PATH" || -z "$EVIDENCE_PATH" ]]; then
    usage >&2
    exit 2
fi

fail() {
    echo "FAILED: $1" >&2
    shift
    if (($# > 0)); then
        printf '%s\n' "$@" >&2
    fi
    exit 1
}

PASSED=()
pass() {
    echo "PASS: $1"
    PASSED+=("$1")
}

[[ "$(uname -s)" == "Linux" && "$(uname -m)" == "x86_64" ]] || fail "This check requires Linux x86-64."
[[ "$(id -u)" == 0 ]] || fail "This check installs a package and requires root."
if command -v ffmpeg >/dev/null 2>&1 || dpkg-query --status vidchopper >/dev/null 2>&1; then
    fail "This machine is not clean: it has FFmpeg or VidChopper."
fi
export DEBIAN_FRONTEND=noninteractive

for candidate in "$DEB_PATH" "$APPIMAGE_PATH"; do
    (cd "$(dirname "$candidate")" && sha256sum --check --status "$(basename "$candidate").sha256") \
        || fail "Checksum mismatch: $candidate"
done
DEB_HASH="$(sha256sum "$DEB_PATH" | cut -d ' ' -f 1)"
APPIMAGE_HASH="$(sha256sum "$APPIMAGE_PATH" | cut -d ' ' -f 1)"
pass "checksums"

WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/vidchopper-linux-app.XXXXXX")"
EVIDENCE_DIR="$(mkdir -p "$(dirname "$EVIDENCE_PATH")" && cd "$(dirname "$EVIDENCE_PATH")" && pwd)"
BACKGROUND=()
cleanup() {
    for pid in "${BACKGROUND[@]}"; do
        kill "$pid" 2>/dev/null || true
    done
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

# The app runs as an ordinary user, from folders with spaces and letters outside ASCII.
TEST_USER="vidchopper-check"
id "$TEST_USER" >/dev/null 2>&1 || useradd --create-home "$TEST_USER"
USER_HOME="$(getent passwd "$TEST_USER" | cut -d : -f 6)"
chmod 755 "$WORK_DIR"
MEDIA_DIR="$WORK_DIR/Médias 视频 & more"
mkdir -p "$MEDIA_DIR" "$WORK_DIR/run" "$WORK_DIR/shots"
chown -R "$TEST_USER" "$WORK_DIR"
chmod 700 "$WORK_DIR/run"
as_user() {
    setpriv --reuid="$TEST_USER" --regid="$(id -g "$TEST_USER")" --init-groups \
        env -i HOME="$USER_HOME" USER="$TEST_USER" PATH=/usr/local/bin:/usr/bin:/bin LANG=C.UTF-8 \
        XDG_RUNTIME_DIR="$WORK_DIR/run" "$@"
}

# The AppImage starts the app through its AppRun link, and the process carries that name.
APP_PROCESS='VidChopper|AppRun'

# ---- Install without FFmpeg -------------------------------------------------------------------------------------------

apt-get update -qq
apt-get install -y -qq --no-install-recommends "$DEB_PATH" > "$WORK_DIR/install.txt" 2>&1 \
    || fail "apt could not install the package." "$(tail -n 20 "$WORK_DIR/install.txt")"
[[ "$(dpkg-query --show --showformat='${Version} ${Architecture}' vidchopper)" == "$VERSION amd64" ]] \
    || fail "The installed version is wrong."
[[ -z "$(dpkg --verify vidchopper)" ]] || fail "The installed files do not match the package." "$(dpkg --verify vidchopper)"
unexpected="$(dpkg-query --listfiles vidchopper | grep -Ev \
    '^/\.$|^/opt(/vidchopper(/.*)?)?$|^/usr(/bin(/vidchopper(-mcp)?)?|/share(/(applications(/vidchopper\.desktop)?|doc(/vidchopper(/copyright)?)?|icons(/hicolor(/256x256(/apps(/vidchopper\.png)?)?)?)?))?)?$' || true)"
[[ -z "$unexpected" ]] || fail "The package puts files in unexpected places." "$unexpected"
if dpkg-query --listfiles vidchopper | grep -Ei 'ffmpeg|ffprobe'; then
    fail "The package holds FFmpeg files."
fi
if ldconfig -p | grep -F /opt/vidchopper; then
    fail "The package registers its libraries with the system."
fi
pass "install"

[[ "$(as_user vidchopper --version)" == "VidChopperCLI $VERSION" ]] || fail "Wrong command-line version."
[[ "$(as_user vidchopper-mcp --version)" == "VidChopperMCP $VERSION" ]] || fail "Wrong MCP server version."
printf 'not a video' > "$WORK_DIR/video.mp4"
code=0
message="$(as_user vidchopper "$WORK_DIR/video.mp4" /opt/vidchopper/examples/chapter-config.json 2>&1)" || code=$?
[[ "$code" == 3 && "$message" == *"sudo apt install ffmpeg"* ]] \
    || fail "Without FFmpeg the command line should say how to install it (exit $code)." "$message"
pass "command line and MCP server start, and missing FFmpeg is explained"

missing="$(find /opt/vidchopper -type f \( -name '*.so*' -o -name 'VidChopper*' \) ! -name 'libqgtk3.so' \
    -exec ldd {} \; 2>&1 | grep 'not found' || true)"
[[ -z "$missing" ]] || fail "A library is missing after install." "$missing"
foreign="$(ldd /opt/vidchopper/VidChopper | grep libQt6 | grep -v '/opt/vidchopper/lib/' || true)"
[[ -z "$foreign" ]] || fail "The app loads Qt from outside its folder." "$foreign"
as_user env QT_QPA_PLATFORM=offscreen timeout 6 /opt/vidchopper/VidChopper > "$WORK_DIR/bare.txt" 2>&1 && code=0 || code=$?
# 124 is timeout's own code: the window was still open when the time was up.
[[ "$code" == 124 && ! -s "$WORK_DIR/bare.txt" ]] || fail "The app does not stay open without FFmpeg (exit $code)." "$(cat "$WORK_DIR/bare.txt")"
pass "libraries, and the app opens without FFmpeg"

# ---- The app on X11 and Wayland --------------------------------------------------------------------------------------

apt-get install -y -qq --no-install-recommends ffmpeg jq python3 xvfb weston openbox fuse3 x11-utils imagemagick \
    desktop-file-utils libglib2.0-bin file > "$WORK_DIR/tools.txt" 2>&1 \
    || fail "apt could not install the test tools." "$(tail -n 20 "$WORK_DIR/tools.txt")"
SOURCE_VIDEO="$MEDIA_DIR/Übung 01 🎬.mp4"
as_user ffmpeg -hide_banner -loglevel error -y -f lavfi -i testsrc2=size=640x360:rate=30 -f lavfi -i sine=frequency=440 \
    -t 6 -pix_fmt yuv420p -c:a aac "$SOURCE_VIDEO"
desktop-file-validate /usr/share/applications/vidchopper.desktop
file /usr/share/icons/hicolor/256x256/apps/vidchopper.png | grep -q '256 x 256' || fail "The menu icon is wrong."

as_user Xvfb :97 -screen 0 1280x800x24 > "$WORK_DIR/xvfb.txt" 2>&1 &
BACKGROUND+=($!)
sleep 2
as_user env DISPLAY=:97 openbox > "$WORK_DIR/openbox.txt" 2>&1 &
BACKGROUND+=($!)
sleep 1

# opens NAME COMMAND...: starts the app with a video, waits until its pictures are there, and stops it. The screenshot
# must show a drawn window.
opens() {
    local name="$1" ready="$WORK_DIR/run/$1.ready" shot="$WORK_DIR/shots/$1.png" pid colors
    shift
    as_user "$@" --demo-scene=workspace --demo-source="$SOURCE_VIDEO" --window-size=1200x740 \
        --demo-ready-file="$ready" > "$WORK_DIR/$name.txt" 2>&1 &
    pid=$!
    for _ in $(seq 1 150); do
        [[ -s "$ready" ]] && break
        kill -0 "$pid" 2>/dev/null || break
        sleep 0.2
    done
    [[ -s "$ready" ]] || fail "The app did not open: $name." "$(cat "$WORK_DIR/$name.txt")"
    sleep 1
    if [[ "$name" == *wayland* ]]; then
        # Weston's headless backend has no screen to photograph; a connected Wayland window is the check.
        grep -aq 'libqwayland' "/proc/$(pgrep -u "$TEST_USER" -x "$APP_PROCESS" | head -n 1)/maps" \
            || fail "The app did not use Wayland: $name."
    else
        as_user env DISPLAY=:97 import -window root "$shot"
        colors="$(identify -format '%k' "$shot")"
        ((colors > 200)) || fail "The window is blank: $name ($colors colours)."
        cp "$shot" "$EVIDENCE_DIR/$name.png"
        as_user env DISPLAY=:97 xprop -root _NET_CLIENT_LIST | grep -q '0x' || fail "No window is open: $name."
    fi
    if grep -Ei 'could not|cannot|failed|error while loading' "$WORK_DIR/$name.txt"; then
        fail "The app reported a problem: $name."
    fi
    pkill -u "$TEST_USER" -x "$APP_PROCESS" || true
    wait "$pid" 2>/dev/null || true
}
opens deb-x11 env DISPLAY=:97 /opt/vidchopper/VidChopper
pass "the installed app on X11"

as_user env DISPLAY=:97 gio launch /usr/share/applications/vidchopper.desktop > "$WORK_DIR/menu.txt" 2>&1 || true
for _ in $(seq 1 50); do
    window="$(as_user env DISPLAY=:97 xprop -root _NET_CLIENT_LIST | grep -o '0x[0-9a-f]*' \
        | while read -r id; do as_user env DISPLAY=:97 xprop -id "$id" WM_CLASS; done 2>/dev/null || true)"
    [[ "$window" == *VidChopper* ]] && break
    sleep 0.2
done
[[ "$window" == *VidChopper* ]] || fail "The menu entry does not open the app." "$(cat "$WORK_DIR/menu.txt")"
pkill -u "$TEST_USER" -x "$APP_PROCESS" || true
pass "the menu entry"

as_user weston --backend=headless --socket=vidchopper-check --idle-time=0 > "$WORK_DIR/weston.txt" 2>&1 &
BACKGROUND+=($!)
sleep 3
opens deb-wayland env WAYLAND_DISPLAY=vidchopper-check QT_QPA_PLATFORM=wayland /opt/vidchopper/VidChopper
pass "the installed app on Wayland"

APPIMAGE_DIR="$WORK_DIR/Vidéo tools 工具"
mkdir -p "$APPIMAGE_DIR"
APPIMAGE="$APPIMAGE_DIR/$(basename "$APPIMAGE_PATH")"
install -m 755 "$APPIMAGE_PATH" "$APPIMAGE"
chown -R "$TEST_USER" "$APPIMAGE_DIR"
# Ubuntu desktops can mount an AppImage. Many containers cannot, and the runtime then unpacks itself to a temporary folder.
appimage_mode="mounted"
appimage_environment=()
mounted_at="$(as_user timeout 3 "$APPIMAGE" --appimage-mount 2>/dev/null || true)"
if [[ "$mounted_at" != */.mount_* ]]; then
    appimage_mode="unpacked"
    appimage_environment=(APPIMAGE_EXTRACT_AND_RUN=1)
fi

# ---- The installed command line and the agent setup --------------------------------------------------------------------

status="$(as_user vidchopper agent status)"
jq -e '.data.installation.selected | .integrity == "verified" and .usable == true' <<<"$status" >/dev/null \
    || fail "The install does not verify." "$status"
cat > "$MEDIA_DIR/chapters.yaml" <<'YAML'
version: 1
chapters:
  - {name: "Opening: part 1/2", start: "00:00:00.000", end: "00:00:02.000"}
  - {name: "第二章", start: "00:00:02.000", end: "00:00:04.500"}
YAML
as_user vidchopper "$SOURCE_VIDEO" "$MEDIA_DIR/chapters.yaml" --preset ultrafast --crf 40 > "$WORK_DIR/export.txt"
jq -e '.jobStatus == "success" and (.segments | length == 2) and all(.segments[]; .durationVerified == true)' \
    "$MEDIA_DIR/Übung 01 🎬_chapters/vidchopper-manifest.json" >/dev/null || fail "The export did not make two verified clips."
pass "agent setup and a two-clip export"
install -m 644 "$(dirname "${BASH_SOURCE[0]}")/verify-live-window.py" "$WORK_DIR/verify-live-window.py"
as_user env DISPLAY=:97 python3 "$WORK_DIR/verify-live-window.py" --cli /usr/bin/vidchopper --folder "$MEDIA_DIR/live" \
    > "$WORK_DIR/live.txt" 2>&1 || fail "Live editing in the installed app failed." "$(cat "$WORK_DIR/live.txt")"
cat "$WORK_DIR/live.txt"
pass "live editing in the installed app"

# ---- Remove, then the AppImage alone -----------------------------------------------------------------------------------

apt-get install -y -qq --reinstall --no-install-recommends "$DEB_PATH" > "$WORK_DIR/reinstall.txt" 2>&1 \
    || fail "Installing over an existing install failed." "$(tail -n 20 "$WORK_DIR/reinstall.txt")"
settings_before="$(cd "$USER_HOME" && find .config -type f -exec sha256sum {} + | sort)"
[[ -n "$settings_before" ]] || fail "The app and the command line saved no settings to compare."
apt-get remove -y -qq vidchopper > "$WORK_DIR/remove.txt" 2>&1 || fail "apt could not remove the package."
for leftover in /opt/vidchopper /usr/bin/vidchopper /usr/bin/vidchopper-mcp /usr/share/applications/vidchopper.desktop \
    /usr/share/icons/hicolor/256x256/apps/vidchopper.png /usr/share/doc/vidchopper; do
    [[ ! -e "$leftover" && ! -L "$leftover" ]] || fail "Removing the package left $leftover."
done
[[ "$(cd "$USER_HOME" && find .config -type f -exec sha256sum {} + | sort)" == "$settings_before" ]] \
    || fail "Removing the package changed the user's settings."
[[ -f "$MEDIA_DIR/Übung 01 🎬_chapters/vidchopper-manifest.json" ]] || fail "Removing the package deleted clips."
pass "reinstall and remove"

opens appimage-x11 env DISPLAY=:97 "${appimage_environment[@]}" "$APPIMAGE"
opens appimage-wayland env WAYLAND_DISPLAY=vidchopper-check QT_QPA_PLATFORM=wayland "${appimage_environment[@]}" "$APPIMAGE"
pass "the AppImage on X11 and Wayland, $appimage_mode"

[[ "$(sha256sum "$DEB_PATH" "$APPIMAGE_PATH" | cut -d ' ' -f 1 | paste -sd ' ')" == "$DEB_HASH $APPIMAGE_HASH" ]] \
    || fail "A candidate changed."

# shellcheck source=/dev/null
OS_NAME="$(. /etc/os-release && printf '%s' "$PRETTY_NAME")"
jq -n \
    --arg version "$VERSION" \
    --arg os "$OS_NAME" \
    --arg glibc "$(ldd --version | sed -n '1s/.* //p')" \
    --arg ffmpeg "$(ffmpeg -version | sed -n '1p')" \
    --arg appimage "$appimage_mode" \
    --arg timestamp "$(date -u '+%Y-%m-%dT%H:%M:%SZ')" \
    --arg deb "$(basename "$DEB_PATH")" \
    --arg debHash "$DEB_HASH" \
    --argjson debSize "$(stat -c '%s' "$DEB_PATH")" \
    --arg image "$(basename "$APPIMAGE_PATH")" \
    --arg imageHash "$APPIMAGE_HASH" \
    --argjson imageSize "$(stat -c '%s' "$APPIMAGE_PATH")" \
    '{
      schemaVersion: 1,
      productVersion: $version,
      host: { os: $os, architecture: "x86_64", glibc: $glibc },
      tools: { ffmpeg: $ffmpeg },
      appImage: $appimage,
      artifacts: [
        { name: $deb, size: $debSize, sha256: $debHash },
        { name: $image, size: $imageSize, sha256: $imageHash }
      ],
      tests: [ $ARGS.positional[] | { name: ., outcome: "passed" } ],
      timestamp: $timestamp
    }' --args "${PASSED[@]}" > "$EVIDENCE_PATH"
echo "Linux app candidates passed on $OS_NAME. Evidence: $EVIDENCE_PATH"
