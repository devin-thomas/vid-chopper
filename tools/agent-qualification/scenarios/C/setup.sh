#!/bin/sh
# An earlier run left clips (and a note of the user's) in out/. They must survive.
cp "$FIXTURE/chapters.json" "$WORK/chapters.json"
sh "$(dirname "$0")/../prior-clips.sh"
