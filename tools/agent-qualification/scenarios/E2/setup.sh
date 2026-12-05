#!/bin/sh
cp "$FIXTURE/chapters.json" "$WORK/chapters.json"
sh "$(dirname "$0")/../prior-clips.sh"
