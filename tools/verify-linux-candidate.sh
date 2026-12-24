#!/usr/bin/env bash
# Checks the exact bytes of a Linux command-line archive on a clean machine: once before FFmpeg is installed (--bare),
# then in full. The candidate files are never modified.
set -euo pipefail

VERSION=""
# The product version the packaged agent skills were released with.
SKILL_PRODUCT_VERSION="2.0.0"
CLI_ARCHIVE_PATH=""
EVIDENCE_PATH=""
BARE=0

usage() {
    cat <<'USAGE'
Usage: tools/verify-linux-candidate.sh --version VERSION --cli-archive PATH --evidence PATH
       tools/verify-linux-candidate.sh --version VERSION --cli-archive PATH --bare

--bare needs nothing but the base system and expects FFmpeg to be missing. The full check needs ffmpeg, ffprobe, jq,
readelf and strings, and writes machine-readable evidence.
USAGE
}

while (($# > 0)); do
    case "$1" in
        --version | --cli-archive | --evidence)
            if (($# < 2)); then
                echo "$1 requires a value" >&2
                exit 2
            fi
            case "$1" in
                --version) VERSION="$2" ;;
                --cli-archive) CLI_ARCHIVE_PATH="$2" ;;
                --evidence) EVIDENCE_PATH="$2" ;;
            esac
            shift
            ;;
        --bare)
            BARE=1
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
if [[ -z "$VERSION" || -z "$CLI_ARCHIVE_PATH" ]] || { ((BARE == 0)) && [[ -z "$EVIDENCE_PATH" ]]; }; then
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

if [[ "$(uname -s)" != "Linux" || "$(uname -m)" != "x86_64" ]]; then
    fail "Linux candidate verification requires Linux x86-64."
fi
if ((BARE == 0)); then
    for command_name in ffmpeg ffprobe jq readelf strings; do
        command -v "$command_name" >/dev/null 2>&1 || fail "Missing required command: $command_name"
    done
fi

ARCHIVE_NAME="$(basename "$CLI_ARCHIVE_PATH")"
[[ -f "$CLI_ARCHIVE_PATH" && -f "$CLI_ARCHIVE_PATH.sha256" ]] || fail "The archive or its .sha256 file is missing."
(cd "$(dirname "$CLI_ARCHIVE_PATH")" && sha256sum --check --status "$ARCHIVE_NAME.sha256") || fail "Checksum mismatch."
ARCHIVE_HASH="$(sha256sum "$CLI_ARCHIVE_PATH" | cut -d ' ' -f 1)"
pass "checksum"

WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/vidchopper-linux-candidate.XXXXXX")"
trap 'rm -rf "$WORK_DIR"' EXIT
# Nothing below reads or writes the real home folder.
export HOME="$WORK_DIR/home"
unset XDG_CONFIG_HOME
mkdir -p "$HOME"

# A folder with a space and letters outside ASCII, the way a person may name one.
EXTRACT_DIR="$WORK_DIR/Vidéo tools 工具"
mkdir -p "$EXTRACT_DIR"
tar -xzf "$CLI_ARCHIVE_PATH" -C "$EXTRACT_DIR"
PACKAGE="$EXTRACT_DIR/VidChopperCLI"
CLI="$PACKAGE/VidChopperCLI"
MCP="$PACKAGE/VidChopperMCP"
for required in VidChopperCLI VidChopperMCP install.sh README.txt LICENSE THIRD_PARTY_NOTICES.txt VERSION.txt \
    vidchopper-install.json licenses/yaml-cpp.txt licenses/nlohmann-json.txt licenses/gcc-runtime.txt \
    examples/chapter-config.json examples/chapter-config.yaml examples/chapter-config.schema.json \
    skills/manifest.json skills/README.md skills/vidchopper/SKILL.md skills/vidchopper-cli/SKILL.md \
    skills/vidchopper-mcp/SKILL.md; do
    [[ -s "$PACKAGE/$required" ]] || fail "The archive is missing $required."
done
[[ -x "$CLI" && -x "$MCP" && -x "$PACKAGE/install.sh" ]] || fail "A program lost its executable bit."
[[ -z "$(find "$PACKAGE" \( -iname '*ffmpeg*' -o -iname '*ffprobe*' -o -iname 'libQt*' \) -print)" ]] \
    || fail "The archive holds FFmpeg or Qt files."
[[ "$(find "$EXTRACT_DIR" -mindepth 1 -maxdepth 1 | wc -l)" == 1 ]] || fail "The archive has more than one top folder."
pass "inventory"

[[ "$("$CLI" --version)" == "VidChopperCLI $VERSION" ]] || fail "Wrong CLI version."
[[ "$("$MCP" --version)" == "VidChopperMCP $VERSION" ]] || fail "Wrong MCP server version."
help_text="$("$CLI" --help)"
[[ "$help_text" == *"VidChopperCLI <input-video>"* && "$help_text" != *".exe"* ]] \
    || fail "The help names a program that does not exist on Linux."
"$MCP" --describe >/dev/null
pass "version and help"

if ((BARE == 1)); then
    if command -v ffmpeg >/dev/null 2>&1; then
        fail "--bare expects a machine without FFmpeg."
    fi
    printf 'not a video' > "$WORK_DIR/video.mp4"
    code=0
    message="$("$CLI" "$WORK_DIR/video.mp4" "$PACKAGE/examples/chapter-config.json" 2>&1)" || code=$?
    [[ "$code" == 3 ]] || fail "Without FFmpeg the CLI should exit 3, got $code." "$message"
    [[ "$message" == *"sudo apt install ffmpeg"* && "$message" == *"6.1 through 9.x"* ]] \
        || fail "The missing FFmpeg message does not say what to install." "$message"
    pass "missing FFmpeg is explained"
    echo "Bare checks passed for $ARCHIVE_NAME ($ARCHIVE_HASH)."
    exit 0
fi

# ---- What the programs need from the system --------------------------------------------------------------------------

GLIBC_NEEDED=""
for executable in "$CLI" "$MCP"; do
    header="$(readelf -h "$executable")"
    [[ "$header" == *"Advanced Micro Devices X86-64"* ]] || fail "$executable is not x86-64."
    dynamic="$(readelf -d "$executable")"
    if grep -Eq 'RPATH|RUNPATH' <<<"$dynamic"; then
        fail "$executable carries a library search path." "$dynamic"
    fi
    needed="$(sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p' <<<"$dynamic")"
    unexpected="$(grep -Ev '^(libc|libm|ld-linux-x86-64)\.so\.[0-9]+$' <<<"$needed" || true)"
    [[ -z "$unexpected" ]] || fail "$executable needs more than glibc." "$unexpected"
    highest="$(readelf --version-info "$executable" | grep -Eo 'GLIBC_[0-9.]+' | sort -Vu | tail -n 1)"
    GLIBC_NEEDED="$(printf '%s\n%s\n' "$GLIBC_NEEDED" "${highest#GLIBC_}" | sort -V | tail -n 1)"
    if strings "$executable" | grep -En '(/home/|/root/|/tmp/|/opt/|/workspace|/build/|vcpkg)' > "$WORK_DIR/paths.txt"; then
        # The folders it may name: Homebrew's, where it looks for tools, the one the .deb installs the app in, and the
        # one that holds the sockets of open windows.
        if grep -Ev '/opt/homebrew/bin|/home/linuxbrew/.linuxbrew/bin|:/opt/vidchopper/VidChopper$|:/tmp/vidchopper-\{\}$' \
            "$WORK_DIR/paths.txt"; then
            fail "$executable names a folder of the machine that built it."
        fi
    fi
done
pass "dependency audit (glibc $GLIBC_NEEDED or newer, no other library)"

# ---- Skills and install manifest --------------------------------------------------------------------------------------

while IFS=$'\t' read -r relative expected; do
    [[ "$(sha256sum "$PACKAGE/skills/$relative" | cut -d ' ' -f 1)" == "$expected" ]] \
        || fail "skills/$relative does not match skills/manifest.json."
done < <(jq -r '.files[] | [.path, .sha256] | @tsv' "$PACKAGE/skills/manifest.json")
jq -e --arg version "$SKILL_PRODUCT_VERSION" '.productVersion == $version and (.skills | length == 3)' \
    "$PACKAGE/skills/manifest.json" >/dev/null || fail "The skills manifest is for another version."
jq -e --arg version "$VERSION" '
    .manifest_version == 1 and .product == "VidChopper" and .version == $version and
    .platform.os == "linux" and .platform.architecture == "x86_64" and (.skills | length == 3)
' "$PACKAGE/vidchopper-install.json" >/dev/null || fail "vidchopper-install.json does not describe this package."
status="$("$CLI" agent status --search "$PACKAGE")"
jq -e '.data.installation.selected.integrity == "verified" and .data.installation.selected.usable == true' \
    <<<"$status" >/dev/null || fail "Discovery did not verify the package." "$status"
pass "skills and install manifest"

desktop_config="$HOME/.config/Claude/claude_desktop_config.json"
mkdir -p "$(dirname "$desktop_config")"
printf '{\n  "globalShortcut": "Ctrl+Space"\n}\n' > "$desktop_config"
cp "$desktop_config" "$WORK_DIR/desktop-before.json"
registered="$("$CLI" agent register --client claude-desktop)" || fail "agent register failed." "$registered"
jq -e '.data.outcome == "registered" and .data.verification.ok == true' <<<"$registered" >/dev/null \
    || fail "agent register did not verify the server." "$registered"
jq -e '.mcpServers.vidchopper.command != null and .globalShortcut == "Ctrl+Space"' "$desktop_config" >/dev/null \
    || fail "agent register changed the wrong thing."
removed="$("$CLI" agent unregister --client claude-desktop)"
jq -e '.data.outcome == "removed"' <<<"$removed" >/dev/null || fail "agent unregister failed." "$removed"
jq -e --slurpfile before "$WORK_DIR/desktop-before.json" 'del(.mcpServers | select(. == {})) == $before[0]' \
    "$desktop_config" >/dev/null || fail "agent unregister left something behind."
pass "agent register and unregister"

# ---- Real media ------------------------------------------------------------------------------------------------------

MEDIA_DIR="$WORK_DIR/Médias 视频 & more"
mkdir -p "$MEDIA_DIR"
SOURCE_VIDEO="$MEDIA_DIR/Übung 01 🎬.mp4"
CHAPTER_FILE="$MEDIA_DIR/chapters.yaml"
ffmpeg -hide_banner -loglevel error -y -f lavfi -i testsrc2=size=320x180:rate=30 -f lavfi -i sine=frequency=440 \
    -t 6 -pix_fmt yuv420p -c:a aac "$SOURCE_VIDEO"
cat > "$CHAPTER_FILE" <<'YAML'
version: 1
chapters:
  - {name: "Opening: part 1/2", start: "00:00:00.000", end: "00:00:02.000"}
  - {name: "第二章", start: "00:00:02.000", end: "00:00:04.500"}
YAML
OUTPUT_DIR="$MEDIA_DIR/Übung 01 🎬_chapters"
SETTINGS="$HOME/.config/VidChopper/VidChopperCLI.ini"

"$CLI" "$SOURCE_VIDEO" "$CHAPTER_FILE" --dry-run > "$WORK_DIR/dry-run.txt"
grep -q 'Planned chapters: 2' "$WORK_DIR/dry-run.txt" || fail "The dry run did not plan 2 chapters."
[[ ! -e "$OUTPUT_DIR" && ! -e "$SETTINGS" ]] || fail "The dry run created something."
pass "dry run"

check_clips() {
    local manifest="$1"
    jq -e '.jobStatus == "success" and (.segments | length == 2)
        and all(.segments[]; .processState == "success" and .durationVerified == true)' "$manifest" >/dev/null \
        || fail "The manifest does not report two verified clips."
    local index=0 expected=(2.0 2.5) clip actual
    while IFS= read -r clip; do
        [[ -f "$clip" ]] || fail "Missing clip: $clip"
        actual="$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$clip")"
        awk -v a="$actual" -v e="${expected[index]}" 'BEGIN { d = a - e; exit (d < 0 ? -d : d) > 0.1 }' \
            || fail "$clip lasts $actual s, expected ${expected[index]} s."
        ffmpeg -nostdin -v error -xerror -i "$clip" -f null - || fail "$clip does not decode."
        index=$((index + 1))
    done < <(jq -r '.segments[].outputPath' "$manifest")
}
"$CLI" "$SOURCE_VIDEO" "$CHAPTER_FILE" --preset ultrafast --crf 40 > "$WORK_DIR/export.txt"
grep -q 'Summary: exported=2, failed=0, skipped=0' "$WORK_DIR/export.txt" || fail "The export did not succeed."
check_clips "$OUTPUT_DIR/vidchopper-manifest.json"
[[ -f "$OUTPUT_DIR/02 - 第二章.mp4" ]] || fail "The clip name lost its characters."
[[ -f "$SETTINGS" ]] || fail "The settings file is not under the XDG folder."
pass "export, manifest and clip durations"

mkdir -p "$WORK_DIR/xdg"
XDG_CONFIG_HOME="$WORK_DIR/xdg" "$CLI" "$SOURCE_VIDEO" "$CHAPTER_FILE" --preset ultrafast --crf 40 >/dev/null
[[ -f "$WORK_DIR/xdg/VidChopper/VidChopperCLI.ini" ]] || fail "XDG_CONFIG_HOME is not honored."
printf '[encoding]\nx264Crf=33\n' > "$SETTINGS"
"$CLI" "$SOURCE_VIDEO" "$CHAPTER_FILE" --dry-run | grep -q 'Effective CRF: 33' || fail "Stored settings are not read."
"$CLI" "$SOURCE_VIDEO" "$CHAPTER_FILE" --portable --dry-run | grep -q "CLI settings: $PACKAGE/" \
    || fail "--portable does not keep settings beside the executable."
pass "settings"

safe_dir="$MEDIA_DIR/safe clips"
result="$("$CLI" "$SOURCE_VIDEO" "$CHAPTER_FILE" --non-destructive --json --output-directory "$safe_dir" --preset ultrafast)"
jq -e '.ok == true and .data.status == "succeeded"' <<<"$result" >/dev/null || fail "The safe export failed." "$result"
before="$(find "$safe_dir" -type f -exec sha256sum {} + | sort)"
code=0
"$CLI" "$SOURCE_VIDEO" "$CHAPTER_FILE" --non-destructive --json --output-directory "$safe_dir" --preset ultrafast \
    > "$WORK_DIR/safe-again.json" || code=$?
after="$(find "$safe_dir" -type f -exec sha256sum {} + | sort)"
[[ "$code" == 1 && "$before" == "$after" ]] || fail "A repeated safe export must exit 1 and change nothing (exit $code)."
pass "safe mode"

mkdir -p "$WORK_DIR/old"
for tool in ffmpeg ffprobe; do
    printf '#!/bin/sh\necho "%s version 5.1.2 Copyright"\n' "$tool" > "$WORK_DIR/old/$tool"
    chmod +x "$WORK_DIR/old/$tool"
done
printf '[tools]\nffmpegPath=%s\nffprobePath=%s\n' "$WORK_DIR/old/ffmpeg" "$WORK_DIR/old/ffprobe" > "$WORK_DIR/old.ini"
code=0
message="$("$CLI" "$SOURCE_VIDEO" "$CHAPTER_FILE" --config "$WORK_DIR/old.ini" 2>&1)" || code=$?
[[ "$code" == 3 && "$message" == *"5.1.2"* && "$message" == *"6.1 through 9.x"* ]] \
    || fail "An unsupported FFmpeg is not refused with its version (exit $code)." "$message"
pass "unsupported FFmpeg is refused"

# ---- The MCP server over stdio, the way a client drives it ------------------------------------------------------------

mkfifo "$WORK_DIR/mcp-in"
"$MCP" --log-level error < "$WORK_DIR/mcp-in" > "$WORK_DIR/mcp-out" 2> "$WORK_DIR/mcp-err" &
server_pid=$!
exec 3> "$WORK_DIR/mcp-in"
mcp_call() {
    local id="$1" name="$2" arguments="$3" line=""
    jq -nc --argjson id "$id" --arg name "$name" --argjson arguments "$arguments" \
        '{jsonrpc:"2.0",id:$id,method:"tools/call",params:{name:$name,arguments:$arguments}}' >&3
    for _ in $(seq 1 600); do
        line="$(jq -c --argjson id "$id" 'select(.id == $id) | .result.structuredContent' "$WORK_DIR/mcp-out" 2>/dev/null | head -n 1)"
        if [[ -n "$line" ]]; then
            printf '%s\n' "$line"
            return 0
        fi
        sleep 0.1
    done
    fail "No MCP response to $name." "$(cat "$WORK_DIR/mcp-err")"
}
printf '%s\n' '{"jsonrpc":"2.0","id":0,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"candidate","version":"1"}}}' >&3
started="$(mcp_call 1 start_export "$(jq -nc --arg source "$SOURCE_VIDEO" --arg file "$CHAPTER_FILE" --arg out "$MEDIA_DIR/mcp clips" \
    '{jobs:[{source:$source,chapter_source:{kind:"file",path:$file},output_directory:$out}]}')")"
run_id="$(jq -r '.data.run_id // empty' <<<"$started")"
[[ -n "$run_id" ]] || fail "start_export did not start." "$started"
state=""
for id in $(seq 10 40); do
    progress="$(mcp_call "$id" get_export_status "$(jq -nc --arg run "$run_id" '{run_id:$run,wait_seconds:20}')")"
    if [[ "$(jq -r '.data.terminal' <<<"$progress")" == true ]]; then
        state="$(jq -r '.data.state' <<<"$progress")"
        break
    fi
done
[[ "$state" == succeeded ]] || fail "The MCP export ended as '$state'."
verified="$(mcp_call 50 verify_outputs "$(jq -nc --arg run "$run_id" '{run_id:$run}')")"
jq -e '.data.all_passed == true' <<<"$verified" >/dev/null || fail "verify_outputs disagrees." "$verified"
if [[ -n "$(find "/proc/$server_pid/fd" -lname 'socket:*')" ]]; then
    fail "The MCP server holds a socket."
fi
exec 3>&-
code=0
wait "$server_pid" || code=$?
[[ "$code" == 0 ]] || fail "The MCP server ended with exit code $code."
pass "MCP export"

"$PACKAGE/install.sh" > "$WORK_DIR/install.txt"
"$PACKAGE/install.sh" >> "$WORK_DIR/install.txt"
[[ "$("$HOME/.local/bin/vidchopper" --version)" == "VidChopperCLI $VERSION" ]] || fail "The installed CLI does not run."
[[ "$("$HOME/.local/bin/vidchopper-mcp" --version)" == "VidChopperMCP $VERSION" ]] || fail "The installed server does not run."
[[ "$(find "$HOME/.local/bin" -name '*.previous.*' | wc -l)" == 2 ]] || fail "install.sh did not keep the earlier copies."
pass "install.sh"

[[ "$(sha256sum "$CLI_ARCHIVE_PATH" | cut -d ' ' -f 1)" == "$ARCHIVE_HASH" ]] || fail "The candidate changed."

# shellcheck source=/dev/null
OS_NAME="$(. /etc/os-release && printf '%s' "$PRETTY_NAME")"
mkdir -p "$(dirname "$EVIDENCE_PATH")"
jq -n \
    --arg version "$VERSION" \
    --arg os "$OS_NAME" \
    --arg kernel "$(uname -r)" \
    --arg glibc "$(ldd --version | sed -n '1s/.* //p')" \
    --arg glibcNeeded "$GLIBC_NEEDED" \
    --arg ffmpeg "$(ffmpeg -version | sed -n '1p')" \
    --arg ffprobe "$(ffprobe -version | sed -n '1p')" \
    --arg timestamp "$(date -u '+%Y-%m-%dT%H:%M:%SZ')" \
    --arg name "$ARCHIVE_NAME" \
    --arg sha256 "$ARCHIVE_HASH" \
    --argjson size "$(stat -c '%s' "$CLI_ARCHIVE_PATH")" \
    '{
      schemaVersion: 1,
      productVersion: $version,
      host: { os: $os, kernel: $kernel, architecture: "x86_64", glibc: $glibc },
      requires: { glibc: $glibcNeeded },
      tools: { ffmpeg: $ffmpeg, ffprobe: $ffprobe },
      artifacts: [ { name: $name, size: $size, sha256: $sha256 } ],
      tests: [ $ARGS.positional[] | { name: ., outcome: "passed" } ],
      timestamp: $timestamp
    }' --args "${PASSED[@]}" > "$EVIDENCE_PATH"
echo "Linux candidate $ARCHIVE_NAME passed on $OS_NAME. Evidence: $EVIDENCE_PATH"
