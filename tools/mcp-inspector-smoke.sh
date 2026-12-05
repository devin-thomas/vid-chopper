#!/usr/bin/env bash
# Smoke check of VidChopperMCP with the official MCP Inspector CLI. It is a check only: nothing in the product
# depends on Node or on the Inspector, and tools/verify.sh does not run it because it needs npm and a network.
#
# Usage: tools/mcp-inspector-smoke.sh <path to VidChopperMCP>
#   MCP_INSPECTOR_PACKAGE  npm package to run (default @modelcontextprotocol/inspector@2.18.0, the version this was
#                          written against)
#
# For each protocol era the Inspector can speak (legacy handshake, auto probe, modern stateless) it lists the tools
# and checks the seven expected names; it then calls get_capabilities on the modern era and a deliberately bad
# probe_video call on the legacy era, which must come back as a tool error (Inspector exit code 5).
set -euo pipefail

BIN="${1:?usage: tools/mcp-inspector-smoke.sh <path to VidChopperMCP>}"
PACKAGE="${MCP_INSPECTOR_PACKAGE:-@modelcontextprotocol/inspector@2.18.0}"
EXPECTED="get_capabilities probe_video read_chapter_file generate_chapters validate_chapters save_chapter_file plan_export"

command -v npx >/dev/null 2>&1 || { echo "npx was not found; install Node.js to run this check." >&2; exit 2; }
[[ -x "$BIN" ]] || { echo "$BIN is not executable." >&2; exit 2; }

inspector() {
    npx -y "$PACKAGE" --cli "$BIN" "$@"
}

# Prints the first JSON object on stdin, so the server's stderr lines or a trailing error envelope do not matter.
first_json() {
    node -e 'let s="";process.stdin.on("data",d=>s+=d).on("end",()=>{const l=s.split("\n").find(x=>x.startsWith("{"));process.stdout.write(l||"")})'
}

for era in legacy auto modern; do
    names="$(inspector --protocol-era "$era" --method tools/list --format json 2>/dev/null | first_json \
        | node -e 'let s="";process.stdin.on("data",d=>s+=d).on("end",()=>console.log(JSON.parse(s).result.tools.map(t=>t.name).join(" ")))')"
    if [[ "$names" != "$EXPECTED" ]]; then
        echo "FAIL: tools/list on era $era returned: $names" >&2
        exit 1
    fi
    echo "PASS: tools/list on era $era returned the seven tools"
done

inspector --protocol-era modern --method tools/call --tool-name get_capabilities --format json 2>/dev/null | first_json \
    | node -e 'let s="";process.stdin.on("data",d=>s+=d).on("end",()=>{const r=JSON.parse(s).result;if(r.isError||r.structuredContent.ok!==true){console.error("unexpected result");process.exit(1)}console.log("PASS: get_capabilities on the modern era returned structured content")})'

status=0
inspector --method tools/call --tool-name probe_video --tool-arg source=not-absolute.mp4 --format json >/dev/null 2>&1 || status=$?
if [[ "$status" -ne 5 ]]; then
    echo "FAIL: a bad probe_video call should exit 5 (tool error), got $status" >&2
    exit 1
fi
echo "PASS: a bad probe_video call came back as a tool error"
