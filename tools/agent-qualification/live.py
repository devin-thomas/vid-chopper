#!/usr/bin/env python3
"""A real agent and a scripted person in one VidChopper window.

The window is the shipped one, hosted by vidchopper_test_live_window --host. The person types a chapter name before the
agent's first edit and moves two cuts after it. The agent is `claude -p` with Haiku, which gets a plain request and the
VidChopper MCP server, and nothing that explains live editing beyond what the server itself says.

  live.py --window BIN --mcp BIN --video FILE --transcript FILE --out DIR [--record] [--repeat N] < key

With --screen X,Y,W,H the window opens at that place on the real screen, and the agent's steps are printed as they
happen, so a screen recorder can film both.

The Anthropic API key comes from ANTHROPIC_API_KEY or standard input, and is passed on in the environment only. Exit
code 0 means every run met
every check.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import threading
import time

MODEL = "claude-haiku-5-5"
PROMPT = """The video {video} is open in my VidChopper window and I'm looking at it. Please work in that window: read \
the transcript at {transcript}, then give the video between 5 and 8 chapters with short names, cut where the topics \
change. I may change something myself while you work, and what I change should stay as I made it. When the chapters are \
right, export them to {out}."""


def events_of(path):
    calls, results = [], {}
    with open(path, encoding="utf-8") as stream:
        for line in stream:
            try:
                event = json.loads(line)
            except ValueError:
                continue
            for block in (event.get("message") or {}).get("content") or []:
                if not isinstance(block, dict):
                    continue
                if block.get("type") == "tool_use":
                    calls.append(block)
                elif block.get("type") == "tool_result":
                    content = block.get("content")
                    text = content if isinstance(content, str) else "".join(
                        part.get("text", "") for part in content or [] if isinstance(part, dict))
                    try:
                        results[block["tool_use_id"]] = json.loads(text)
                    except ValueError:
                        results[block["tool_use_id"]] = {"raw": text[:300]}
            if event.get("type") == "result":
                results["final"] = event
    return calls, results


def print_steps(line):
    try:
        blocks = (json.loads(line).get("message") or {}).get("content") or []
    except (ValueError, AttributeError):
        return
    for block in blocks:
        if isinstance(block, dict) and block.get("type") == "text":
            print("\n" + block["text"].strip(), flush=True)
        elif isinstance(block, dict) and block.get("type") == "tool_use":
            given = json.dumps(block["input"], ensure_ascii=False)
            print(f"  > {block['name'].removeprefix('mcp__vidchopper__')} {given[:150]}", flush=True)


def clean_environment(home):
    """What a program needs to start, and nothing of the session that runs this."""
    environment = {"PATH": os.environ["PATH"], "HOME": home, "LANG": "en_US.UTF-8"}
    if os.name == "nt":
        environment |= {name: os.environ[name] for name in ("SYSTEMROOT", "COMSPEC", "TEMP", "TMP", "PATHEXT")}
        environment |= {"USERPROFILE": home, "APPDATA": home, "LOCALAPPDATA": home}
    return environment


def run(options, number, key):
    folder = os.path.join(options.out, f"run-{number}")
    shutil.rmtree(folder, ignore_errors=True)
    os.makedirs(os.path.join(folder, "frames"))
    home = os.path.join(folder, "home")
    os.makedirs(home)
    clips = os.path.join(folder, "clips")
    video = os.path.join(folder, os.path.basename(options.video))
    shutil.copyfile(options.video, video)
    transcript = os.path.join(folder, "transcript.txt")
    shutil.copyfile(options.transcript, transcript)
    environment = clean_environment(home)

    window_command = [options.window, "--host", video, "--result", os.path.join(folder, "result.json"),
                      "--seconds", str(options.seconds)]
    if options.record:
        window_command += ["--frames", os.path.join(folder, "frames")]
    if options.screen:
        window_command += ["--geometry", options.screen]
    window = subprocess.Popen(window_command, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
                              env=environment if options.screen else {**environment, "QT_QPA_PLATFORM": "offscreen"})
    if not window.stdout.readline().startswith("ready"):
        raise SystemExit("the window did not open")

    config = os.path.join(folder, "mcp.json")
    with open(config, "w", encoding="utf-8") as stream:
        json.dump({"mcpServers": {"vidchopper": {"command": options.mcp, "args": []}}}, stream)
    prompt = PROMPT.format(video=video, transcript=transcript, out=clips)
    started = time.time()
    if options.screen:
        print(f"$ claude -p --model {MODEL}\n\n{prompt}", flush=True)
    with open(os.path.join(folder, "stream.jsonl"), "w", encoding="utf-8") as stream:
        agent = subprocess.Popen(
            ["claude", "-p", prompt, "--model", MODEL, "--effort", "medium", "--bare", "--output-format", "stream-json",
             "--verbose", "--max-turns", "60", "--mcp-config", config, "--strict-mcp-config",
             "--allowedTools", "mcp__vidchopper,Read"],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, cwd=folder, text=True,
            encoding="utf-8", env={**environment, "ANTHROPIC_API_KEY": key})
        stop = threading.Timer(options.seconds, agent.kill)
        stop.start()
        for line in agent.stdout:
            stream.write(line)
            if options.screen:
                print_steps(line)
        agent.wait()
        stop.cancel()
    seconds = time.time() - started
    window.wait(timeout=options.seconds)
    shutil.rmtree(home, ignore_errors=True)

    with open(os.path.join(folder, "result.json"), encoding="utf-8") as stream:
        seen = json.load(stream)
    calls, results = events_of(os.path.join(folder, "stream.jsonl"))
    names = [call["name"].removeprefix("mcp__vidchopper__") for call in calls]
    codes = [answer["error"]["code"] for answer in results.values()
             if isinstance(answer, dict) and isinstance(answer.get("error"), dict) and "code" in answer["error"]]
    edits = [results.get(call["id"], {}) for call, name in zip(calls, names) if name == "edit_chapters"]
    made = [edit["data"] for edit in edits if edit.get("ok")]
    files = sorted(name for name in os.listdir(clips) if name.endswith(".mp4")) if os.path.isdir(clips) else []
    checks = {
        "the agent edited the open window": seen["agent_edits"] > 0,
        "the person's chapter name stayed": any(chapter["name"] == seen["own_name"] for chapter in seen["chapters"]),
        "the person's cuts stayed": len(seen["own_cuts"]) == 2
        and set(seen["own_cuts"]) <= {chapter["start"] for chapter in seen["chapters"]},
        "between 5 and 8 chapters": 5 <= len(seen["chapters"]) <= 8,
        "every edit was on the screen before its reply": bool(made) and all(edit.get("shown") for edit in made),
        "the export ran in the window": seen["exported"],
        "one clip for each chapter": len(files) == len(seen["chapters"]),
        "the agent ended normally": agent.returncode == 0,
    }
    final = results.get("final", {})
    report = {
        "passed": all(checks.values()), "checks": checks, "seconds": round(seconds, 1),
        "turns": final.get("num_turns"), "cost_usd": final.get("total_cost_usd"),
        "tools": {name: names.count(name) for name in sorted(set(names))}, "errors": codes,
        "slowest_paint_ms": max((edit.get("shown_after_ms", 0) for edit in made), default=None),
        "chapters": [f"{chapter['start']} {chapter['name']}" for chapter in seen["chapters"]],
        "events": seen["events"], "said": (final.get("result") or "")[-900:],
    }
    with open(os.path.join(folder, "report.json"), "w", encoding="utf-8") as stream:
        json.dump(report, stream, indent=2, ensure_ascii=False)
    os.remove(video)
    if options.record:
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-framerate", "10", "-i",
                        os.path.join(folder, "frames", "%06d.jpg"), "-vf", "scale=trunc(iw/2)*2:trunc(ih/2)*2,fps=60",
                        "-c:v", "libx264", "-crf", "20", "-pix_fmt", "yuv420p", "-movflags", "+faststart",
                        os.path.join(folder, "session.mp4")], check=True)
    shutil.rmtree(os.path.join(folder, "frames"))
    return report


def main():
    parser = argparse.ArgumentParser()
    for name in ("window", "mcp", "video", "transcript", "out"):
        parser.add_argument("--" + name, required=True)
    parser.add_argument("--seconds", type=int, default=420)
    parser.add_argument("--repeat", type=int, default=1)
    parser.add_argument("--record", action="store_true")
    parser.add_argument("--screen")
    options = parser.parse_args()
    for name in ("window", "mcp", "video", "transcript", "out"):
        setattr(options, name, os.path.abspath(getattr(options, name)))
    key = os.environ.pop("ANTHROPIC_API_KEY", "") or sys.stdin.readline().strip()
    if not key:
        raise SystemExit("no API key")
    passed = 0
    for number in range(1, options.repeat + 1):
        report = run(options, number, key)
        passed += report["passed"]
        print(json.dumps(report, indent=1, ensure_ascii=False), flush=True)
    print(f"{passed} of {options.repeat} runs met every check")
    return 0 if passed == options.repeat else 1


if __name__ == "__main__":
    sys.exit(main())
