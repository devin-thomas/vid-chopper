#!/usr/bin/env bash
set -euo pipefail

VERSION=""
DMG_PATH=""
CLI_ARCHIVE_PATH=""
EVIDENCE_PATH=""

usage() {
    cat <<'USAGE'
Usage: tools/verify-macos-candidate.sh --version VERSION --dmg PATH --cli-archive PATH --evidence PATH

Verify exact VidChopper macOS candidate bytes on an Apple Silicon Mac and write
machine-readable evidence. The candidate files are never modified.
USAGE
}

while (($# > 0)); do
    case "$1" in
        --version|--dmg|--cli-archive|--evidence)
            if (($# < 2)); then
                echo "$1 requires a value" >&2
                exit 2
            fi
            case "$1" in
                --version) VERSION="$2" ;;
                --dmg) DMG_PATH="$2" ;;
                --cli-archive) CLI_ARCHIVE_PATH="$2" ;;
                --evidence) EVIDENCE_PATH="$2" ;;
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

if [[ -z "$VERSION" || -z "$DMG_PATH" || -z "$CLI_ARCHIVE_PATH" || -z "$EVIDENCE_PATH" ]]; then
    usage >&2
    exit 2
fi

for command_name in codesign ditto ffmpeg ffprobe file hdiutil jq lipo otool shasum tar; do
    if ! command -v "$command_name" >/dev/null 2>&1; then
        echo "Missing required command: $command_name" >&2
        exit 1
    fi
done

if [[ "$(uname -s)" != "Darwin" || "$(uname -m)" != "arm64" ]]; then
    echo "macOS candidate verification requires an Apple Silicon Mac." >&2
    exit 1
fi

for candidate_path in "$DMG_PATH" "$CLI_ARCHIVE_PATH"; do
    if [[ ! -f "$candidate_path" ]]; then
        echo "Candidate file not found: $candidate_path" >&2
        exit 1
    fi
    if [[ ! -f "${candidate_path}.sha256" ]]; then
        echo "Candidate checksum not found: ${candidate_path}.sha256" >&2
        exit 1
    fi
done

checksum_hash() {
    awk 'NR == 1 { print $1 }' "$1"
}

verify_checksum_pair() {
    local candidate_path="$1"
    local checksum_path="${candidate_path}.sha256"
    local expected_hash
    local recorded_name
    local actual_hash
    expected_hash="$(checksum_hash "$checksum_path")"
    recorded_name="$(awk 'NR == 1 { print $2 }' "$checksum_path")"
    recorded_name="${recorded_name#\*}"
    actual_hash="$(shasum -a 256 "$candidate_path" | awk '{ print $1 }')"
    if [[ "$expected_hash" != "$actual_hash" ]]; then
        echo "Checksum mismatch for $candidate_path" >&2
        exit 1
    fi
    if [[ "$(basename "$recorded_name")" != "$(basename "$candidate_path")" ]]; then
        echo "Checksum filename mismatch for $candidate_path: $recorded_name" >&2
        exit 1
    fi
}

verify_checksum_pair "$DMG_PATH"
verify_checksum_pair "$CLI_ARCHIVE_PATH"
ORIGINAL_DMG_HASH="$(shasum -a 256 "$DMG_PATH" | awk '{ print $1 }')"
ORIGINAL_CLI_HASH="$(shasum -a 256 "$CLI_ARCHIVE_PATH" | awk '{ print $1 }')"

WORK_DIR="$(mktemp -d "${TMPDIR:-/tmp}/vidchopper-macos-candidate.XXXXXX")"
MOUNT_DIR="$WORK_DIR/mounted"
GUI_PID=""
MOUNTED=0

cleanup() {
    if [[ -n "$GUI_PID" ]] && kill -0 "$GUI_PID" 2>/dev/null; then
        kill "$GUI_PID" 2>/dev/null || true
        wait "$GUI_PID" 2>/dev/null || true
    fi
    if ((MOUNTED == 1)); then
        hdiutil detach "$MOUNT_DIR" -quiet >/dev/null 2>&1 || true
    fi
    rm -rf "$WORK_DIR"
}
trap cleanup EXIT

mkdir -p "$MOUNT_DIR" "$(dirname "$EVIDENCE_PATH")"
hdiutil attach -readonly -nobrowse -mountpoint "$MOUNT_DIR" "$DMG_PATH" >/dev/null
MOUNTED=1

MOUNTED_APP="$MOUNT_DIR/VidChopper.app"
MOUNTED_CLI_DIR="$MOUNT_DIR/VidChopperCLI"
for required_path in \
    "$MOUNTED_APP/Contents/MacOS/VidChopper" \
    "$MOUNTED_APP/Contents/MacOS/VidChopperCLI" \
    "$MOUNTED_APP/Contents/MacOS/VidChopperMCP" \
    "$MOUNTED_APP/Contents/Resources/vidchopper-install.json" \
    "$MOUNTED_APP/Contents/Resources/skills/manifest.json" \
    "$MOUNTED_APP/Contents/Resources/skills/vidchopper/SKILL.md" \
    "$MOUNTED_APP/Contents/Resources/skills/vidchopper-cli/SKILL.md" \
    "$MOUNTED_APP/Contents/Resources/skills/vidchopper-mcp/SKILL.md" \
    "$MOUNTED_CLI_DIR/VidChopperCLI" \
    "$MOUNTED_CLI_DIR/VidChopperMCP" \
    "$MOUNTED_CLI_DIR/vidchopper-install.json" \
    "$MOUNTED_CLI_DIR/skills/manifest.json" \
    "$MOUNTED_CLI_DIR/skills/vidchopper/SKILL.md" \
    "$MOUNTED_CLI_DIR/skills/vidchopper-cli/SKILL.md" \
    "$MOUNTED_CLI_DIR/skills/vidchopper-mcp/SKILL.md" \
    "$MOUNTED_CLI_DIR/Install CLI.command" \
    "$MOUNT_DIR/Applications" \
    "$MOUNT_DIR/LICENSE" \
    "$MOUNT_DIR/README.txt" \
    "$MOUNT_DIR/THIRD_PARTY_NOTICES.txt" \
    "$MOUNT_DIR/TRUST_GUIDANCE.txt"; do
    if [[ ! -e "$required_path" && ! -L "$required_path" ]]; then
        echo "DMG inventory is missing: $required_path" >&2
        exit 1
    fi
done

codesign --verify --deep --strict "$MOUNTED_APP"
for signed in \
    "$MOUNTED_APP/Contents/MacOS/VidChopperCLI" \
    "$MOUNTED_APP/Contents/MacOS/VidChopperMCP" \
    "$MOUNTED_CLI_DIR/VidChopperCLI" \
    "$MOUNTED_CLI_DIR/VidChopperMCP"; do
    codesign --verify --strict "$signed"
    if [[ "$(lipo -archs "$signed")" != "arm64" ]]; then
        echo "Packaged executable is not arm64-only: $signed" >&2
        exit 1
    fi
done

if [[ "$(lipo -archs "$MOUNTED_APP/Contents/MacOS/VidChopper")" != "arm64" ]]; then
    echo "Packaged GUI is not arm64-only." >&2
    exit 1
fi
if [[ "$(lipo -archs "$MOUNTED_CLI_DIR/VidChopperCLI")" != "arm64" ]]; then
    echo "Packaged CLI is not arm64-only." >&2
    exit 1
fi

audit_macho_dependencies() {
    local root="$1"
    local audit_path="$2"
    local install_id
    : > "$audit_path"
    while IFS= read -r -d '' file_path; do
        if file "$file_path" | grep -Eq 'Mach-O'; then
            install_id="$(otool -D "$file_path" 2>/dev/null | sed -n '2p')"
            printf '%s:\n' "$file_path" >> "$audit_path"
            while IFS= read -r dependency_line; do
                # Fat Mach-O output inserts an architecture header between
                # dependency lists. Only indented lines are load commands.
                if [[ "$dependency_line" != [[:space:]]* ]]; then
                    continue
                fi
                dependency_path="${dependency_line%% (*}"
                dependency_path="${dependency_path#${dependency_path%%[![:space:]]*}}"
                if [[ "$dependency_path" != "$install_id" ]]; then
                    printf '%s\n' "$dependency_line" >> "$audit_path"
                    if [[ "$dependency_path" == @rpath/* ]]; then
                        dependency_suffix="${dependency_path#@rpath/}"
                        if [[ -z "$(find "$root" -path "*/$dependency_suffix" -print -quit)" ]]; then
                            echo "Unresolved bundled dependency '$dependency_path' from $file_path" >&2
                            exit 1
                        fi
                    elif [[ "$dependency_path" == /* \
                        && "$dependency_path" != /System/Library/* \
                        && "$dependency_path" != /usr/lib/* ]]; then
                        echo "Unexpected absolute dependency '$dependency_path' from $file_path" >&2
                        exit 1
                    fi
                fi
            done < <(otool -L "$file_path" | tail -n +2)
        fi
    done < <(find "$root" -type f -print0)
    if grep -En '/Users/|/home/|/opt/homebrew|/usr/local/(Cellar|opt)/|/build/' "$audit_path"; then
        echo "Packaged Mach-O dependency audit found a developer-local path." >&2
        exit 1
    fi
}

audit_macho_dependencies "$MOUNTED_APP" "$WORK_DIR/app-dependencies.txt"
audit_macho_dependencies "$MOUNTED_CLI_DIR" "$WORK_DIR/dmg-cli-dependencies.txt"

COPIED_APP="$WORK_DIR/relocated/VidChopper.app"
mkdir -p "$(dirname "$COPIED_APP")"
ditto "$MOUNTED_APP" "$COPIED_APP"
hdiutil detach "$MOUNT_DIR" -quiet
MOUNTED=0
codesign --verify --deep --strict "$COPIED_APP"

EXTRACT_DIR="$WORK_DIR/extracted-cli"
mkdir -p "$EXTRACT_DIR"
tar -xzf "$CLI_ARCHIVE_PATH" -C "$EXTRACT_DIR"
CLI="$EXTRACT_DIR/VidChopperCLI/VidChopperCLI"
if [[ ! -x "$CLI" ]]; then
    echo "Extracted CLI was not found at $CLI" >&2
    exit 1
fi
codesign --verify --strict "$CLI"
audit_macho_dependencies "$EXTRACT_DIR/VidChopperCLI" "$WORK_DIR/archive-cli-dependencies.txt"

CLI_VERSION_OUTPUT="$($CLI --version)"
if [[ "$CLI_VERSION_OUTPUT" != "VidChopperCLI $VERSION" ]]; then
    echo "Packaged CLI version mismatch: $CLI_VERSION_OUTPUT" >&2
    exit 1
fi
MCP="$EXTRACT_DIR/VidChopperCLI/VidChopperMCP"
APP_CLI="$COPIED_APP/Contents/MacOS/VidChopperCLI"
APP_MCP="$COPIED_APP/Contents/MacOS/VidChopperMCP"
for mcp_executable in "$MCP" "$APP_MCP"; do
    if [[ "$("$mcp_executable" --version)" != "VidChopperMCP $VERSION" ]]; then
        echo "Packaged MCP server version mismatch: $mcp_executable" >&2
        exit 1
    fi
done
if [[ "$("$APP_CLI" --version)" != "VidChopperCLI $VERSION" ]]; then
    echo "The CLI inside the app bundle has the wrong version." >&2
    exit 1
fi
PLIST_VERSION="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$COPIED_APP/Contents/Info.plist")"
if [[ "$PLIST_VERSION" != "$VERSION" ]]; then
    echo "Packaged app version mismatch: $PLIST_VERSION" >&2
    exit 1
fi

MEDIA_DIR="$WORK_DIR/media"
TEST_HOME="$WORK_DIR/clean-home"
mkdir -p "$MEDIA_DIR" "$TEST_HOME"
SOURCE_VIDEO="$MEDIA_DIR/candidate-smoke.mp4"
CHAPTER_FILE="$MEDIA_DIR/candidate-smoke.chapters.json"
ffmpeg -hide_banner -loglevel error -y \
    -f lavfi -i testsrc=size=320x180:rate=24 -t 3 -pix_fmt yuv420p \
    "$SOURCE_VIDEO"
cat > "$CHAPTER_FILE" <<'JSON'
{
  "version": 1,
  "output": {
    "folder": "%source%_chapters",
    "namingPattern": "%index% - %name%"
  },
  "chapters": [
    {
      "name": "Candidate Smoke",
      "start": "00:00:00.000",
      "end": "00:00:02.000"
    }
  ]
}
JSON

READY_FILE="$WORK_DIR/gui-ready.txt"
GUI_LOG="$WORK_DIR/gui.log"
HOME="$TEST_HOME" "$COPIED_APP/Contents/MacOS/VidChopper" \
    --demo-scene=workspace \
    --demo-source="$SOURCE_VIDEO" \
    --window-size=800x600 \
    --demo-ready-file="$READY_FILE" \
    > "$GUI_LOG" 2>&1 &
GUI_PID=$!
for _ in $(seq 1 150); do
    if [[ -f "$READY_FILE" ]]; then
        break
    fi
    if ! kill -0 "$GUI_PID" 2>/dev/null; then
        echo "Relocated GUI exited before writing its ready marker." >&2
        tail -n 100 "$GUI_LOG" >&2
        exit 1
    fi
    sleep 0.2
done
if [[ ! -f "$READY_FILE" || "$(tr -d '\r\n' < "$READY_FILE")" != "ready" ]]; then
    echo "Relocated GUI did not write the expected ready marker." >&2
    tail -n 100 "$GUI_LOG" >&2
    exit 1
fi
kill "$GUI_PID" 2>/dev/null || true
wait "$GUI_PID" 2>/dev/null || true
GUI_PID=""

DRY_RUN_LOG="$WORK_DIR/cli-dry-run.log"
HOME="$TEST_HOME" "$CLI" "$SOURCE_VIDEO" "$CHAPTER_FILE" --dry-run 2>&1 | tee "$DRY_RUN_LOG"
if ! grep -Eq 'Planned chapters: 1' "$DRY_RUN_LOG"; then
    echo "Packaged CLI dry-run did not plan exactly one chapter." >&2
    exit 1
fi
OUTPUT_DIR="$MEDIA_DIR/candidate-smoke_chapters"
NATIVE_CLI_SETTINGS="$TEST_HOME/Library/Application Support/VidChopper/VidChopperCLI.ini"
if [[ -e "$OUTPUT_DIR" || -e "$NATIVE_CLI_SETTINGS" || -e "$EXTRACT_DIR/VidChopperCLI/VidChopperCLI.ini" ]]; then
    echo "Packaged CLI dry-run created settings or output artifacts." >&2
    exit 1
fi

EXPORT_LOG="$WORK_DIR/cli-export.log"
HOME="$TEST_HOME" "$CLI" "$SOURCE_VIDEO" "$CHAPTER_FILE" --preset ultrafast --crf 40 2>&1 | tee "$EXPORT_LOG"
if ! grep -Eq 'Summary: exported=1, failed=0, skipped=0' "$EXPORT_LOG"; then
    echo "Packaged CLI export summary did not report complete success." >&2
    exit 1
fi

MANIFEST_PATH="$OUTPUT_DIR/vidchopper-manifest.json"
jq -e '
    .jobStatus == "success" and
    (.segments | length == 1) and
    all(.segments[]; .processState == "success" and .durationVerified == true)
' "$MANIFEST_PATH" >/dev/null
OUTPUT_PATH="$(jq -r '.segments[0].outputPath' "$MANIFEST_PATH")"
if [[ ! -f "$OUTPUT_PATH" ]]; then
    echo "Packaged CLI output is missing: $OUTPUT_PATH" >&2
    exit 1
fi
ACTUAL_DURATION="$(ffprobe -v error -show_entries format=duration -of default=noprint_wrappers=1:nokey=1 "$OUTPUT_PATH")"
awk -v actual="$ACTUAL_DURATION" 'BEGIN { difference = actual - 2.0; if (difference < 0) difference = -difference; exit difference > 1.0 }'

# ---- MCP server, agent skills and install manifest -------------------------------------------------------------------

# Every file of the three skills matches skills/manifest.json, and that manifest matches the repository's release
# artifact when this script runs from a checkout.
verify_skills() {
    local skills_dir="$1"
    local label="$2"
    local count=0
    while IFS=$'\t' read -r relative expected; do
        if [[ ! -f "$skills_dir/$relative" ]]; then
            echo "$label skills: $relative is missing." >&2
            exit 1
        fi
        if [[ "$(shasum -a 256 "$skills_dir/$relative" | awk '{ print $1 }')" != "$expected" ]]; then
            echo "$label skills: $relative does not match skills/manifest.json." >&2
            exit 1
        fi
        count=$((count + 1))
    done < <(jq -r '.files[] | [.path, .sha256] | @tsv' "$skills_dir/manifest.json")
    local on_disk
    on_disk="$(cd "$skills_dir" && find . -type f ! -name manifest.json | wc -l | tr -d ' ')"
    if [[ "$on_disk" != "$count" ]]; then
        echo "$label skills: $on_disk files on disk but $count in skills/manifest.json." >&2
        exit 1
    fi
    jq -e --arg version "$VERSION" '.productVersion == $version and (.skills | length == 3)' \
        "$skills_dir/manifest.json" >/dev/null
    local canonical
    canonical="$(dirname "${BASH_SOURCE[0]}")/../packaging/releases/agent-skills/v$VERSION/manifest.json"
    if [[ -f "$canonical" ]] && ! cmp -s "$canonical" "$skills_dir/manifest.json"; then
        echo "$label skills/manifest.json differs from the repository's release artifact." >&2
        exit 1
    fi
}

# The install manifest lists the executables with the hashes of the shipped bytes, and discovery verifies the
# package against it.
verify_install_manifest() {
    local cli="$1"
    local package_root="$2"
    local manifest="$3"
    local search="$4"
    local label="$5"
    jq -e --arg version "$VERSION" '
        .manifest_version == 1 and .product == "VidChopper" and .version == $version and
        .platform.os == "macos" and .platform.architecture == "arm64" and
        .components.mcp.transport == "stdio" and (.skills | length == 3)
    ' "$manifest" >/dev/null
    for component in cli mcp; do
        local relative expected
        relative="$(jq -r ".components.$component.path" "$manifest")"
        expected="$(jq -r ".components.$component.sha256" "$manifest")"
        if [[ "$(shasum -a 256 "$package_root/$relative" | awk '{ print $1 }')" != "$expected" ]]; then
            echo "$label: vidchopper-install.json does not match $relative." >&2
            exit 1
        fi
    done
    local status
    status="$(HOME="$TEST_HOME" "$cli" agent status --search "$search")"
    if ! jq -e '.ok == true and .data.installation.found == true and .data.installation.selected.integrity == "verified"
        and .data.installation.selected.usable == true' <<<"$status" >/dev/null; then
        echo "$label: discovery did not verify the package against vidchopper-install.json." >&2
        printf '%s\n' "$status" >&2
        exit 1
    fi
}

# Registers the server in a throwaway Claude Desktop configuration and removes it again. The real server starts and
# answers the handshake, and nothing outside the throwaway home changes.
verify_agent_registration() {
    local cli="$1"
    local label="$2"
    local desktop_dir="$TEST_HOME/Library/Application Support/Claude"
    local desktop_config="$desktop_dir/claude_desktop_config.json"
    mkdir -p "$desktop_dir"
    printf '{\n  "globalShortcut": "Ctrl+Space"\n}\n' > "$desktop_config"
    local preview registered removed
    preview="$(HOME="$TEST_HOME" "$cli" agent register --client claude-desktop --dry-run)"
    jq -e '.data.outcome == "would_register"' <<<"$preview" >/dev/null
    registered="$(HOME="$TEST_HOME" "$cli" agent register --client claude-desktop)"
    jq -e '.data.outcome == "registered" and .data.verification.ok == true and .data.verification.server == "vidchopper-mcp"' \
        <<<"$registered" >/dev/null
    jq -e '.mcpServers.vidchopper.command != null and .globalShortcut == "Ctrl+Space"' "$desktop_config" >/dev/null
    removed="$(HOME="$TEST_HOME" "$cli" agent unregister --client claude-desktop)"
    jq -e '.data.outcome == "removed"' <<<"$removed" >/dev/null
    jq -e '(.mcpServers | has("vidchopper") | not) and .globalShortcut == "Ctrl+Space"' "$desktop_config" >/dev/null
    echo "$label: agent register and unregister passed."
}

# Drives the real server over stdio the way a client does: initialize, start an export, follow it to the end, read
# its result and verify the clips. A FIFO keeps the server's input open while responses are read.
mcp_export_check() {
    local mcp="$1"
    local source="$2"
    local output_directory="$3"
    local label="$4"
    local work="$WORK_DIR/mcp-$label"
    mkdir -p "$work"
    mkfifo "$work/in"
    "$mcp" --config "$work/VidChopperCLI.ini" --log-level error < "$work/in" > "$work/out" 2> "$work/err" &
    local server_pid=$!
    exec 3> "$work/in"
    mcp_send() { printf '%s\n' "$1" >&3; }
    mcp_response() {
        local tries=0
        local line=""
        while :; do
            line="$(jq -c --argjson id "$1" 'select(.id == $id)' "$work/out" 2>/dev/null | head -n 1)"
            if [[ -n "$line" ]]; then
                printf '%s\n' "$line"
                return 0
            fi
            tries=$((tries + 1))
            if ((tries > 900)); then
                echo "$label: no MCP response to request $1." >&2
                cat "$work/err" >&2 || true
                exit 1
            fi
            sleep 0.2
        done
    }
    mcp_send '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{},"clientInfo":{"name":"candidate-smoke","version":"1"}}}'
    mcp_response 1 | jq -e '.result.serverInfo.name == "vidchopper-mcp"' >/dev/null
    mcp_send '{"jsonrpc":"2.0","method":"notifications/initialized"}'
    local request response run_id
    request="$(jq -nc --arg source "$source" --arg out "$output_directory" '{jsonrpc:"2.0",id:2,method:"tools/call",params:{name:"start_export",arguments:{jobs:[{source:$source,chapter_source:{kind:"inline",chapters:[{name:"First",start:0,end:1000},{name:"Second",start:1000,end:2500}]},output_directory:$out}]}}}')"
    mcp_send "$request"
    response="$(mcp_response 2)"
    jq -e '.result.structuredContent.ok == true' <<<"$response" >/dev/null
    run_id="$(jq -r '.result.structuredContent.data.run_id' <<<"$response")"
    # A waiting status call returns when the run ends or after at most 30 seconds, so a long run takes several calls.
    local status_id=10
    local terminal=false
    while [[ "$terminal" != "true" ]]; do
        status_id=$((status_id + 1))
        if ((status_id > 20)); then
            echo "$label: the MCP export did not finish." >&2
            exit 1
        fi
        mcp_send "$(jq -nc --argjson id "$status_id" --arg run "$run_id" '{jsonrpc:"2.0",id:$id,method:"tools/call",params:{name:"get_export_status",arguments:{run_id:$run,wait_seconds:30}}}')"
        response="$(mcp_response "$status_id")"
        terminal="$(jq -r '.result.structuredContent.data.terminal' <<<"$response")"
    done
    if [[ "$(jq -r '.result.structuredContent.data.state' <<<"$response")" != "succeeded" ]]; then
        echo "$label: the MCP export did not succeed: $response" >&2
        exit 1
    fi
    mcp_send "$(jq -nc --arg run "$run_id" '{jsonrpc:"2.0",id:4,method:"tools/call",params:{name:"get_export_result",arguments:{run_id:$run}}}')"
    response="$(mcp_response 4)"
    jq -e '(.result.structuredContent.data.segments | length == 2) and all(.result.structuredContent.data.segments[]; .verification.passed == true)' \
        <<<"$response" >/dev/null
    while IFS= read -r clip; do
        if [[ ! -f "$clip" ]]; then
            echo "$label: the MCP export did not publish $clip." >&2
            exit 1
        fi
    done < <(jq -r '.result.structuredContent.data.segments[].output_path' <<<"$response")
    mcp_send "$(jq -nc --arg run "$run_id" '{jsonrpc:"2.0",id:5,method:"tools/call",params:{name:"verify_outputs",arguments:{run_id:$run}}}')"
    mcp_response 5 | jq -e '.result.structuredContent.data.all_passed == true' >/dev/null
    exec 3>&-
    local waited=0
    while kill -0 "$server_pid" 2>/dev/null; do
        waited=$((waited + 1))
        if ((waited > 150)); then
            echo "$label: the MCP server did not end at end of input." >&2
            kill "$server_pid" 2>/dev/null || true
            exit 1
        fi
        sleep 0.2
    done
    wait "$server_pid"
    echo "$label: MCP export of 2 clips passed."
}

# Safe mode: an export that creates files, then the same request again, which must collide and change nothing.
safe_cli_check() {
    local cli="$1"
    local source="$2"
    local chapters="$3"
    local output_directory="$4"
    local label="$5"
    local result
    result="$(HOME="$TEST_HOME" "$cli" "$source" "$chapters" --non-destructive --json --output-directory "$output_directory" \
        --preset ultrafast --crf 40 --execution-id "$label")"
    jq -e '.ok == true' <<<"$result" >/dev/null
    local before after status=0
    before="$(find "$output_directory" -type f -exec shasum -a 256 {} + | sort)"
    HOME="$TEST_HOME" "$cli" "$source" "$chapters" --non-destructive --json --output-directory "$output_directory" \
        --preset ultrafast --crf 40 --execution-id "$label" > "$WORK_DIR/safe-rerun-$label.json" || status=$?
    after="$(find "$output_directory" -type f -exec shasum -a 256 {} + | sort)"
    if [[ "$status" -ne 1 || "$before" != "$after" ]]; then
        echo "$label: a repeated safe-mode run must exit 1 and change nothing (exit $status)." >&2
        exit 1
    fi
    echo "$label: safe-mode export, then a collision with no change."
}

verify_skills "$COPIED_APP/Contents/Resources/skills" "app"
verify_skills "$EXTRACT_DIR/VidChopperCLI/skills" "cli archive"
verify_install_manifest "$APP_CLI" "$COPIED_APP/Contents" "$COPIED_APP/Contents/Resources/vidchopper-install.json" \
    "$COPIED_APP" "app"
verify_install_manifest "$CLI" "$EXTRACT_DIR/VidChopperCLI" "$EXTRACT_DIR/VidChopperCLI/vidchopper-install.json" \
    "$EXTRACT_DIR/VidChopperCLI" "cli archive"
verify_agent_registration "$CLI" "cli archive"
verify_agent_registration "$APP_CLI" "app"
mcp_export_check "$MCP" "$SOURCE_VIDEO" "$MEDIA_DIR/mcp-clips-archive" "archive-mcp"
mcp_export_check "$APP_MCP" "$SOURCE_VIDEO" "$MEDIA_DIR/mcp-clips-app" "app-mcp"
safe_cli_check "$CLI" "$SOURCE_VIDEO" "$CHAPTER_FILE" "$MEDIA_DIR/safe-clips" "safe-cli"

VIDEOTOOLBOX_STATUS="unavailable-physical-required"
if ffmpeg -hide_banner -loglevel error -y \
    -f lavfi -i color=c=black:s=64x64:r=1 -frames:v 1 \
    -c:v hevc_videotoolbox "$WORK_DIR/videotoolbox-smoke.mp4" \
    > "$WORK_DIR/videotoolbox.log" 2>&1; then
    VIDEOTOOLBOX_STATUS="passed"
fi

if [[ "$(shasum -a 256 "$DMG_PATH" | awk '{ print $1 }')" != "$ORIGINAL_DMG_HASH" || \
      "$(shasum -a 256 "$CLI_ARCHIVE_PATH" | awk '{ print $1 }')" != "$ORIGINAL_CLI_HASH" ]]; then
    echo "Candidate bytes changed during verification." >&2
    exit 1
fi

FFMPEG_PATH="$(command -v ffmpeg)"
FFPROBE_PATH="$(command -v ffprobe)"
FFMPEG_VERSION="$(ffmpeg -version | sed -n '1p')"
FFPROBE_VERSION="$(ffprobe -version | sed -n '1p')"
OS_VERSION="$(sw_vers -productVersion)"
OS_BUILD="$(sw_vers -buildVersion)"
MACHINE_MODEL="$(sysctl -n hw.model)"
CPU_MODEL="$(sysctl -n machdep.cpu.brand_string)"
DMG_SIZE="$(stat -f '%z' "$DMG_PATH")"
CLI_SIZE="$(stat -f '%z' "$CLI_ARCHIVE_PATH")"
SOURCE_COMMIT="${GITHUB_SHA:-$(git -C "$(dirname "${BASH_SOURCE[0]}")/.." rev-parse HEAD 2>/dev/null || printf unknown)}"
WORKFLOW_RUN_ID="${GITHUB_RUN_ID:-local}"
WORKFLOW_RUN_ATTEMPT="${GITHUB_RUN_ATTEMPT:-local}"
TESTER="${GITHUB_ACTOR:-${USER:-unknown}}"
QT_VERSION="${QT_VERSION:-unknown}"
TIMESTAMP="$(date -u '+%Y-%m-%dT%H:%M:%SZ')"

jq -n \
    --arg version "$VERSION" \
    --arg sourceCommit "$SOURCE_COMMIT" \
    --arg workflowRunId "$WORKFLOW_RUN_ID" \
    --arg workflowRunAttempt "$WORKFLOW_RUN_ATTEMPT" \
    --arg osVersion "$OS_VERSION" \
    --arg osBuild "$OS_BUILD" \
    --arg architecture "arm64" \
    --arg machineModel "$MACHINE_MODEL" \
    --arg cpuModel "$CPU_MODEL" \
    --arg qtVersion "$QT_VERSION" \
    --arg ffmpegPath "$FFMPEG_PATH" \
    --arg ffmpegVersion "$FFMPEG_VERSION" \
    --arg ffprobePath "$FFPROBE_PATH" \
    --arg ffprobeVersion "$FFPROBE_VERSION" \
    --arg tester "$TESTER" \
    --arg timestamp "$TIMESTAMP" \
    --arg dmgName "$(basename "$DMG_PATH")" \
    --arg dmgSha256 "$ORIGINAL_DMG_HASH" \
    --argjson dmgSize "$DMG_SIZE" \
    --arg cliName "$(basename "$CLI_ARCHIVE_PATH")" \
    --arg cliSha256 "$ORIGINAL_CLI_HASH" \
    --argjson cliSize "$CLI_SIZE" \
    --arg videoToolbox "$VIDEOTOOLBOX_STATUS" \
    '{
      schemaVersion: 1,
      productVersion: $version,
      sourceCommit: $sourceCommit,
      workflow: { runId: $workflowRunId, attempt: $workflowRunAttempt },
      host: {
        os: "macOS",
        version: $osVersion,
        build: $osBuild,
        architecture: $architecture,
        machineModel: $machineModel,
        cpuModel: $cpuModel
      },
      tools: {
        qt: $qtVersion,
        ffmpeg: { path: $ffmpegPath, version: $ffmpegVersion },
        ffprobe: { path: $ffprobePath, version: $ffprobeVersion }
      },
      artifacts: [
        { name: $dmgName, size: $dmgSize, sha256: $dmgSha256 },
        { name: $cliName, size: $cliSize, sha256: $cliSha256 }
      ],
      tests: [
        { name: "checksum-pairs", outcome: "passed" },
        { name: "dmg-inventory", outcome: "passed" },
        { name: "ad-hoc-signatures", outcome: "passed" },
        { name: "dependency-audit", outcome: "passed" },
        { name: "relocated-app-ready-marker", outcome: "passed" },
        { name: "cli-version", outcome: "passed" },
        { name: "cli-dry-run", outcome: "passed" },
        { name: "cli-x264-export", outcome: "passed" },
        { name: "manifest-and-duration", outcome: "passed" },
        { name: "bundle-contents-and-signatures", outcome: "passed" },
        { name: "mcp-version", outcome: "passed" },
        { name: "skills-match-manifest", outcome: "passed" },
        { name: "install-manifest-verified", outcome: "passed" },
        { name: "agent-register-unregister", outcome: "passed" },
        { name: "mcp-export", outcome: "passed" },
        { name: "cli-safe-mode-export", outcome: "passed" },
        { name: "videotoolbox-runner-capability", outcome: $videoToolbox }
      ],
      physicalAcceptanceRequired: true,
      tester: $tester,
      timestamp: $timestamp,
      outcome: "passed"
    }' > "$EVIDENCE_PATH"

echo "macOS candidate verification passed."
echo "Evidence: $EVIDENCE_PATH"
