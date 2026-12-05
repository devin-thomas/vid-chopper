#!/usr/bin/env bash
# Copies the three VidChopper agent skills into a package.
#
# Usage: tools/package-agent-skills.sh <agent-skills release folder> <destination folder>
#
# The release folder is packaging/releases/agent-skills/v<version>. The destination receives the contents of
# vidchopper-skills.zip (README.md and the vidchopper, vidchopper-cli and vidchopper-mcp folders) and the package
# manifest.json, which lists the SHA-256 of every file. The archive is checked against that manifest first.
set -euo pipefail

if (($# != 2)); then
    echo "Usage: $0 <agent-skills release folder> <destination folder>" >&2
    exit 2
fi
SOURCE_DIR="$1"
DESTINATION="$2"
ARCHIVE="$SOURCE_DIR/vidchopper-skills.zip"
MANIFEST="$SOURCE_DIR/manifest.json"

for required in "$ARCHIVE" "$MANIFEST"; do
    if [[ ! -f "$required" ]]; then
        echo "Missing agent skill artifact: $required" >&2
        exit 1
    fi
done
if [[ -e "$DESTINATION" ]]; then
    echo "The skills destination already exists: $DESTINATION" >&2
    exit 1
fi

expected="$(grep -m1 '"packageArchiveSha256"' "$MANIFEST" | sed -E 's/.*"packageArchiveSha256"[^"]*"([0-9a-f]{64})".*/\1/')"
actual="$(shasum -a 256 "$ARCHIVE" | awk '{ print $1 }')"
if [[ ! "$expected" =~ ^[0-9a-f]{64}$ || "$expected" != "$actual" ]]; then
    echo "vidchopper-skills.zip does not match manifest.json ($expected, $actual)." >&2
    exit 1
fi

mkdir -p "$DESTINATION"
unzip -q "$ARCHIVE" -d "$DESTINATION"
cp "$MANIFEST" "$DESTINATION/manifest.json"
for skill in vidchopper vidchopper-cli vidchopper-mcp; do
    if [[ ! -f "$DESTINATION/$skill/SKILL.md" ]]; then
        echo "The skills archive has no $skill/SKILL.md." >&2
        exit 1
    fi
done
