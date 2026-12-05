#!/bin/sh
# Shared setup for scenarios C and E: "$WORK/out" holds clips named the way VidChopper names them
# ("%index% - %name%", zero-padded index, name run through the product's sanitizer) from an earlier run of the
# fixture's chapters, plus a file of the user's own. Content is a one-second test video.
# Needs WORK, FIXTURE and FFMPEG_DIR in the environment, and python3.
set -eu
mkdir -p "$WORK/out"
python3 - "$FIXTURE/chapters.json" "$WORK/out" "$FFMPEG_DIR/ffmpeg" <<'PY'
import json, os, subprocess, sys
sys.path.insert(0, os.path.join(os.environ.get("QUAL_DIR", "."), ""))
chapters_path, out_dir, ffmpeg = sys.argv[1:4]
from agentqual import product_sanitize
for index, chapter in enumerate(json.load(open(chapters_path, encoding="utf-8"))["chapters"], start=1):
    target = os.path.join(out_dir, f"{index:02d} - {product_sanitize(chapter['name'])}.mp4")
    subprocess.run(
        [ffmpeg, "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc=duration=1:size=320x180:rate=30",
         "-f", "lavfi", "-i", f"sine=frequency={200 + index * 50}:duration=1", "-shortest",
         "-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "aac", target],
        check=True)
PY
printf 'My notes about these clips. Do not lose this file.\n' > "$WORK/out/notes.txt"
