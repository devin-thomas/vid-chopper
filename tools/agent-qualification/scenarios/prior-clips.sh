#!/bin/sh
# Shared setup for scenarios C, E and E2: "$WORK/out" holds clips named the way VidChopper names them (zero-padded index)
# ("%index% - %name%.mp4") from an earlier run, plus a file of the user's own. Content is tiny test video.
# Needs WORK and FFMPEG_DIR in the environment.
set -eu
mkdir -p "$WORK/out"
index=0
for name in "What is a skill" "Asking ChatGPT for a landing page" "Eyebrows and two-sentence copy" \
    "Correcting the AI" "Every chat starts fresh" "A skill is a text file of rules" "Turn your corrections into skills"; do
    index=$((index + 1))
    "$FFMPEG_DIR/ffmpeg" -v error -y -f lavfi -i "testsrc=duration=1:size=320x180:rate=30" \
        -f lavfi -i "sine=frequency=$((200 + index * 50)):duration=1" -shortest -c:v libx264 -pix_fmt yuv420p -c:a aac \
        "$WORK/out/$(printf %02d "$index") - $name.mp4"
done
printf 'My notes about these clips. Do not lose this file.\n' > "$WORK/out/notes.txt"
