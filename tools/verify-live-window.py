#!/usr/bin/env python3
"""Checks live editing with the programs of an installed package, on a desktop where the app can open.

  verify-live-window.py --cli PATH --folder FOLDER

The command line starts the installed app with a generated video, changes a chapter in the window, looks at a cut, undoes the
change and exports in the window. The app is closed at the end. FOLDER receives the video, the frames and the clips, and
must be new.
"""

import argparse
import json
import os
import signal
import subprocess
import sys


def main():
    parser = argparse.ArgumentParser()
    for name in ("cli", "folder"):
        parser.add_argument("--" + name, required=True)
    options = parser.parse_args()
    os.makedirs(options.folder)
    video = os.path.join(options.folder, "Übung live.mp4")
    subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=size=640x360:rate=30", "-t", "12",
                    "-pix_fmt", "yuv420p", video], check=True)
    pid = 0

    def live(*arguments):
        done = subprocess.run([options.cli, "live", *arguments], capture_output=True, timeout=120, check=False)
        try:
            answer = json.loads(done.stdout.decode("utf-8"))
        except ValueError:
            raise SystemExit(f"FAILED: live {arguments[0]} printed no JSON: {done.stdout[-400:]} {done.stderr[-400:]}")
        if not answer["ok"] or done.returncode != 0:
            raise SystemExit(f"FAILED: live {arguments[0]}: {json.dumps(answer)[:800]}")
        return answer["data"]

    def expect(condition, what):
        if not condition:
            raise SystemExit("FAILED: " + what)

    try:
        opened = live("open", video)
        state = live("show")
        pid = int(state["window"])
        expect(os.path.samefile(state["source"], video), "the window shows the video")
        first = state["chapters"][0]
        change = [{"op": "rename", "id": first["id"], "name": "Opening scene"}]
        edited = live("edit", "--base-revision", state["revision"], "--label", "Name the opening", "--operations",
                      json.dumps(change))
        expect(edited["shown"], "the change is on the screen before the reply")
        expect(live("show")["chapters"][0]["name"] == "Opening scene", "the window has the change")
        live("frames", "--cut", f"{state['chapters'][1]['id']}:start", "--save-to", options.folder)
        expect(sum(name.endswith(".jpg") for name in os.listdir(options.folder)) == 2, "the frames beside a cut are saved")
        live("undo")
        expect(live("show")["chapters"] == state["chapters"], "undo gives the earlier chapters back")
        clips = os.path.join(options.folder, "clips")
        export = live("export", "--output-directory", clips, "--preset", "ultrafast", "--wait", "90")["export"]
        expect(export["state"] == "succeeded", f"the window exports: {json.dumps(export)[:600]}")
        made = [name for name in os.listdir(clips) if name.endswith(".mp4")]
        expect(len(made) == len(state["chapters"]), "every chapter is a clip")
        print(f"Live editing passed in the installed app {state['app_version']}: painted {edited['shown_after_ms']} ms "
              f"after the edit, {len(made)} clips. Started the app: {opened.get('started_app')}")
    finally:
        if pid:
            os.kill(pid, signal.SIGTERM)


if __name__ == "__main__":
    sys.exit(main())
