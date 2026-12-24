#!/usr/bin/env bash
# Local verification for macOS and Linux: the Unix twin of tools/verify.ps1.
#
# Tiers:
#   Quick  pinned clang-format check, static policy greps, clang-tidy, Qt-free build and fast tests.
#   Full   Quick plus slow ffmpeg tests and the CLI end-to-end fixtures. The Qt GUI build and the
#          Qt tests run too when Qt 6.9 is installed, and are reported as skipped otherwise.
#
# The Release tier is Windows-only (it assembles and audits the Windows ZIP) and is refused here.
# The docs, release-metadata and agent-skill checks need PowerShell and Node; run them with
# tools/verify.ps1 -CiLane Docs.
set -euo pipefail

TIER="Quick"
FIX=0
SKIPPED=()
SUMMARY=()
SCRIPT_START=$SECONDS

usage() {
    cat <<'USAGE'
Usage: tools/verify.sh [--tier Quick|Full] [--fix] [--help]

Environment:
  VCPKG_ROOT                   vcpkg checkout (default: ./.vcpkg when it is bootstrapped)
  VCPKG_DEFAULT_BINARY_CACHE   vcpkg binary cache directory (vcpkg's own default otherwise)
  VIDCHOPPER_VERIFY_JOBS       parallel build jobs (default: CPU count)
  Qt6_ROOT                     Qt 6.9 install prefix for the optional GUI stages in the Full tier
USAGE
}

while (($# > 0)); do
    case "$1" in
        --tier)
            if (($# < 2)); then
                echo "--tier requires a value" >&2
                exit 2
            fi
            TIER="$2"
            shift 2
            ;;
        --fix)
            FIX=1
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
done

case "$TIER" in
    Quick | Full) ;;
    Release)
        echo "The Release tier assembles the Windows package; run tools/verify.ps1 -Tier Release on Windows." >&2
        exit 2
        ;;
    *)
        echo "Unknown tier: $TIER (expected Quick or Full)" >&2
        exit 2
        ;;
esac

if ((FIX == 1)) && [[ "$TIER" != "Quick" ]]; then
    echo "--fix is supported only with --tier Quick." >&2
    exit 2
fi

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CLANG_VERSION="18.1.8"
CORE_BUILD_DIR="build/unix-core-release"
GUI_PRESET="macos-gui-release"
if [[ "$(uname -s)" == "Linux" ]]; then
    GUI_PRESET="linux-gui-release"
fi
GUI_BUILD_DIR="build/$GUI_PRESET"
JOBS="${VIDCHOPPER_VERIFY_JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"

fail() {
    echo "FAILED STAGE: $1" >&2
    shift
    if (($# > 0)); then
        printf '%s\n' "$@" >&2
    fi
    exit 1
}

run_stage() {
    local name="$1"
    shift
    local started=$SECONDS
    echo
    echo "==> $name"
    "$@"
    local elapsed=$((SECONDS - started))
    echo "PASS: $name (${elapsed}s)"
    SUMMARY+=("PASS ${elapsed}s  $name")
}

skip_stage() {
    echo
    echo "==> $1"
    echo "SKIP: $2"
    SKIPPED+=("$1: $2")
    SUMMARY+=("SKIP      $1 ($2)")
}

repo_tool() {
    local name="$1"
    local local_tool="$REPO_ROOT/.venv-tools/bin/$name"
    if [[ -x "$local_tool" ]]; then
        echo "$local_tool"
        return 0
    fi
    command -v "$name" || return 1
}

cpp_files() {
    git -C "$REPO_ROOT" ls-files "src/*.cpp" "src/*.hpp" "tests/*.cpp" "tests/*.hpp"
}

set_vcpkg_root() {
    if [[ -n "${VCPKG_ROOT:-}" ]]; then
        return 0
    fi
    if [[ -f "$REPO_ROOT/.vcpkg/scripts/buildsystems/vcpkg.cmake" ]]; then
        export VCPKG_ROOT="$REPO_ROOT/.vcpkg"
        return 0
    fi
    fail "vcpkg" "VCPKG_ROOT is not set and .vcpkg is not bootstrapped. See docs/build-from-source.md."
}

# git grep exits 1 for no match and above 1 for a real error.
grep_status_ok() {
    (($1 <= 1))
}

check_text_policy() {
    local status=0
    local matches
    matches="$(git -C "$REPO_ROOT" grep -n "std::size_t" -- src tests)" || status=$?
    grep_status_ok "$status" || fail "Static policy checks" "git grep failed while checking size_t style."
    local violations
    violations="$(printf '%s\n' "$matches" | grep -v -E 'src/core/types\.hpp:.*using std::size_t;' | grep -v '^$' || true)"
    if [[ -n "$violations" ]]; then
        fail "Static policy checks" "Unqualified size_t policy violations:" "$violations"
    fi

    status=0
    matches="$(git -C "$REPO_ROOT" grep -n -E '#include[[:space:]]*[<"]Q[^>"]*[>"]' -- src/core src/services src/request src/acquisition src/live src/cli src/mcp)" || status=$?
    grep_status_ok "$status" || fail "Static policy checks" "git grep failed while checking the Qt-free boundary."
    if [[ -n "$matches" ]]; then
        fail "Static policy checks" "Qt-free boundary violations:" "$matches"
    fi
}

check_review_findings() {
    local names=(
        "duplicate enum clamping"
        "switch defaults that hide new enumerators"
        "Windows-unsafe min/max calls"
        "chapter-plan copies"
        "blocking Qt process waits"
    )
    local patterns=(
        "safe_enum_cast|clamp_enum"
        "^[[:space:]]*default:"
        "std::(min|max)(<[^>]+>)?\("
        "const auto chapters = chapter_model_->chapters\(\)"
        "waitFor(Started|Finished)\("
    )
    local index status matches
    for index in "${!patterns[@]}"; do
        status=0
        matches="$(git -C "$REPO_ROOT" grep -n -E "${patterns[$index]}" -- src)" || status=$?
        grep_status_ok "$status" || fail "Static policy checks" "git grep failed while checking ${names[$index]}."
        if [[ -n "$matches" ]]; then
            fail "Static policy checks" "Deterministic review finding (${names[$index]}):" "$matches"
        fi
    done

    local header
    status=0
    local headers
    headers="$(git -C "$REPO_ROOT" grep -l "Q_OBJECT" -- "src/qt/*.hpp")" || status=$?
    grep_status_ok "$status" || fail "Static policy checks" "git grep failed while checking QObject ownership declarations."
    while IFS= read -r header; do
        [[ -z "$header" ]] && continue
        if ! git -C "$REPO_ROOT" grep -q "Q_DISABLE_COPY_MOVE" -- "$header"; then
            fail "Static policy checks" "Deterministic review finding (QObject copy/move not disabled): $header"
        fi
    done <<<"$headers"
}

formatting_checks() {
    local clang_format
    clang_format="$(repo_tool clang-format)" || fail "Pinned clang-format" \
        "clang-format was not found. Install it with: python3 -m venv .venv-tools && .venv-tools/bin/pip install -r tools/verification-requirements.txt"
    local version_output
    version_output="$("$clang_format" --version)"
    if [[ "$version_output" != *"$CLANG_VERSION"* ]]; then
        fail "Pinned clang-format" "Expected clang-format $CLANG_VERSION, got: $version_output"
    fi
    local files=()
    while IFS= read -r file; do
        files+=("$file")
    done < <(cpp_files)
    if ((${#files[@]} == 0)); then
        fail "Pinned clang-format" "No tracked C++ source files were found."
    fi
    cd "$REPO_ROOT"
    if ((FIX == 1)); then
        "$clang_format" -i "${files[@]}"
    fi
    "$clang_format" --dry-run --Werror "${files[@]}"
}

static_checks() {
    check_text_policy
    check_review_findings
    local clang_tidy
    clang_tidy="$(repo_tool clang-tidy)" || fail "Static policy checks" \
        "clang-tidy was not found. Install it with: python3 -m venv .venv-tools && .venv-tools/bin/pip install -r tools/verification-requirements.txt"
    local version_output
    version_output="$("$clang_tidy" --version | tr '\n' ' ')"
    if [[ "$version_output" != *"$CLANG_VERSION"* ]]; then
        fail "Static policy checks" "Expected clang-tidy $CLANG_VERSION, got: $version_output"
    fi
    cd "$REPO_ROOT"
    if [[ "$(uname -s)" == "Darwin" ]]; then
        # The pinned clang-tidy 18 cannot parse the newer libc++ headers in the macOS SDK, so macOS
        # validates the configuration only, as Windows does. The Linux Quick lane analyzes src/core.
        "$clang_tidy" --verify-config
        echo "macOS validates the pinned clang-tidy configuration; the Linux Quick lane analyzes every core translation unit against GCC 13."
        return 0
    fi
    local gcc13_root="/usr/lib/gcc/x86_64-linux-gnu/13"
    local gcc_args=()
    if [[ -d "$gcc13_root" ]]; then
        gcc_args=("--gcc-install-dir=$gcc13_root")
    fi
    local source
    while IFS= read -r source; do
        "$clang_tidy" "$source" -- -std=c++20 -Isrc ${gcc_args[@]+"${gcc_args[@]}"}
    done < <(git -C "$REPO_ROOT" ls-files "src/core/*.cpp")
}

core_build() {
    set_vcpkg_root
    cd "$REPO_ROOT"
    cmake --fresh --preset unix-core-release
    cmake --build --preset unix-core-release --parallel "$JOBS"
}

# Runs ctest with the given arguments, then prints the pass count line it reported.
run_ctest() {
    local build_dir="$1"
    shift
    local log
    log="$(mktemp)"
    local status=0
    set +e
    ctest --test-dir "$REPO_ROOT/$build_dir" "$@" --output-on-failure 2>&1 | tee "$log"
    status=${PIPESTATUS[0]}
    set -e
    local result
    result="$(grep -E 'tests passed|tests failed' "$log" | tail -n 1 || true)"
    rm -f "$log"
    if ((status != 0)); then
        fail "ctest" "ctest exited with code $status."
    fi
    echo "CTEST RESULT: ${result:-no summary line}"
}

fast_tests() {
    run_ctest "$CORE_BUILD_DIR" -L fast
}

slow_tests() {
    run_ctest "$CORE_BUILD_DIR" -L slow
}

cli_fixtures() {
    run_ctest "$CORE_BUILD_DIR" -R "vidchopper_test_cli_contract|vidchopper_test_ffmpeg_integration"
}

find_qt_root() {
    local candidate
    for candidate in "${Qt6_ROOT:-}" "${QT6_ROOT:-}" "${QTDIR:-}" "$HOME"/Qt/6.9*/macos "$HOME"/Qt/6.9*/gcc_64 /opt/homebrew/opt/qt /opt/homebrew/opt/qt@6; do
        [[ -n "$candidate" && -x "$candidate/bin/qmake" ]] || continue
        if "$candidate/bin/qmake" -query QT_VERSION | grep -q -E '^6\.9(\.|$)'; then
            echo "$candidate"
            return 0
        fi
    done
    return 1
}

gui_build() {
    set_vcpkg_root
    export Qt6_ROOT="$1"
    export CMAKE_PREFIX_PATH="$1${CMAKE_PREFIX_PATH:+:$CMAKE_PREFIX_PATH}"
    cd "$REPO_ROOT"
    cmake --fresh --preset "$GUI_PRESET"
    cmake --build --preset "$GUI_PRESET" --parallel "$JOBS"
}

gui_tests() {
    run_ctest "$GUI_BUILD_DIR" -L qt
}

# Opens a generated video in the real window, drawn off screen, and waits for the marker the window writes once the
# video is loaded.
gui_startup() {
    local work
    work="$(mktemp -d)"
    local ready="$work/ready.txt"
    ffmpeg -hide_banner -loglevel error -y -f lavfi -i testsrc=size=320x180:rate=24 -t 3 -pix_fmt yuv420p \
        "$work/sample.mp4"
    HOME="$work" XDG_CONFIG_HOME="$work/config" QT_QPA_PLATFORM=offscreen "$REPO_ROOT/$GUI_BUILD_DIR/VidChopper" \
        --demo-scene=workspace --demo-source="$work/sample.mp4" --window-size=800x600 --demo-ready-file="$ready" \
        >"$work/gui.log" 2>&1 &
    local gui=$!
    local attempt
    for attempt in $(seq 1 100); do
        [[ ! -s "$ready" ]] || break
        kill -0 "$gui" 2>/dev/null || break
        sleep 0.2
    done
    kill "$gui" 2>/dev/null || true
    wait "$gui" 2>/dev/null || true
    if [[ "$(tr -d '\r\n' <"$ready" 2>/dev/null)" != "ready" ]]; then
        tail -n 50 "$work/gui.log" >&2
        rm -rf "$work"
        fail "Seeded noninteractive GUI startup" "The window did not write its ready marker (attempt $attempt)."
    fi
    rm -rf "$work"
}

quick_tier() {
    run_stage "Pinned clang-format" formatting_checks
    run_stage "Static policy checks" static_checks
    run_stage "Core and CLI build" core_build
    run_stage "Fast tests" fast_tests
}

full_tier() {
    quick_tier
    run_stage "Slow ffmpeg tests" slow_tests
    run_stage "CLI end-to-end fixtures" cli_fixtures
    local qt_root
    if qt_root="$(find_qt_root)"; then
        run_stage "GUI build" gui_build "$qt_root"
        run_stage "Qt settings tests" gui_tests
        if [[ "$(uname -s)" == "Linux" ]]; then
            run_stage "Seeded noninteractive GUI startup" gui_startup
            return 0
        fi
    else
        skip_stage "GUI build" "Qt 6.9 not found; set Qt6_ROOT to run the GUI stages"
        skip_stage "Qt settings tests" "needs the GUI build"
    fi
    skip_stage "Seeded noninteractive GUI startup" "run on Windows with tools/verify.ps1 or from the packaged macOS candidate gate"
}

case "$TIER" in
    Quick) quick_tier ;;
    Full) full_tier ;;
esac

echo
echo "Stage summary:"
printf '  %s\n' "${SUMMARY[@]}"
total=$((SECONDS - SCRIPT_START))
if ((${#SKIPPED[@]} > 0)); then
    echo "Verification tier '$TIER' passed in ${total}s with ${#SKIPPED[@]} skipped stage(s)."
else
    echo "Verification tier '$TIER' passed in ${total}s."
fi
