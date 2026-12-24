#!/usr/bin/env python3
"""Kills the MCP server or the window at random moments while an agent edits, and checks what the others notice.

  kills.py --window BIN --mcp BIN --video FILE [--rounds N] [--seed S]

After the server is killed, the window has to answer a new server within a second, with whole chapters that cover the
video. After the window is killed, the call that was waiting for it has to end with an error within a second, and so does
the next one. Exit code 0 means every round did.
"""

import argparse
import json
import os
import queue
import random
import subprocess
import sys
import tempfile
import threading
import time


class Server:
    def __init__(self, path):
        self.process = subprocess.Popen([path], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.DEVNULL, text=True, encoding="utf-8")
        self.lines = queue.Queue()
        threading.Thread(target=self.read, daemon=True).start()
        self.number = 0
        self.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                    "clientInfo": {"name": "kill-check", "version": "1"}})
        self.send({"jsonrpc": "2.0", "method": "notifications/initialized"})

    def read(self):
        for line in self.process.stdout:
            self.lines.put(json.loads(line))
        self.lines.put(None)

    def send(self, message):
        self.process.stdin.write(json.dumps(message) + "\n")
        self.process.stdin.flush()

    def request(self, method, params, timeout=40):
        """The reply, or None when the server is gone."""
        self.number += 1
        try:
            self.send({"jsonrpc": "2.0", "id": self.number, "method": method, "params": params})
            while True:
                message = self.lines.get(timeout=timeout)
                if message is None or message.get("id") == self.number:
                    return message
        except (OSError, ValueError):
            return None

    def call(self, name, **arguments):
        reply = self.request("tools/call", {"name": name, "arguments": arguments})
        return None if reply is None else json.loads(reply["result"]["content"][0]["text"])

    def end(self):
        self.process.kill()
        self.process.wait()


def open_window(options, folder):
    with open(os.path.join(folder, "window.log"), "w+", encoding="utf-8") as log:
        window = subprocess.Popen([options.window, "--host", options.video, "--seconds", "600", "--result",
                                   os.path.join(folder, "result.json")], stdout=subprocess.PIPE, stderr=log, text=True,
                                  env={**os.environ, "QT_QPA_PLATFORM": "offscreen"})
        line = window.stdout.readline()
        if not line.startswith("ready"):
            log.seek(0)
            raise SystemExit(f"the window did not open: {line!r}, exit code {window.poll()}, {log.read()[-500:]}")
    return window


def milliseconds(clock):
    total = 0
    for part in clock.split(":"):
        total = total * 60 + float(part)
    return round(total * 1000)


def edit_until_the_end(server, target, random_source, log):
    """Edits until a call fails for another reason than a conflict. Appends (when, answer) for every call."""
    state = server.call("get_window", window=target)
    log.append((time.monotonic(), state))
    while state is not None and state.get("ok"):
        chapters, revision = state["data"]["chapters"], state["data"]["revision"]
        chapter = random_source.choice(chapters)
        answer = server.call("edit_chapters", window=target, base_revision=revision, operations=[
            {"op": "rename", "id": chapter["id"], "name": f"Name {random_source.randrange(1000)}"}])
        log.append((time.monotonic(), answer))
        if answer is None or not (answer.get("ok") or answer["error"]["code"] == "EDIT_CONFLICT"):
            return
        state = server.call("get_window", window=target)
        log.append((time.monotonic(), state))


def main():
    parser = argparse.ArgumentParser()
    for name in ("window", "mcp", "video"):
        parser.add_argument("--" + name, required=True)
    parser.add_argument("--rounds", type=int, default=30)
    parser.add_argument("--seed", type=int, default=1)
    options = parser.parse_args()
    options.window, options.mcp, options.video = map(os.path.abspath, (options.window, options.mcp, options.video))
    random_source = random.Random(options.seed)
    problems, slowest_error, slowest_answer, slowest_end, edits = [], 0.0, 0.0, 0.0, 0

    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        # The server is killed: one window lives through every round.
        window = open_window(options, folder)
        target = str(window.pid)
        for number in range(options.rounds):
            server, log = Server(options.mcp), []
            agent = threading.Thread(target=edit_until_the_end, args=(server, target, random_source, log))
            agent.start()
            time.sleep(random_source.uniform(0.0, 0.6))
            server.end()
            agent.join()
            edits += sum(1 for _, answer in log if answer and "shown" in answer.get("data", {}))
            after = Server(options.mcp)
            begin = time.monotonic()
            state = after.call("get_window", window=target)
            took = time.monotonic() - begin
            slowest_answer = max(slowest_answer, took)
            after.end()
            if state is None or not state.get("ok") or took > 1.0:
                problems.append(f"server round {number}: the window answered {state} after {took:.2f} s")
                continue
            data = state["data"]
            times = [(milliseconds(chapter["start"]), milliseconds(chapter["end"])) for chapter in data["chapters"]]
            whole = times[0][0] == 0 and times[-1][1] == milliseconds(data["duration"]) and all(
                before[1] == next_one[0] for before, next_one in zip(times, times[1:]))
            if not whole:
                problems.append(f"server round {number}: the chapters have a hole: {times}")
        if window.poll() is not None:
            problems.append("the window ended")
        window.kill()
        window.wait()

        # The window is killed: a new one for every round.
        for number in range(options.rounds):
            window = open_window(options, folder)
            target = str(window.pid)
            server, log = Server(options.mcp), []
            agent = threading.Thread(target=edit_until_the_end, args=(server, target, random_source, log))
            agent.start()
            time.sleep(random_source.uniform(0.0, 0.6))
            killed = time.monotonic()
            window.kill()
            window.wait()
            # A busy system can take a while to end a process. The agent can only know once it is gone.
            gone = time.monotonic()
            slowest_end = max(slowest_end, gone - killed)
            agent.join(timeout=30)
            edits += sum(1 for _, answer in log if answer and "shown" in answer.get("data", {}))
            begin = time.monotonic()
            again = server.call("get_window", window=target)
            took = time.monotonic() - begin
            server.end()
            when, last = log[-1]
            slowest_error = max(slowest_error, when - gone, took)
            if agent.is_alive() or last is None or last.get("ok") or when - gone > 1.0:
                problems.append(f"window round {number}: the call ended {when - gone:.2f} s later with {last}")
            if again is None or again.get("ok") or took > 1.0:
                problems.append(f"window round {number}: the next call took {took:.2f} s and gave {again}")

    for problem in problems:
        print(problem[:600])
    print(f"{2 * options.rounds} kills during {edits} edits, {len(problems)} problems; the window answered a new server "
          f"within {slowest_answer * 1000:.0f} ms, and an agent knew that the window was gone within "
          f"{slowest_error * 1000:.0f} ms. Ending a killed window took the system up to {slowest_end * 1000:.0f} ms")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
