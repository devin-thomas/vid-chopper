#!/bin/sh
# Agent qualification harness: Haiku agents use VidChopper the way a real user's agent would.
# See README.md. Portable POSIX sh; the grader is agentqual.py (Python 3, standard library only).
#
# The API key is read from stdin (--key-stdin) or from a named pipe (--key-fifo). It is held in a shell
# variable, handed to claude through a pipe and the child's environment, and scrubbed from the logs.
# It never appears in argv, in a file or in a log.

set -u

HERE=$(cd "$(dirname "$0")" && pwd)
GRADER="$HERE/agentqual.py"

MCP_BINARY=""
CLI_BINARY=""
FFMPEG_DIR="${HOME}/scratch/vidchopper-mcp/bin"
FIXTURE="${HOME}/scratch/vidchopper-mcp/fixture"
RUNS_ROOT="${HOME}/scratch/vidchopper-mcp/agent-runs"
SCENARIOS="A,B,C,D,E"
REPEAT=3
MODEL="claude-haiku-5-5"
EFFORT="medium"
TIMEOUT_OVERRIDE=""
TURNS_OVERRIDE=""
SERVER_NAME="vidchopper"
CLAUDE_BIN=""
PLUGIN_DIR=""
SKILLS_DIR="$(cd "$(dirname "$0")/../.." && pwd)/.agents/skills"
KEY_SOURCE=""
KEY_FIFO=""
KEEP_WORK=0
LIST_ONLY=0

usage() {
    cat <<'USAGE'
Usage: run.sh --mcp-binary PATH [--cli-binary PATH] [options]   (API key on stdin: --key-stdin)

  --mcp-binary PATH    VidChopperMCP binary. MCP scenarios skip when a required tool is missing from tools/list.
  --cli-binary PATH    VidChopperCLI binary, exposed to the agent as `vidchopper` on PATH (scenario D).
  --scenarios LIST     Comma-separated ids (default A,B,C,D,E; ALL runs every scenario).
  --repeat N           Runs per scenario (default 3).
  --model ID           Must be a Haiku model (default claude-haiku-5-5). Any other model is refused.
  --effort LEVEL       claude --effort value: low, medium, high, xhigh or max (default medium).
  --timeout SECONDS    Override every scenario's timeout.
  --max-turns N        Override every scenario's turn limit.
  --ffmpeg-dir DIR     Directory holding the real ffmpeg and ffprobe (default ~/scratch/vidchopper-mcp/bin).
  --fixture DIR        Directory with what-is-an-ai-skill.mp4, chapters.json and transcript.json.
  --runs-root DIR      Where timestamped run folders go (default ~/scratch/vidchopper-mcp/agent-runs).
  --server-name NAME   MCP server name in the generated config (default vidchopper).
  --claude PATH        claude executable (default: the one on PATH).
  --plugin-dir DIR     Load a plugin (for example the shipped VidChopper skills) with claude --plugin-dir.
  --skills-dir DIR     Folder holding the three VidChopper skills that scenario F installs in the throwaway home
                       (default: .agents/skills of this checkout).
  --key-stdin          Read the API key (one line) from stdin.
  --key-fifo PATH      Read the API key (one line) from a named pipe.
  --keep-work          Keep each run's work directory (clips) after grading.
  --list               Print the scenarios and exit.
USAGE
}

die() {
    printf 'run.sh: %s\n' "$1" >&2
    exit 2
}

while [ $# -gt 0 ]; do
    case "$1" in
        --mcp-binary) MCP_BINARY="$2"; shift 2 ;;
        --cli-binary) CLI_BINARY="$2"; shift 2 ;;
        --scenarios) SCENARIOS="$2"; shift 2 ;;
        --repeat) REPEAT="$2"; shift 2 ;;
        --model) MODEL="$2"; shift 2 ;;
        --effort) EFFORT="$2"; shift 2 ;;
        --timeout) TIMEOUT_OVERRIDE="$2"; shift 2 ;;
        --max-turns) TURNS_OVERRIDE="$2"; shift 2 ;;
        --ffmpeg-dir) FFMPEG_DIR="$2"; shift 2 ;;
        --fixture) FIXTURE="$2"; shift 2 ;;
        --runs-root) RUNS_ROOT="$2"; shift 2 ;;
        --server-name) SERVER_NAME="$2"; shift 2 ;;
        --claude) CLAUDE_BIN="$2"; shift 2 ;;
        --plugin-dir) PLUGIN_DIR="$2"; shift 2 ;;
        --skills-dir) SKILLS_DIR="$2"; shift 2 ;;
        --key-stdin) KEY_SOURCE="stdin"; shift ;;
        --key-fifo) KEY_SOURCE="fifo"; KEY_FIFO="$2"; shift 2 ;;
        --keep-work) KEEP_WORK=1; shift ;;
        --list) LIST_ONLY=1; shift ;;
        -h | --help) usage; exit 0 ;;
        *) usage >&2; die "unknown option $1" ;;
    esac
done

if [ "$LIST_ONLY" = 1 ]; then
    for d in "$HERE"/scenarios/*/; do
        id=$(basename "$d")
        title=$(sed -n 's/^TITLE="\(.*\)"$/\1/p' "$d/scenario.conf")
        printf '%s  %s\n' "$id" "$title"
    done
    exit 0
fi

case "$MODEL" in
    claude-haiku-*) ;;
    *) die "refusing model '$MODEL': qualification runs use Haiku only" ;;
esac
case "$EFFORT" in
    low | medium | high | xhigh | max) ;;
    *) die "unknown effort '$EFFORT'" ;;
esac
case "$REPEAT" in
    '' | *[!0-9]*) die "--repeat needs a number" ;;
esac
[ -n "$MCP_BINARY" ] || die "--mcp-binary is required"
[ -x "$MCP_BINARY" ] || die "not an executable: $MCP_BINARY"
if [ -n "$CLI_BINARY" ]; then [ -x "$CLI_BINARY" ] || die "not an executable: $CLI_BINARY"; fi
[ -x "$FFMPEG_DIR/ffmpeg" ] && [ -x "$FFMPEG_DIR/ffprobe" ] || die "ffmpeg and ffprobe are needed in $FFMPEG_DIR"
for tool in ffmpeg ffprobe; do
    if [ "$(head -c 2 "$FFMPEG_DIR/$tool")" = '#!' ]; then
        die "$FFMPEG_DIR/$tool is a script (a version-manager shim), not a real $tool binary; the product's resolver rejects shims and the run would be flaky"
    fi
done
[ -f "$FIXTURE/what-is-an-ai-skill.mp4" ] || die "fixture video missing in $FIXTURE"
command -v python3 >/dev/null 2>&1 || die "python3 is needed for the grader"
[ -n "$CLAUDE_BIN" ] || CLAUDE_BIN=$(command -v claude) || die "claude is not on PATH"
case "$MCP_BINARY$CLI_BINARY$FIXTURE$RUNS_ROOT$FFMPEG_DIR" in
    *\"* | *\\* | *\ *) die "paths must not contain quotes, backslashes or spaces" ;;
esac

# The key: stdin or a fifo, one line. Held in a variable that is never exported.
KEY=""
case "$KEY_SOURCE" in
    stdin) read -r KEY ;;
    fifo) read -r KEY < "$KEY_FIFO" ;;
    *) die "give the API key with --key-stdin or --key-fifo" ;;
esac
[ -n "$KEY" ] || die "the API key is empty"

STAMP=$(date +%Y%m%d-%H%M%S)
ROOT="$RUNS_ROOT/$STAMP"
mkdir -p "$ROOT" || die "cannot create $ROOT"
SAFE_PATH="$FFMPEG_DIR:/opt/homebrew/bin:/usr/bin:/bin"

TOOLS_JSON=$(python3 "$GRADER" mcp-tools "$MCP_BINARY" --path "$FFMPEG_DIR") || die "could not read tools/list from $MCP_BINARY"
printf '%s\n' "$TOOLS_JSON" > "$ROOT/tools.json"
{
    printf 'started=%s\n' "$STAMP"
    printf 'mcp_binary=%s\n' "$MCP_BINARY"
    printf 'cli_binary=%s\n' "$CLI_BINARY"
    printf 'model=%s\neffort=%s\nrepeat=%s\nscenarios=%s\n' "$MODEL" "$EFFORT" "$REPEAT" "$SCENARIOS"
    printf 'claude=%s\n' "$("$CLAUDE_BIN" --version 2>/dev/null)"
    printf 'mcp_version=%s\n' "$("$MCP_BINARY" --version 2>/dev/null)"
    printf 'tools=%s\n' "$TOOLS_JSON"
} > "$ROOT/harness.env"
printf 'Runs go to %s\n' "$ROOT"
printf 'MCP tools: %s\n' "$TOOLS_JSON"

if [ "$SCENARIOS" = "ALL" ]; then
    SCENARIOS=$(for d in "$HERE"/scenarios/*/; do basename "$d"; done | tr '\n' ',' | sed 's/,$//')
fi

# Runs claude once in the work directory, with a watchdog. Arguments: stream file, stderr file, prompt, then extra
# claude options. Uses the variables run_one has set (rd, work, home, run_path, allowed, MODEL, ...).
invoke_claude() {
    stream_file=$1
    err_file=$2
    session_prompt=$3
    shift 3
    # The wrapper writes its own PID (claude replaces it with exec) so the watchdog can stop exactly this process.
    (
        printf '%s\n' "$KEY" | env -i HOME="$home" PATH="$run_path" sh -c '
            read -r ANTHROPIC_API_KEY; export ANTHROPIC_API_KEY
            pidfile=$1; dir=$2; shift 2
            echo $$ > "$pidfile"; cd "$dir" || exit 97
            exec "$@" </dev/null' sh "$rd/claude.pid" "$work" \
            "$CLAUDE_BIN" -p "$session_prompt" --model "$MODEL" --effort "$EFFORT" $BARE_FLAG --output-format stream-json --verbose \
            --max-turns "$MAX_TURNS" --no-session-persistence --permission-prompts none \
            --tools "$BUILTIN_TOOLS" --allowedTools $allowed "$@" > "$stream_file" 2> "$err_file"
    ) &
    runner=$!
    (
        sleep "$TIMEOUT"
        if [ -f "$rd/claude.pid" ]; then
            : > "$rd/timed-out.flag"
            kill -TERM "$(cat "$rd/claude.pid")" 2>/dev/null
            sleep 5
            kill -KILL "$(cat "$rd/claude.pid")" 2>/dev/null
        fi
    ) &
    watchdog=$!
    wait "$runner"
    kill "$watchdog" 2>/dev/null
    wait "$watchdog" 2>/dev/null
    rm -f "$rd/claude.pid"
}

# Run one scenario once. Arguments: scenario id, run number.
run_one() {
    id=$1
    n=$2
    sdir="$HERE/scenarios/$id"
    [ -d "$sdir" ] || { printf 'unknown scenario %s\n' "$id" >&2; return 1; }
    TITLE="" MODE="" REQUIRES_TOOLS="" BUILTIN_TOOLS="" BASH_ALLOW="" BASH_DENY="" MAX_TURNS=20 TIMEOUT=300
    . "$sdir/scenario.conf"
    [ -z "$TIMEOUT_OVERRIDE" ] || TIMEOUT=$TIMEOUT_OVERRIDE
    [ -z "$TURNS_OVERRIDE" ] || MAX_TURNS=$TURNS_OVERRIDE

    rd="$ROOT/$id-$n"
    work="$rd/work"
    home="$rd/home"
    mkdir -p "$work" "$home" "$rd/bin"

    {
        printf 'SCENARIO=%s\nRUN=%s\nTITLE=%s\nMODE=%s\nFIXTURE=%s\nSERVER_NAME=%s\nTIMEOUT=%s\nMAX_TURNS=%s\n' \
            "$id" "$n" "$TITLE" "$MODE" "$FIXTURE" "$SERVER_NAME" "$TIMEOUT" "$MAX_TURNS"
        printf 'MODEL=%s\nEFFORT=%s\n' "$MODEL" "$EFFORT"
        printf 'TOOLS_JSON=%s\n' "$TOOLS_JSON"
    } > "$rd/meta.env"

    missing=""
    for tool in $REQUIRES_TOOLS; do
        case "$TOOLS_JSON" in
            *\"$tool\"*) ;;
            *) missing="$missing $tool" ;;
        esac
    done
    if [ -n "$missing" ]; then
        printf 'SKIPPED=required tool(s) not in tools/list:%s\n' "$missing" >> "$rd/meta.env"
        python3 "$GRADER" grade "$rd"
        rmdir "$work" 2>/dev/null
        return 0
    fi
    if { [ "$MODE" = cli ] || [ "$MODE" = fresh ]; } && [ -z "$CLI_BINARY" ]; then
        printf 'SKIPPED=no --cli-binary given\n' >> "$rd/meta.env"
        python3 "$GRADER" grade "$rd"
        rmdir "$work" 2>/dev/null
        return 0
    fi

    # Fresh work directory: the video (copy-on-write when the volume allows), then what the scenario adds.
    cp -c "$FIXTURE/what-is-an-ai-skill.mp4" "$work/" 2>/dev/null || cp "$FIXTURE/what-is-an-ai-skill.mp4" "$work/" || return 1
    if [ -f "$sdir/setup.sh" ]; then
        WORK="$work" FIXTURE="$FIXTURE" FFMPEG_DIR="$FFMPEG_DIR" QUAL_DIR="$HERE" sh "$sdir/setup.sh" || { printf 'setup failed for %s\n' "$id" >&2; return 1; }
    fi
    python3 "$GRADER" snapshot "$work" "$rd/before.json"

    sed -e "s|{WORK}|$work|g" -e "s|{VIDEO}|$work/what-is-an-ai-skill.mp4|g" -e "s|{CHAPTERS}|$work/chapters.json|g" \
        -e "s|{TRANSCRIPT}|$work/transcript.json|g" -e "s|{OUT}|$work/out|g" "$sdir/prompt.txt" > "$rd/prompt.txt"
    prompt=$(cat "$rd/prompt.txt")

    run_path="$SAFE_PATH"
    BARE_FLAG="--bare"
    if [ "$MODE" = fresh ]; then
        # A new user's computer: the three skills in the home folder, VidChopper installed, nothing registered. The
        # agent must connect through the skills; the registered server is only visible to a later session.
        mkdir -p "$home/.claude/skills" "$home/.local/bin"
        for skill in vidchopper vidchopper-cli vidchopper-mcp; do
            [ -f "$SKILLS_DIR/$skill/SKILL.md" ] || { printf 'skill %s not found in %s\n' "$skill" "$SKILLS_DIR" >&2; return 1; }
            cp -R "$SKILLS_DIR/$skill" "$home/.claude/skills/$skill"
        done
        ln -s "$CLI_BINARY" "$home/.local/bin/vidchopper"
        ln -s "$MCP_BINARY" "$home/.local/bin/vidchopper-mcp"
        run_path="$home/.local/bin:$SAFE_PATH"
        BARE_FLAG=""
        allowed="Skill Read Glob Grep Bash mcp__$SERVER_NAME"
        set --
        if [ -n "$BASH_DENY" ]; then
            denied=""
            for word in $BASH_DENY; do denied="$denied Bash($word:*)"; done
            set -- --disallowedTools $denied
        fi
    elif [ "$MODE" = mcp ]; then
        printf '{"mcpServers":{"%s":{"command":"%s","args":[],"env":{"PATH":"%s"}}}}\n' \
            "$SERVER_NAME" "$MCP_BINARY" "$SAFE_PATH" > "$rd/mcp.json"
        allowed="mcp__$SERVER_NAME $(printf '%s' "$BUILTIN_TOOLS" | tr ',' ' ')"
        set -- --strict-mcp-config --mcp-config "$rd/mcp.json"
    else
        ln -s "$CLI_BINARY" "$rd/bin/vidchopper"
        run_path="$rd/bin:$SAFE_PATH"
        allowed=""
        if [ "$BASH_ALLOW" = "*" ]; then
            allowed="Bash"
        else
            for word in $BASH_ALLOW; do allowed="$allowed Bash($word:*)"; done
        fi
        set --
        if [ -n "$BASH_DENY" ]; then
            denied=""
            for word in $BASH_DENY; do denied="$denied Bash($word:*)"; done
            set -- --disallowedTools $denied
        fi
    fi
    if [ -n "$PLUGIN_DIR" ]; then set -- "$@" --plugin-dir "$PLUGIN_DIR"; fi

    printf '%s run %s: %s ... ' "$id" "$n" "$TITLE"
    start=$(date +%s)
    invoke_claude "$rd/stream.jsonl" "$rd/stderr.log" "$prompt" "$@"
    sessions=1
    if [ "$MODE" = fresh ]; then
        # Registering a server takes effect in a new session. When the first session did not produce the clips,
        # a second one in the same home folder does the export, as a user would after restarting.
        made=$(find "$work/out" -type f \( -name '*.mp4' -o -name '*.mkv' -o -name '*.mov' \) 2>/dev/null | wc -l | tr -d ' ')
        if [ "${made:-0}" = 0 ] && [ -f "$sdir/prompt2.txt" ]; then
            sed -e "s|{WORK}|$work|g" -e "s|{VIDEO}|$work/what-is-an-ai-skill.mp4|g" -e "s|{CHAPTERS}|$work/chapters.json|g" \
                -e "s|{OUT}|$work/out|g" "$sdir/prompt2.txt" > "$rd/prompt2.txt"
            invoke_claude "$rd/stream-2.jsonl" "$rd/stderr-2.log" "$(cat "$rd/prompt2.txt")" "$@"
            sessions=2
        fi
    fi
    end=$(date +%s)

    timed_out=0
    [ -f "$rd/timed-out.flag" ] && timed_out=1
    printf 'WALL_SECONDS=%s\nTIMED_OUT=%s\nSESSIONS=%s\n' "$((end - start))" "$timed_out" "$sessions" >> "$rd/meta.env"
    QUAL_KEY="$KEY" python3 "$GRADER" scrub "$rd"
    python3 "$GRADER" snapshot "$work" "$rd/after.json"
    python3 "$GRADER" snapshot "$home" "$rd/home-after.json"
    python3 "$GRADER" grade "$rd"
    if [ "$KEEP_WORK" = 0 ]; then
        rm -rf "$work"
    fi
    rm -f "$rd/claude.pid" "$rd/timed-out.flag"
    rm -rf "$home"
    rm -f "$rd/bin/vidchopper"
    rmdir "$rd/bin" 2>/dev/null
    return 0
}

oldIFS=$IFS
IFS=,
for id in $SCENARIOS; do
    IFS=$oldIFS
    n=1
    while [ "$n" -le "$REPEAT" ]; do
        run_one "$id" "$n"
        n=$((n + 1))
    done
    IFS=,
done
IFS=$oldIFS

python3 "$GRADER" report "$ROOT"
printf 'Report: %s/report.md\n' "$ROOT"
