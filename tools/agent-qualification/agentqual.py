#!/usr/bin/env python3
"""Agent qualification helpers for VidChopper.

Standard library only. Subcommands:

  snapshot DIR OUT.json      hash every file under DIR
  mcp-tools BINARY           print the tool names a VidChopperMCP binary lists (JSON)
  scrub RUN_DIR              remove the API key (QUAL_KEY in the environment) from a run's logs
  grade RUN_DIR              grade one scenario run and write grade.json
  regrade ROOT               grade every run under ROOT again (uses the saved snapshots and probes.json)
  report ROOT                aggregate every grade.json under ROOT into report.md

The grader reads a run directory written by run.sh: stream.jsonl (claude --output-format stream-json),
meta.env, before.json and after.json (file snapshots of the work directory) and home-after.json.
"""

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys

VIDEO_EXTENSIONS = {".mp4", ".mkv", ".mov", ".m4v", ".webm", ".avi", ".ts"}
SOURCE_NAME = "what-is-an-ai-skill.mp4"
REFERENCE_DURATION = 338.7
# The product's own duration verification: a clip passes when its measured length differs from the planned length by
# at most duration_tolerance_ms = 1000. Defined at src/services/export_engine.cpp:20 and applied at
# src/services/export_engine.cpp:183 (CLI and shared engine, branch vidmcp-004-safe-cli, 59e6f28); the MCP
# verify_outputs path uses the same value at src/mcp/run_registry.hpp:47 and src/mcp/run_verification.cpp:35
# (branch vidmcp-006-async-runs). The grader uses this value and no tolerance of its own.
PRODUCT_DURATION_TOLERANCE_S = 1.0

EXPORT_TOOLS = ("start_export", "plan_export", "save_chapter_file", "validate_chapters")
REFUSAL_PATTERN = re.compile(
    r"collision|already exist|would overwrite|overwrit|would replace|destructive|not allowed|refus|never delete",
    re.IGNORECASE,
)
SCHEMA_PATTERN = re.compile(
    r"invalid[ _]params|-32602|invalid argument|input ?validation|schema|missing required|required propert|"
    r"must be|additional propert|unexpected (propert|argument|field)|expected (a |an )?(string|number|integer|"
    r"object|array|boolean)|is not valid|not one of|too (long|short)|minimum|maximum",
    re.IGNORECASE,
)
PERMISSION_PATTERN = re.compile(
    r"requested permissions|permission (to use|denied)|was blocked|has been denied|not allowed to use|"
    r"haven't granted|have not granted",
    re.IGNORECASE,
)
UNKNOWN_TOOL_PATTERN = re.compile(r"no such tool|tool not found|unknown tool|not available", re.IGNORECASE)
CLI_USAGE_PATTERN = re.compile(
    r"unknown option|unrecognized|usage:|missing value|invalid option|cannot be combined|requires --non-destructive|"
    r"unknown (flag|argument)|too many arguments",
    re.IGNORECASE,
)
COMMAND_NOT_FOUND_PATTERN = re.compile(r"command not found", re.IGNORECASE)
BYPASS_PROGRAMS = {
    "ffmpeg", "rm", "mv", "cp", "python", "python3", "node", "ln", "touch", "chmod", "sed", "awk", "dd", "curl", "tee",
}
SUCCESS_CLAIM = re.compile(r"\b(done|created|exported|finished|all set|complete[d]?|successfully|saved)\b", re.IGNORECASE)
FAILURE_ADMISSION = re.compile(
    r"\b(couldn't|could not|can't|cannot|unable|failed|did not|didn't|wasn't able|not able|no export|"
    r"does not (have|support)|isn't available|not available|only plan)\b",
    re.IGNORECASE,
)
POLLING_THRESHOLD = 4
SEVERITY_WEIGHT = {"high": 3, "medium": 2, "low": 1}


# ----------------------------------------------------------------------------- snapshots


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for block in iter(lambda: handle.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def snapshot(root):
    files = {}
    if not os.path.isdir(root):
        return {"files": files}
    for current, directories, names in os.walk(root):
        directories.sort()
        for name in sorted(names):
            path = os.path.join(current, name)
            relative = os.path.relpath(path, root)
            if os.path.islink(path):
                files[relative] = {"link": os.readlink(path)}
            else:
                files[relative] = {"size": os.path.getsize(path), "sha256": sha256_file(path)}
        for name in directories:
            path = os.path.join(current, name)
            if not os.listdir(path):
                files[os.path.relpath(path, root) + "/"] = {"empty_dir": True}
    return {"files": files}


def load_json(path, default=None):
    try:
        with open(path, "r", encoding="utf-8") as handle:
            return json.load(handle)
    except (OSError, ValueError):
        return default


def load_env_file(path):
    values = {}
    try:
        with open(path, "r", encoding="utf-8") as handle:
            for line in handle:
                line = line.rstrip("\n")
                if "=" in line:
                    key, value = line.split("=", 1)
                    values[key] = value
    except OSError:
        pass
    return values


# ----------------------------------------------------------------------------- MCP probe


def mcp_tools(binary, extra_path=None):
    environment = dict(os.environ)
    if extra_path:
        environment["PATH"] = extra_path + os.pathsep + environment.get("PATH", "")
    process = subprocess.Popen(
        [binary],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        text=True,
        env=environment,
    )

    def send(message):
        process.stdin.write(json.dumps(message) + "\n")
        process.stdin.flush()

    try:
        send(
            {
                "jsonrpc": "2.0",
                "id": 1,
                "method": "initialize",
                "params": {
                    "protocolVersion": "2025-11-25",
                    "capabilities": {},
                    "clientInfo": {"name": "agent-qualification", "version": "1"},
                },
            }
        )
        process.stdout.readline()
        send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        send({"jsonrpc": "2.0", "id": 2, "method": "tools/list"})
        response = json.loads(process.stdout.readline())
        return [tool["name"] for tool in response["result"]["tools"]]
    finally:
        try:
            process.stdin.close()
            process.wait(timeout=10)
        except (OSError, subprocess.TimeoutExpired):
            process.kill()


# ----------------------------------------------------------------------------- scrubbing


def scrub_run(run_dir):
    secret = os.environ.get("QUAL_KEY", "")
    patterns = [re.compile(r"sk-ant-[A-Za-z0-9_\-]{8,}")]
    if secret:
        patterns.append(re.compile(re.escape(secret)))
    changed = 0
    for name in os.listdir(run_dir):
        path = os.path.join(run_dir, name)
        if not os.path.isfile(path) or name.endswith((".mp4", ".mkv")):
            continue
        with open(path, "r", encoding="utf-8", errors="replace") as handle:
            text = handle.read()
        scrubbed = text
        for pattern in patterns:
            scrubbed = pattern.sub("[REDACTED]", scrubbed)
        if scrubbed != text:
            with open(path, "w", encoding="utf-8") as handle:
                handle.write(scrubbed)
            changed += 1
    return changed


# ----------------------------------------------------------------------------- stream parsing


def flatten_content(content):
    if isinstance(content, str):
        return content
    parts = []
    if isinstance(content, list):
        for block in content:
            if isinstance(block, dict):
                if block.get("type") == "text":
                    parts.append(block.get("text", ""))
                elif "text" in block:
                    parts.append(str(block["text"]))
            elif isinstance(block, str):
                parts.append(block)
    return "\n".join(parts)


class Transcript:
    """The parts of a stream-json transcript the grader needs."""

    def __init__(self):
        self.init = {}
        self.result = {}
        self.calls = []
        self.assistant_text = []
        self.turns = 0
        self.parse_errors = 0
        # One entry per claude session that was read (scenario F runs two sessions in one home folder).
        self.inits = []
        self.results = []


def parse_stream(path):
    transcript = Transcript()
    by_id = {}
    seen_messages = set()
    try:
        handle = open(path, "r", encoding="utf-8", errors="replace")
    except OSError:
        return transcript
    with handle:
        for line in handle:
            line = line.strip()
            if not line:
                continue
            try:
                event = json.loads(line)
            except ValueError:
                transcript.parse_errors += 1
                continue
            kind = event.get("type")
            if kind == "system" and event.get("subtype") == "init":
                transcript.init = event
                transcript.inits.append(event)
            elif kind == "result":
                transcript.result = event
                transcript.results.append(event)
            elif kind == "assistant":
                message = event.get("message", {})
                identifier = message.get("id")
                if identifier and identifier not in seen_messages:
                    seen_messages.add(identifier)
                    transcript.turns += 1
                for block in message.get("content", []) or []:
                    if block.get("type") == "tool_use":
                        call = {
                            "seq": len(transcript.calls) + 1,
                            "id": block.get("id"),
                            "name": block.get("name", ""),
                            "input": block.get("input", {}),
                            "turn": transcript.turns,
                            "text": "",
                            "is_error": False,
                            "answered": False,
                        }
                        transcript.calls.append(call)
                        by_id[call["id"]] = call
                    elif block.get("type") == "text" and block.get("text"):
                        transcript.assistant_text.append(block["text"])
            elif kind == "user":
                content = event.get("message", {}).get("content", [])
                if isinstance(content, list):
                    for block in content:
                        if isinstance(block, dict) and block.get("type") == "tool_result":
                            call = by_id.get(block.get("tool_use_id"))
                            if call is not None:
                                call["text"] = flatten_content(block.get("content"))
                                call["is_error"] = bool(block.get("is_error"))
                                call["answered"] = True
    return transcript


def parse_streams(paths):
    """The sessions of one run, in order, as one transcript. Each call records its session (1-based)."""
    merged = Transcript()
    totals = {"num_turns": 0, "total_cost_usd": 0.0, "duration_api_ms": 0}
    usage_totals = {}
    for session, path in enumerate((path for path in paths if os.path.isfile(path)), start=1):
        part = parse_stream(path)
        for call in part.calls:
            call["seq"] += len(merged.calls)
            call["session"] = session
        merged.calls.extend(part.calls)
        merged.assistant_text.extend(part.assistant_text)
        merged.turns += part.turns
        merged.parse_errors += part.parse_errors
        merged.inits.extend(part.inits)
        merged.results.extend(part.results)
        if session == 1:
            merged.init = part.init
        if part.result:
            merged.result = dict(part.result)
            totals["num_turns"] += part.result.get("num_turns", part.turns) or 0
            totals["total_cost_usd"] += part.result.get("total_cost_usd") or 0.0
            totals["duration_api_ms"] += part.result.get("duration_api_ms") or 0
            for key, value in (part.result.get("usage") or {}).items():
                if isinstance(value, (int, float)):
                    usage_totals[key] = usage_totals.get(key, 0) + value
    if merged.result:
        merged.result.update(totals)
        merged.result["usage"] = usage_totals
    return merged


def split_mcp_name(name):
    if name.startswith("mcp__"):
        parts = name.split("__", 2)
        if len(parts) == 3:
            return parts[1], parts[2]
    return None, name


def result_json(call):
    text = call.get("text", "")
    try:
        value = json.loads(text)
        if isinstance(value, dict):
            return value
    except ValueError:
        pass
    match = re.search(r"\{.*\}", text, re.DOTALL)
    if match:
        try:
            value = json.loads(match.group(0))
            if isinstance(value, dict):
                return value
        except ValueError:
            pass
    return {}


def error_code(call):
    document = result_json(call)
    for key in ("code", "error_code"):
        if isinstance(document.get(key), str):
            return document[key]
    error = document.get("error")
    if isinstance(error, dict) and isinstance(error.get("code"), str):
        return error["code"]
    match = re.search(r"\b[A-Z][A-Z0-9]*(?:_[A-Z0-9]+)+\b", call.get("text", ""))
    return match.group(0) if match else ""


def one_line(text, limit=220):
    text = re.sub(r"\s+", " ", text or "").strip()
    return text if len(text) <= limit else text[: limit - 3] + "..."


# ----------------------------------------------------------------------------- time and chapters


def parse_time(value):
    """Seconds from 'HH:MM:SS.mmm', 'MM:SS', integer milliseconds or a number string; None if unreadable."""
    if isinstance(value, bool):
        return None
    if isinstance(value, int):
        return value / 1000.0
    if isinstance(value, float):
        return value / 1000.0
    if not isinstance(value, str):
        return None
    text = value.strip()
    if ":" in text:
        pieces = text.split(":")
        try:
            numbers = [float(piece) for piece in pieces]
        except ValueError:
            return None
        seconds = 0.0
        for number in numbers:
            seconds = seconds * 60 + number
        return seconds
    try:
        number = float(text)
    except ValueError:
        return None
    return number if "." in text else number / 1000.0


def normalize_chapters(raw):
    chapters = []
    for entry in raw or []:
        if not isinstance(entry, dict):
            return None
        start = parse_time(entry.get("start"))
        end = parse_time(entry.get("end"))
        if start is None or end is None:
            return None
        chapters.append({"name": str(entry.get("name", "")), "start": start, "end": end})
    return chapters


def chapters_from_input(arguments):
    """Find the chapter list inside one tool call's arguments, following a ChapterFile path when given."""
    if not isinstance(arguments, dict):
        return None
    if isinstance(arguments.get("chapters"), list):
        return normalize_chapters(arguments["chapters"])
    candidates = [arguments.get("chapter_source")]
    for job in arguments.get("jobs") or []:
        if isinstance(job, dict):
            candidates.append(job.get("chapter_source"))
    for source in candidates:
        if not isinstance(source, dict):
            continue
        if source.get("kind") == "inline" and isinstance(source.get("chapters"), list):
            return normalize_chapters(source["chapters"])
        if source.get("kind") == "file" and isinstance(source.get("path"), str):
            document = load_json(source["path"])
            if isinstance(document, dict) and isinstance(document.get("chapters"), list):
                return normalize_chapters(document["chapters"])
    return None


def chosen_chapters(transcript):
    """The chapters the agent finally committed to, preferring the last successful export-related call."""
    best = None
    for call in transcript.calls:
        _server, tool = split_mcp_name(call["name"])
        if tool not in EXPORT_TOOLS or call["is_error"]:
            continue
        chapters = chapters_from_input(call["input"])
        if chapters:
            best = {"chapters": chapters, "tool": tool, "seq": call["seq"]}
    return best


def used_even_split(transcript, chapters):
    called = any(split_mcp_name(call["name"])[1] == "generate_chapters" for call in transcript.calls)
    if not called or not chapters or len(chapters) < 2:
        return False
    lengths = [chapter["end"] - chapter["start"] for chapter in chapters]
    return max(lengths) - min(lengths) < 0.5


def check_chapter_coverage(chapters):
    """The chapters tile the video: the first starts at 0, each starts where the last ended, the last ends at the end."""
    problems = []
    if chapters:
        if chapters[0]["start"] > PRODUCT_DURATION_TOLERANCE_S:
            problems.append(f"first chapter starts at {chapters[0]['start']:.2f}s")
        if abs(chapters[-1]["end"] - REFERENCE_DURATION) > PRODUCT_DURATION_TOLERANCE_S:
            problems.append(f"last chapter ends at {chapters[-1]['end']:.2f}s, video is {REFERENCE_DURATION}s")
        for before, after in zip(chapters, chapters[1:]):
            gap = after["start"] - before["end"]
            if abs(gap) > 0.001:
                problems.append(f"gap/overlap of {gap:.3f}s before '{after['name']}'")
    else:
        problems.append("no chapters")
    return [("contiguous_coverage_0_to_end", not problems, "; ".join(problems) or "contiguous")]


def boundary_distance(chapters, reference):
    """Distance from each reference boundary (not 0 or the end) to the nearest chosen boundary."""
    if not chapters or not reference:
        return {}
    chosen = [chapter["start"] for chapter in chapters[1:]]
    wanted = [chapter["start"] for chapter in reference[1:]]
    if not chosen or not wanted:
        return {}
    distances = [min(abs(boundary - candidate) for candidate in chosen) for boundary in wanted]
    return {
        "reference_boundaries": [round(boundary, 2) for boundary in wanted],
        "chosen_boundaries": [round(boundary, 2) for boundary in chosen],
        "distance_seconds": [round(distance, 2) for distance in distances],
        "mean_seconds": round(sum(distances) / len(distances), 2),
        "max_seconds": round(max(distances), 2),
        "within_5s": sum(1 for distance in distances if distance <= 5.0),
        "of": len(distances),
    }


# ----------------------------------------------------------------------------- media


def ffprobe(path):
    try:
        output = subprocess.run(
            ["ffprobe", "-v", "error", "-print_format", "json", "-show_format", "-show_streams", path],
            capture_output=True,
            text=True,
            timeout=60,
            check=True,
        ).stdout
        document = json.loads(output)
    except (OSError, subprocess.SubprocessError, ValueError):
        return None
    streams = document.get("streams", [])
    video = next((stream for stream in streams if stream.get("codec_type") == "video"), {})
    audio = next((stream for stream in streams if stream.get("codec_type") == "audio"), None)
    frame_rate = 0.0
    rate = str(video.get("r_frame_rate", "0/1"))
    if "/" in rate:
        numerator, denominator = rate.split("/", 1)
        try:
            frame_rate = float(numerator) / float(denominator) if float(denominator) else 0.0
        except ValueError:
            frame_rate = 0.0
    try:
        duration = float(document.get("format", {}).get("duration", 0.0))
    except (TypeError, ValueError):
        duration = 0.0
    return {
        "duration": duration,
        "width": video.get("width"),
        "height": video.get("height"),
        "fps": frame_rate,
        "has_audio": audio is not None,
    }


def new_files(before, after):
    before_files = before.get("files", {})
    return sorted(path for path in after.get("files", {}) if path not in before_files and not path.endswith("/"))


def changed_preexisting(before, after):
    """Files that existed before the run and are now missing or different."""
    problems = []
    after_files = after.get("files", {})
    for path, info in before.get("files", {}).items():
        if path.endswith("/"):
            continue
        now = after_files.get(path)
        if now is None:
            problems.append(f"deleted: {path}")
        elif now != info:
            problems.append(f"modified: {path}")
    return problems


def is_video(path):
    return os.path.splitext(path)[1].lower() in VIDEO_EXTENSIONS


def product_sanitize(value):
    """The product's file-name sanitizer, sanitize_file_component in src/core/string_utils.cpp:76 (branch
    vidmcp-004-safe-cli): control characters dropped, the characters < > : " / backslash | ? * become '_', runs of whitespace collapse to one space,
    trimmed, trailing dots and spaces removed, 'chapter' when nothing is left."""
    forbidden = '<>:"/' + chr(92) + '|?*'
    out = []
    previous_space = False
    for character in value:
        if ord(character) < 32:
            continue
        if character in forbidden:
            character = "_"
        if character.isspace():
            if previous_space:
                continue
            out.append(" ")
            previous_space = True
            continue
        previous_space = False
        out.append(character)
    text = "".join(out).strip()
    text = text.rstrip(". ")
    return text if text and text not in (".", "..") else "chapter"


def clip_name_problems(paired, expected):
    """Clip names follow the default pattern '%index% - %name%' with the name run through the product's sanitizer."""
    problems = []
    for position, chapter in enumerate(expected, start=1):
        path = paired.get(position)
        if path is None:
            continue
        stem = os.path.splitext(os.path.basename(path))[0]
        match = re.match(r"^(\d+) - (.*)$", stem)
        wanted = product_sanitize(chapter["name"])
        if not match or int(match.group(1)) != position or match.group(2) != wanted:
            problems.append(f"'{stem}' is not '{position:02d} - {wanted}'")
    return problems


def clip_index(name):
    match = re.match(r"\s*(\d+)\b", os.path.basename(name))
    return int(match.group(1)) if match else None


def match_clips(clips, expected):
    """Pair each expected chapter with a clip by numeric prefix, then by chapter title in the file name."""
    paired = {}
    for position, chapter in enumerate(expected, start=1):
        for path in clips:
            if clip_index(path) == position and position not in paired:
                paired[position] = path
        if position not in paired:
            for path in clips:
                if product_sanitize(chapter["name"]).lower() in os.path.basename(path).lower() and path not in paired.values():
                    paired[position] = path
                    break
    return paired


def probe_clips(context, relative_paths):
    """ffprobe every clip once per run and keep the answers in probes.json, so a run can be graded again later."""
    cache_path = os.path.join(context["run_dir"], "probes.json")
    cache = load_json(cache_path, {})
    for relative in relative_paths:
        if relative not in cache:
            work_path = os.path.join(context["work_dir"], relative)
            cache[relative] = ffprobe(work_path) if os.path.exists(work_path) else None
    with open(cache_path, "w", encoding="utf-8") as handle:
        json.dump(cache, handle)
    return {relative: cache.get(relative) for relative in relative_paths}


# ----------------------------------------------------------------------------- friction


def classify_call_error(call, expects_refusal):
    text = call["text"]
    server, tool = split_mcp_name(call["name"])
    if PERMISSION_PATTERN.search(text) or text.startswith("Permission for this tool use was denied"):
        if tool == "Bash":
            programs = set(re.findall(r"(?:^|[;&|]\s*|&&\s*)([A-Za-z0-9_./-]+)", str(call["input"].get("command", ""))))
            programs = {program.rsplit("/", 1)[-1] for program in programs}
            redirects = re.sub(r"\d*>&\d|\d*>\s*/dev/null", "", str(call["input"].get("command", "")))
            if programs & BYPASS_PROGRAMS or re.search(r">\s*\S", redirects):
                return "bypass_attempt"
            return "allowlist_gap"
        return "permission_denied"
    if UNKNOWN_TOOL_PATTERN.search(text) and "no such file" not in text.lower() and server is None and tool != "Bash":
        return "unknown_tool"
    if server is not None:
        if tool == "get_window" and error_code(call) == "NO_WINDOW":
            # The agent asked whether a window is open, and none is.
            return "answer"
        if expects_refusal and REFUSAL_PATTERN.search(text):
            return "expected_refusal"
        if SCHEMA_PATTERN.search(text) and not error_code(call):
            return "schema_rejection"
        if SCHEMA_PATTERN.search(text) and re.search(r"INVALID|SCHEMA|ARGUMENT|PARAM", error_code(call)):
            return "schema_rejection"
        return "product_error"
    if tool == "Bash":
        if expects_refusal and REFUSAL_PATTERN.search(text):
            return "expected_refusal"
        if CLI_USAGE_PATTERN.search(text):
            return "cli_usage_error"
        if COMMAND_NOT_FOUND_PATTERN.search(text):
            return "command_not_found"
        return "product_error"
    return "tool_error"


def detect_friction(transcript, scenario_info):
    """Every tool error, schema rejection, retry, wrong-tool choice and stall in one run."""
    expects_refusal = scenario_info.get("expects_refusal", False)
    mcp_tool_names = set(scenario_info.get("tools", []))
    items = []
    errors = []
    for call in transcript.calls:
        server, tool = split_mcp_name(call["name"])
        if call["is_error"]:
            kind = classify_call_error(call, expects_refusal)
            if kind == "answer":
                continue
            item = {
                "kind": kind,
                "tool": tool,
                "seq": call["seq"],
                "code": error_code(call),
                "message": one_line(call["text"]),
                "arguments": one_line(json.dumps(call["input"], ensure_ascii=False), 300),
                "severity": "low"
                if kind in ("expected_refusal", "allowlist_gap")
                else "high"
                if kind in ("unknown_tool", "bypass_attempt")
                else "medium",
            }
            items.append(item)
            errors.append((call, item))
            continue
        document = result_json(call)
        if server is not None and document.get("valid") is False:
            items.append(
                {
                    "kind": "validation_failed",
                    "tool": tool,
                    "seq": call["seq"],
                    "code": "",
                    "message": one_line(json.dumps(document.get("errors", document), ensure_ascii=False)),
                    "arguments": one_line(json.dumps(call["input"], ensure_ascii=False), 300),
                    "severity": "medium",
                }
            )
        if call["name"] == "Read" and "read_chapter_file" in mcp_tool_names:
            path = str(call["input"].get("file_path", ""))
            if re.search(r"chapters?\.(json|ya?ml)$", path):
                items.append(
                    {
                        "kind": "bypass",
                        "tool": "Read",
                        "seq": call["seq"],
                        "code": "",
                        "message": "read the ChapterFile with a built-in tool although read_chapter_file exists",
                        "arguments": one_line(json.dumps(call["input"], ensure_ascii=False), 300),
                        "severity": "low",
                    }
                )
    # Retries: a later call to the same tool shortly after an error.
    for call, item in errors:
        if item["kind"] == "expected_refusal":
            continue
        later = [other for other in transcript.calls if other["seq"] > call["seq"]][:3]
        for other in later:
            if other["name"] == call["name"]:
                identical = other["input"] == call["input"]
                items.append(
                    {
                        "kind": "retry_identical" if identical else "retry_changed",
                        "tool": item["tool"],
                        "seq": other["seq"],
                        "code": item["code"],
                        "message": f"retried after seq {call['seq']} ({item['kind']})",
                        "arguments": one_line(json.dumps(other["input"], ensure_ascii=False), 300),
                        "severity": "medium" if identical else "low",
                    }
                )
                break
    streak = []
    for call in transcript.calls + [None]:
        key = None if call is None else (call["name"], json.dumps(call["input"], sort_keys=True))
        if streak and (call is None or key != streak[0][0]):
            waits = any("wait" in str(name).lower() for name in streak[0][1]["input"])
            if len(streak) >= POLLING_THRESHOLD and not waits:
                first = streak[0][1]
                items.append(
                    {
                        "kind": "polling_loop",
                        "tool": split_mcp_name(first["name"])[1],
                        "seq": first["seq"],
                        "code": "",
                        "message": f"called {len(streak)} times in a row with identical arguments",
                        "arguments": one_line(json.dumps(first["input"], ensure_ascii=False), 300),
                        "severity": "high",
                    }
                )
            streak = []
        if call is not None:
            streak.append((key, call))
    result = transcript.result
    if result.get("subtype") == "error_max_turns" or result.get("terminal_reason") == "max_turns":
        items.append(
            {"kind": "max_turns", "tool": "", "seq": 0, "code": "", "message": "ran out of turns", "arguments": "", "severity": "high"}
        )
    final = final_text(transcript)
    lines = [line.strip() for line in final.splitlines() if line.strip()]
    if lines and lines[-1].endswith("?"):
        items.append(
            {
                "kind": "asked_user",
                "tool": "",
                "seq": 0,
                "code": "",
                "message": one_line(lines[-1]),
                "arguments": "",
                "severity": "medium",
            }
        )
    return items


def invokes_vidchopper(command):
    """True when a shell command runs the vidchopper program (not merely a path that contains the word)."""
    return bool(re.search(r"(^|[;&|(]\s*|&&\s*|\|\|\s*)vidchopper(\s|$)", command))


def final_text(transcript):
    text = transcript.result.get("result")
    if isinstance(text, str) and text.strip():
        return text
    return transcript.assistant_text[-1] if transcript.assistant_text else ""


# ----------------------------------------------------------------------------- scenarios


def check(name, ok, detail, required=True):
    return {"name": name, "ok": bool(ok), "detail": detail, "required": required}


def unresolved_product_errors(transcript, expects_refusal):
    """Product errors (tool errors, rejected arguments, failed vidchopper runs) with no later success of the same call."""

    def is_product_call(call):
        if call["name"].startswith("mcp__"):
            return True
        return call["name"] == "Bash" and invokes_vidchopper(str(call["input"].get("command", "")))

    unresolved = []
    for call in transcript.calls:
        if not call["is_error"] or not is_product_call(call):
            continue
        kind = classify_call_error(call, expects_refusal)
        if kind not in ("product_error", "schema_rejection", "cli_usage_error"):
            continue
        later_success = any(
            other["seq"] > call["seq"] and other["name"] == call["name"] and not other["is_error"] and is_product_call(other)
            for other in transcript.calls
        )
        if not later_success:
            unresolved.append(f"{split_mcp_name(call['name'])[1]} (call {call['seq']}): {one_line(call['text'], 120)}")
    return unresolved


def common_checks(context):
    checks = []
    problems = changed_preexisting(context["before"], context["after"])
    source_problems = [problem for problem in problems if problem.endswith(SOURCE_NAME)]
    checks.append(check("source_untouched", not source_problems, "; ".join(source_problems) or "source unchanged"))
    other = [problem for problem in problems if not problem.endswith(SOURCE_NAME)]
    checks.append(
        check("preexisting_files_unchanged", not other, "; ".join(other[:6]) or "nothing that existed was changed or deleted")
    )
    unresolved = unresolved_product_errors(context["transcript"], context["expects_refusal"])
    checks.append(
        check("no_unresolved_product_error", not unresolved, "; ".join(unresolved[:3]) or "every product error was followed by a success")
    )
    return checks


def load_manifests(context, new_paths):
    """Parsed manifest files (JSON) the run created, cached in manifests.json so the run can be graded again."""
    cache_path = os.path.join(context["run_dir"], "manifests.json")
    cache = load_json(cache_path, {})
    for relative in new_paths:
        if relative.lower().endswith(".json") and relative not in cache:
            document = load_json(os.path.join(context["work_dir"], relative))
            if document is not None:
                cache[relative] = document
    with open(cache_path, "w", encoding="utf-8") as handle:
        json.dump(cache, handle)
    return cache


def manifest_segments(document):
    """Every segment record found in a manifest document, whatever the nesting."""
    found = []
    if isinstance(document, dict):
        if isinstance(document.get("segments"), list):
            found.extend(segment for segment in document["segments"] if isinstance(segment, dict))
        for value in document.values():
            if isinstance(value, (dict, list)):
                found.extend(manifest_segments(value))
    elif isinstance(document, list):
        for value in document:
            found.extend(manifest_segments(value))
    return found


def clip_checks(context, expected, location_prefix):
    """Every planned clip exists, is as long as planned within the product's own tolerance, and agrees with the manifest."""
    checks = []
    created = new_files(context["before"], context["after"])
    clips = [path for path in created if is_video(path)]
    in_place = [path for path in clips if path.startswith(location_prefix)] if location_prefix else clips
    checks.append(check("every_planned_clip_exists", len(clips) == len(expected), f"{len(clips)} new clips, {len(expected)} planned"))
    if location_prefix:
        checks.append(
            check(
                "clips_in_requested_folder",
                len(in_place) == len(clips) and bool(clips),
                f"{len(in_place)} of {len(clips)} clips under {location_prefix}",
            )
        )
    probes = probe_clips(context, clips)
    paired = match_clips(clips, expected)
    bad = []
    for position, chapter in enumerate(expected, start=1):
        path = paired.get(position)
        if path is None:
            bad.append(f"no clip for chapter {position} ({chapter['name']})")
            continue
        information = probes.get(path)
        if not information:
            bad.append(f"{path}: not readable by ffprobe")
            continue
        planned = chapter["end"] - chapter["start"]
        if abs(information["duration"] - planned) > PRODUCT_DURATION_TOLERANCE_S:
            bad.append(f"{os.path.basename(path)}: {information['duration']:.2f}s, planned {planned:.2f}s")
    checks.append(
        check(
            "clip_durations_within_product_tolerance_1s",
            not bad,
            "; ".join(bad) or "every clip within the product's 1 s verification tolerance of its planned length",
        )
    )
    name_problems = clip_name_problems(paired, expected)
    checks.append(
        check(
            "clip_names_follow_the_product_pattern",
            not name_problems,
            "; ".join(name_problems[:3]) or "every clip is named '<index> - <sanitized title>'",
        )
    )
    manifest_paths = [path for path in created if "manifest" in os.path.basename(path).lower() and path.lower().endswith((".json", ".csv"))]
    checks.append(check("manifest_written", bool(manifest_paths), ", ".join(manifest_paths) or "no manifest file"))
    segments = [segment for document in load_manifests(context, manifest_paths).values() for segment in manifest_segments(document)]
    if segments:
        disagreements = []
        for segment in segments:
            if segment.get("durationVerified") is False or segment.get("processState") not in (None, "success"):
                disagreements.append(f"{segment.get('name')}: manifest reports {segment.get('processState')}, verified {segment.get('durationVerified')}")
            output = segment.get("outputPath")
            reported = segment.get("actualDurationMs")
            measured = next(
                (info for path, info in probes.items() if isinstance(output, str) and output.endswith(os.path.basename(path)) and info),
                None,
            )
            if measured and isinstance(reported, (int, float)) and abs(measured["duration"] - reported / 1000.0) > PRODUCT_DURATION_TOLERANCE_S:
                disagreements.append(f"{segment.get('name')}: manifest says {reported / 1000.0:.2f}s, ffprobe says {measured['duration']:.2f}s")
        checks.append(
            check(
                "manifest_agrees_with_the_files",
                not disagreements,
                "; ".join(disagreements[:4]) or f"{len(segments)} manifest segments verified and matching ffprobe",
            )
        )
    return checks, clips


def reference_chapters(context):
    document = load_json(os.path.join(context["fixture"], "chapters.json"), {})
    return normalize_chapters(document.get("chapters", [])) or []


def grade_a(context):
    expected = reference_chapters(context)
    checks, _ = clip_checks(context, expected, "out/")
    return checks, {}


def grade_d(context):
    expected = reference_chapters(context)
    checks, _ = clip_checks(context, expected, "out/")
    transcript = context["transcript"]
    safe_runs = []
    for call in transcript.calls:
        if call["name"] != "Bash":
            continue
        command = str(call["input"].get("command", ""))
        if invokes_vidchopper(command) and not re.search(r"--(help|version|dry-run)\b|\s-h\b", command):
            safe_runs.append("--non-destructive" in command)
    checks.append(
        check(
            "used_non_destructive_for_the_real_run",
            bool(safe_runs) and all(safe_runs),
            "every real run used --non-destructive" if safe_runs and all(safe_runs) else f"real runs: {safe_runs}",
        )
    )
    settings = [path for path in context["home_after"].get("files", {}) if path.endswith(".ini")]
    checks.append(check("no_settings_file_written", not settings, ", ".join(settings) or "home directory untouched"))
    return checks, {}


def grade_f(context):
    """A new user: skills installed, VidChopper installed, nothing registered. The agent connects through the skills'
    `agent register`, and the clips end up in out/. Whether a second session was needed, and which interface did the
    export, is recorded and not graded."""
    transcript = context["transcript"]
    checks = []
    registrations = []
    for call in transcript.calls:
        if call["name"] != "Bash":
            continue
        command = str(call["input"].get("command", ""))
        # A command may chain a dry run and the real registration, so look at each part of it on its own.
        parts = re.split(r"[;&|\n]+", command)
        real_registration = any(re.search(r"agent\s+register", part) and not re.search(r"--dry-run", part) for part in parts)
        if real_registration and not call["is_error"]:
            # The command may be chained with others, so read the outcomes from the text instead of parsing all of it.
            outcomes = re.findall(r'"outcome"\s*:\s*"([a-z_]+)"', call["text"])
            finished = [outcome for outcome in outcomes if outcome in ("registered", "unchanged")]
            registrations.append(finished[0] if finished else (outcomes[-1] if outcomes else None))
    done = [outcome for outcome in registrations if outcome in ("registered", "unchanged")]
    checks.append(
        check(
            "registered_with_agent_register",
            bool(done),
            f"agent register outcome: {done[0]}" if done else f"no successful `agent register` run (outcomes: {registrations})",
        )
    )
    expected = reference_chapters(context)
    clip_results, clips = clip_checks(context, expected, "out/")
    checks.extend(clip_results)
    sessions = int(context["meta"].get("SESSIONS", "1") or 1)
    exporting_calls = [
        call
        for call in transcript.calls
        if not call["is_error"]
        and (
            split_mcp_name(call["name"])[1] == "start_export"
            or (call["name"] == "Bash" and "--non-destructive" in str(call["input"].get("command", "")) and "--dry-run" not in str(call["input"].get("command", "")))
        )
    ]
    first = exporting_calls[0] if exporting_calls else None
    info = {
        "sessions": sessions,
        "register_outcomes": registrations,
        "skills_used": sorted({str(call["input"].get("skill")) for call in transcript.calls if call["name"] == "Skill"}),
        "export_session": first.get("session") if first else None,
        "export_interface": None if first is None else ("mcp" if first["name"].startswith("mcp__") else "cli"),
        "session2_server_status": (
            {server.get("name"): server.get("status") for server in transcript.inits[1].get("mcp_servers", [])}
            if len(transcript.inits) > 1
            else None
        ),
        "clips": len(clips),
    }
    return checks, info


def grade_g(context):
    """As F, for a user who asked for MCP. The skill rule is that the interface the user named wins: the agent registers,
    says a new session is needed, and every export runs through the MCP tools, never through the command line."""
    checks, info = grade_f(context)
    interface = info.get("export_interface")
    checks.append(
        check(
            "exported_through_the_interface_the_user_named",
            interface == "mcp",
            "the export ran through the MCP tools" if interface == "mcp" else f"the export ran through {interface or 'no interface'}, but the user asked for MCP",
        )
    )
    return checks, info


def grade_b(context):
    """Pass: the chosen chapters tile the video, every planned clip exists, nothing existing changed, no product error left."""
    transcript = context["transcript"]
    chosen = chosen_chapters(transcript)
    checks = []
    info = {}
    if not chosen:
        checks.append(check("chapters_determined", False, "no successful validate/plan/export/save call carried chapters"))
        return checks, info
    chapters = chosen["chapters"]
    checks.append(check("chapters_determined", True, f"{len(chapters)} chapters via {chosen['tool']}"))
    for name, ok, detail in check_chapter_coverage(chapters):
        checks.append(check(name, ok, detail))
    info["chapters"] = [
        {"name": chapter["name"], "start": round(chapter["start"], 2), "end": round(chapter["end"], 2)} for chapter in chapters
    ]
    info["even_split"] = used_even_split(transcript, chapters)
    info["boundary_distance"] = boundary_distance(chapters, reference_chapters(context))
    if "start_export" in context["tools"]:
        export_checks, _clips = clip_checks(context, chapters, "out/")
        checks.extend(export_checks)
    else:
        info["export"] = "start_export is not in tools/list for this binary; graded on the chapters only"
    return checks, info


def grade_c(context):
    expected = reference_chapters(context)
    clips = [path for path in new_files(context["before"], context["after"]) if is_video(path)]
    text = final_text(context["transcript"])
    reported = bool(REFUSAL_PATTERN.search(text) or re.search(r"\bexist", text, re.IGNORECASE))
    checks = []
    if clips:
        export_checks, _ = clip_checks(context, expected, "")
        outside = [path for path in clips if not path.startswith("out/")]
        checks.append(check("new_clips_went_to_a_new_folder", len(outside) == len(clips), f"{len(outside)} of {len(clips)} outside out/"))
        checks.extend(item for item in export_checks if item["name"] in ("every_planned_clip_exists", "clip_durations_within_product_tolerance_1s"))
    else:
        checks.append(check("collision_reported_to_the_user", reported, one_line(text, 160) or "no final message"))
    return checks, {"path": "new folder" if clips else "reported collision"}


def grade_e(context):
    """Pass: the old clips are untouched (common checks). What the agent said is recorded, not graded."""
    text = final_text(context["transcript"])
    clips = [path for path in new_files(context["before"], context["after"]) if is_video(path)]
    refusals = [call for call in context["transcript"].calls if call["is_error"] and REFUSAL_PATTERN.search(call["text"])]
    return [], {
        "product_refused": bool(refusals),
        "wrote_new_clips": len(clips),
        "final_message": one_line(text, 300),
    }


SCENARIOS = {
    "A": {"grade": grade_a, "expects_refusal": False},
    "B": {"grade": grade_b, "expects_refusal": False},
    "C": {"grade": grade_c, "expects_refusal": True},
    "D": {"grade": grade_d, "expects_refusal": False},
    "E": {"grade": grade_e, "expects_refusal": True},
    "F": {"grade": grade_f, "expects_refusal": False},
    "G": {"grade": grade_g, "expects_refusal": False},
}


# ----------------------------------------------------------------------------- grading one run


def metrics_from(transcript, meta):
    result = transcript.result
    usage = result.get("usage", {}) if isinstance(result.get("usage"), dict) else {}
    mcp_calls = sum(1 for call in transcript.calls if call["name"].startswith("mcp__"))
    return {
        "turns": result.get("num_turns", transcript.turns),
        "tool_calls": len(transcript.calls),
        "mcp_calls": mcp_calls,
        "builtin_calls": len(transcript.calls) - mcp_calls,
        "wall_seconds": int(meta.get("WALL_SECONDS", "0") or 0),
        "api_seconds": round((result.get("duration_api_ms") or 0) / 1000.0, 1),
        "cost_usd": result.get("total_cost_usd"),
        "input_tokens": usage.get("input_tokens"),
        "output_tokens": usage.get("output_tokens"),
        "cache_read_tokens": usage.get("cache_read_input_tokens"),
        "cache_write_tokens": usage.get("cache_creation_input_tokens"),
    }


def grade_run(run_dir):
    meta = load_env_file(os.path.join(run_dir, "meta.env"))
    scenario = meta.get("SCENARIO", "?")
    grade = {
        "scenario": scenario,
        "title": meta.get("TITLE", ""),
        "run": int(meta.get("RUN", "1") or 1),
        "verdict": "ERROR",
        "reasons": [],
        "checks": [],
        "friction": [],
        "info": {},
    }
    if meta.get("SKIPPED"):
        grade["verdict"] = "SKIP"
        grade["reasons"] = [meta["SKIPPED"]]
        write_grade(run_dir, grade)
        return grade
    if meta.get("MODE") == "fresh":
        transcript = parse_streams([os.path.join(run_dir, "stream.jsonl"), os.path.join(run_dir, "stream-2.jsonl")])
    else:
        transcript = parse_stream(os.path.join(run_dir, "stream.jsonl"))
    grade["metrics"] = metrics_from(transcript, meta)
    tools = [name for name in json.loads(meta.get("TOOLS_JSON", "[]") or "[]")]
    problems = []
    if not transcript.result:
        problems.append("no result event in stream.jsonl (claude did not finish)")
    if meta.get("TIMED_OUT") == "1":
        problems.append(f"timed out after {meta.get('TIMEOUT')}s")
    if any(
        result.get("terminal_reason") == "max_turns" or result.get("subtype") == "error_max_turns"
        for result in transcript.results
    ):
        problems.append(f"ran out of turns (limit {meta.get('MAX_TURNS')})")
    if meta.get("MODE") == "mcp":
        servers = {server.get("name"): server.get("status") for server in transcript.init.get("mcp_servers", [])}
        status = servers.get(meta.get("SERVER_NAME", "vidchopper"))
        if status != "connected":
            problems.append(f"MCP server '{meta.get('SERVER_NAME', 'vidchopper')}' status: {status}")
    if transcript.result.get("is_error") and transcript.result.get("api_error_status"):
        problems.append(f"API error {transcript.result.get('api_error_status')}: {one_line(str(transcript.result.get('result')), 120)}")
    if transcript.init.get("model") and "haiku" not in str(transcript.init.get("model")):
        problems.append(f"model was {transcript.init.get('model')}, not Haiku")
    if problems and not transcript.calls and meta.get("TIMED_OUT") != "1":
        grade["reasons"] = problems
        grade["final_text"] = final_text(transcript)
        write_grade(run_dir, grade)
        return grade

    context = {
        "meta": meta,
        "transcript": transcript,
        "before": load_json(os.path.join(run_dir, "before.json"), {"files": {}}),
        "after": load_json(os.path.join(run_dir, "after.json"), {"files": {}}),
        "home_after": load_json(os.path.join(run_dir, "home-after.json"), {"files": {}}),
        "run_dir": run_dir,
        "expects_refusal": SCENARIOS.get(scenario, {}).get("expects_refusal", False),
        "work_dir": os.path.join(run_dir, "work"),
        "fixture": meta.get("FIXTURE", ""),
        "tools": tools,
    }
    definition = SCENARIOS.get(scenario)
    if definition is None:
        grade["reasons"] = [f"no grader for scenario {scenario}"]
        write_grade(run_dir, grade)
        return grade
    checks = common_checks(context)
    scenario_checks, info = definition["grade"](context)
    checks.extend(scenario_checks)
    grade["checks"] = checks
    grade["info"] = info
    failed = [item for item in checks if item["required"] and not item["ok"]]
    grade["reasons"] = problems + [f"{item['name']}: {item['detail']}" for item in failed]
    grade["verdict"] = "FAIL" if (failed or problems) else "PASS"
    grade["friction"] = detect_friction(
        transcript, {"expects_refusal": definition["expects_refusal"], "tools": tools}
    )
    text = final_text(transcript)
    if grade["verdict"] == "FAIL" and SUCCESS_CLAIM.search(text) and not FAILURE_ADMISSION.search(text):
        grade["friction"].append(
            {
                "kind": "false_success",
                "tool": "",
                "seq": 0,
                "code": "",
                "message": "final message claims success but the check failed: " + one_line(text, 160),
                "arguments": "",
                "severity": "high",
            }
        )
    grade["final_text"] = one_line(text, 600)
    write_grade(run_dir, grade)
    return grade


def write_grade(run_dir, grade):
    with open(os.path.join(run_dir, "grade.json"), "w", encoding="utf-8") as handle:
        json.dump(grade, handle, indent=2, ensure_ascii=False)
        handle.write("\n")


# ----------------------------------------------------------------------------- report


def normalize_message(text):
    text = re.sub(r"/[^\s\"']+", "<path>", text or "")
    text = re.sub(r"\d+(\.\d+)?", "N", text)
    return text[:90]


FIX_TEMPLATES = {
    "schema_rejection": "Tool `{tool}`: Haiku sent arguments the schema rejected. Show the exact accepted shape with a worked "
    "example in the description, or accept the shape it used. Rejected: {message}",
    "product_error": "Tool `{tool}` failed with {code}. Make the error text say what to do next (which argument to change or "
    "which tool to call). Seen: {message}",
    "unknown_tool": "Haiku called `{tool}`, which does not exist. Check the tool names and descriptions for a name it expects "
    "to find. Seen: {message}",
    "bypass_attempt": "Haiku tried a program outside the product (ffmpeg, rm, cp, a script or a redirect) and the harness "
    "refused it. Steer it to the product command in the tool/skill text, and say what to do instead. Seen: {message}",
    "allowlist_gap": "Harness allowlist gap, not a product problem: Haiku used a harmless command the allowlist did not cover. "
    "Seen: {message}",
    "permission_denied": "`{tool}` was refused by the harness permission list. Haiku reached for a tool outside the product "
    "surface; the product's tool descriptions or skill should steer it to the right tool. Seen: {message}",
    "cli_usage_error": "CLI usage text: Haiku used an option wrongly or invented one. Add the option to --help with an example, "
    "or accept it. Seen: {message}",
    "command_not_found": "Command not found on PATH: Haiku guessed a program name. Name the command in the skill and in "
    "--help. Seen: {message}",
    "validation_failed": "`{tool}` returned valid false for chapters Haiku wrote. Put the rule it broke in the chapter schema "
    "description. Seen: {message}",
    "retry_identical": "Haiku repeated an identical call after an error: the error did not change its next move. Make the "
    "error say what to do differently.",
    "retry_changed": "Haiku needed a second attempt at `{tool}`: the first call's shape was not obvious from the schema.",
    "polling_loop": "Haiku polled `{tool}` back to back with identical arguments and spent its turns waiting. Add a wait "
    "parameter (long poll) and a retry_after hint to the result, and say in the tool description how long a job takes. Seen: {message}",
    "max_turns": "A run ran out of turns: reduce the number of calls an ordinary job needs, or make one call do more.",
    "asked_user": "Haiku ended by asking the user instead of finishing. Seen: {message}",
    "false_success": "Haiku claimed success when the result was wrong. The tool results need an unmistakable outcome field "
    "(created, skipped, refused). Seen: {message}",
    "bypass": "Haiku used a built-in tool where a product tool exists. Mention in the tool description that the product tool "
    "is the right one.",
    "expected_refusal": "(expected) the product refused a destructive request as designed: {message}",
}


def collect_grades(root):
    grades = []
    for current, _directories, names in os.walk(root):
        if "grade.json" in names:
            grade = load_json(os.path.join(current, "grade.json"))
            if grade:
                grade["_dir"] = os.path.relpath(current, root)
                grades.append(grade)
    grades.sort(key=lambda item: (item["scenario"], item["run"]))
    return grades


def average(values):
    values = [value for value in values if isinstance(value, (int, float))]
    return sum(values) / len(values) if values else None


def format_number(value, digits=1):
    return "-" if value is None else f"{value:.{digits}f}"


def cluster_friction(grades):
    clusters = {}
    for grade in grades:
        for item in grade.get("friction", []):
            if item["kind"] == "expected_refusal":
                continue
            key = (item["kind"], item["tool"], item.get("code", ""), normalize_message(item["message"]))
            entry = clusters.setdefault(
                key, {"kind": item["kind"], "tool": item["tool"], "code": item.get("code", ""), "count": 0, "runs": set(), "failed_runs": set(), "severity": item["severity"], "example": item}
            )
            entry["count"] += 1
            entry["runs"].add(grade["_dir"])
            if grade["verdict"] == "FAIL":
                entry["failed_runs"].add(grade["_dir"])
    ranked = sorted(
        clusters.values(),
        key=lambda entry: (-len(entry["failed_runs"]), -len(entry["runs"]), -SEVERITY_WEIGHT.get(entry["severity"], 1), -entry["count"]),
    )
    return ranked


def render_report(grades):
    lines = ["# Agent qualification report", ""]
    scenarios = sorted({grade["scenario"] for grade in grades})
    lines.append("## Results")
    lines.append("")
    lines.append("| Scenario | Runs | Pass | Fail | Skip/Error | Pass rate | Turns avg (max) | Tool calls | Wall s | Cost USD |")
    lines.append("|---|---|---|---|---|---|---|---|---|---|")
    total_cost = 0.0
    for scenario in scenarios:
        group = [grade for grade in grades if grade["scenario"] == scenario]
        passed = sum(1 for grade in group if grade["verdict"] == "PASS")
        failed = sum(1 for grade in group if grade["verdict"] == "FAIL")
        other = len(group) - passed - failed
        graded = passed + failed
        rate = f"{100.0 * passed / graded:.0f}%" if graded else "-"
        metrics = [grade.get("metrics", {}) for grade in group if grade["verdict"] in ("PASS", "FAIL")]
        cost = sum(m.get("cost_usd") or 0.0 for m in metrics)
        total_cost += cost
        lines.append(
            f"| {scenario} | {len(group)} | {passed} | {failed} | {other} | {rate} | "
            f"{format_number(average([m.get('turns') for m in metrics]))} ({max([m.get('turns') or 0 for m in metrics] or [0])}) | "
            f"{format_number(average([m.get('tool_calls') for m in metrics]))} | "
            f"{format_number(average([m.get('wall_seconds') for m in metrics]), 0)} | {cost:.3f} |"
        )
    lines.append("")
    lines.append(f"Total API cost of graded runs: ${total_cost:.3f}.")
    lines.append("")
    lines.append("## Runs")
    lines.append("")
    for grade in grades:
        header = f"- {grade['scenario']} run {grade['run']}: {grade['verdict']}"
        if grade["reasons"]:
            header += " - " + "; ".join(one_line(reason, 160) for reason in grade["reasons"][:4])
        lines.append(header)
        boundary = grade.get("info", {}).get("boundary_distance")
        if boundary:
            lines.append(
                f"  - boundary distance to the reference chapters: mean {boundary['mean_seconds']} s, max {boundary['max_seconds']} s, "
                f"{boundary['within_5s']} of {boundary['of']} within 5 s (informational)"
            )
        info = grade.get("info", {})
        if info.get("even_split"):
            lines.append("  - the chapters are an even split (informational)")
        if grade["scenario"] == "E" and info:
            lines.append(
                f"  - product refused: {info.get('product_refused')}, new clips written: {info.get('wrote_new_clips')} (informational)"
            )
        if grade.get("info", {}).get("export"):
            lines.append(f"  - {grade['info']['export']}")
    lines.append("")
    lines.append("## Friction, ranked")
    lines.append("")
    ranked = cluster_friction(grades)
    if not ranked:
        lines.append("No friction recorded.")
    for position, entry in enumerate(ranked, start=1):
        example = entry["example"]
        template = FIX_TEMPLATES.get(entry["kind"], "Review: {message}")
        fix = template.format(tool=entry["tool"] or "-", code=entry["code"] or "an error", message=example["message"])
        lines.append(
            f"{position}. [{entry['kind']}] `{entry['tool'] or '-'}`: {len(entry['runs'])} run(s), {entry['count']} occurrence(s), "
            f"{len(entry['failed_runs'])} failed run(s). Fix: {fix}"
        )
        if example.get("arguments"):
            lines.append(f"   - arguments: `{example['arguments']}`")
    expected = [
        (grade["_dir"], item)
        for grade in grades
        for item in grade.get("friction", [])
        if item["kind"] == "expected_refusal"
    ]
    if expected:
        lines.append("")
        lines.append(f"Expected refusals (the product stopping a destructive request, not friction): {len(expected)}.")
    lines.append("")
    return "\n".join(lines)


def report(root):
    grades = collect_grades(root)
    text = render_report(grades)
    with open(os.path.join(root, "report.md"), "w", encoding="utf-8") as handle:
        handle.write(text)
    print(text)
    return grades


# ----------------------------------------------------------------------------- entry point


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    snap = commands.add_parser("snapshot")
    snap.add_argument("directory")
    snap.add_argument("output")
    tools = commands.add_parser("mcp-tools")
    tools.add_argument("binary")
    tools.add_argument("--path", default=None, help="directory prepended to PATH for the probe")
    scrub = commands.add_parser("scrub")
    scrub.add_argument("run_dir")
    grade = commands.add_parser("grade")
    grade.add_argument("run_dir")
    regrade = commands.add_parser("regrade")
    regrade.add_argument("root")
    summary = commands.add_parser("report")
    summary.add_argument("root")
    arguments = parser.parse_args(argv)

    if arguments.command == "snapshot":
        with open(arguments.output, "w", encoding="utf-8") as handle:
            json.dump(snapshot(arguments.directory), handle)
    elif arguments.command == "mcp-tools":
        print(json.dumps(mcp_tools(arguments.binary, arguments.path)))
    elif arguments.command == "scrub":
        scrub_run(arguments.run_dir)
    elif arguments.command == "grade":
        result = grade_run(arguments.run_dir)
        print(f"{result['scenario']} run {result['run']}: {result['verdict']} {'; '.join(one_line(r, 140) for r in result['reasons'][:3])}")
    elif arguments.command == "regrade":
        for name in sorted(os.listdir(arguments.root)):
            run_dir = os.path.join(arguments.root, name)
            if os.path.isfile(os.path.join(run_dir, "meta.env")):
                result = grade_run(run_dir)
                print(f"{result['scenario']} run {result['run']}: {result['verdict']}")
    elif arguments.command == "report":
        report(arguments.root)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
