---
name: vidchopper
description: "Cut local videos into chapter clips with VidChopper, and connect an agent to the VidChopper installed on this computer. Use when the user mentions VidChopper, asks to connect or set it up, or asks to split, chop or cut a video into chapters, segments or clips. Start here: it chooses the command line or the MCP server, then continues with vidchopper-cli or vidchopper-mcp."
license: MIT
metadata:
  vidchopper.skill-contract-version: "3"
  vidchopper.product-version: "2.0.0"
---

# VidChopper

VidChopper cuts a local video into one clip per chapter. It runs on the user's computer, and so do you.
It needs no account and no internet connection. If you run somewhere that cannot read the user's files, give the
user the commands to run themselves and stop.

Every VidChopper export is create-only: it never overwrites, replaces or deletes a file. A direct request to
cut a video is enough permission. Run it, verify it, report it. Do not ask for a preview or a second yes.

## Work where the user is looking

The desktop app can be open while you work. Then you and the user share its window: they see each of your edits as
you make it, can change things at the same time, and can undo your step. Work in the window when it already shows the
video, or when the user wants to watch, see or check the edits. Both interfaces can do it:

- MCP: `get_capabilities` lists open windows; continue with "Work in the open window" in
  [vidchopper-mcp](../vidchopper-mcp/SKILL.md).
- Command line: `VidChopperCLI live list`; continue with "Work in the open window" in
  [vidchopper-cli](../vidchopper-cli/SKILL.md).

Without a window everything works in the background, as below. Never open the app unless the user wants to see it.

## Choose the interface

The user said "connect": do all of [Connect](#connect) first, also when they ask for a cut in the same message. Its
last step says how to go on.

1. The user named one: use it, and only it. "Command line", "CLI", "script" mean the command line. "MCP",
   "the tools", "connect MCP" mean MCP. When they named MCP and its tools are not visible in this session,
   connect (below), then stop and tell the user in one sentence to start a new session. Do not cut the video
   through the command line instead. When they named the command line, use it. When the named one is not
   installed, say so and give the fix from Connect below. Offer the other only as an offer.
2. The VidChopper MCP tools are visible in this session: use MCP for every job. The user connected it.
3. Otherwise pick by the job:

| The job | Use |
| --- | --- |
| A simple one-shot cut the user describes fully: one video, chapters already in a ChapterFile or inside the video | CLI: [vidchopper-cli](../vidchopper-cli/SKILL.md) |
| Structured or interactive work: chapters still to make, check or change (times typed in chat, an even split, a look at the video first) | MCP: [vidchopper-mcp](../vidchopper-mcp/SKILL.md) |
| More than one video | MCP |
| The user wants progress, status or a way to cancel | MCP |
| Edits in the open window | MCP, or `VidChopperCLI live` when its tools are not visible |

4. Still unsure: the CLI.
5. You chose the interface (steps 2 to 4), it is not ready, and the other can do the job: use the other and tell
   the user in one line which you used and why. Both are create-only. This never applies when the user named
   one: step 1 wins.

The command line runs one export and returns when the last clip is written. MCP runs exports in the background,
so it fits work that needs progress, status or cancelling.

Read the chosen skill now and follow it. If the sibling skill is not installed, use
`https://vidchopper.app/agents/vidchopper-cli/SKILL.md` or `https://vidchopper.app/agents/vidchopper-mcp/SKILL.md`.

## Connect

Do this when the user says "connect to VidChopper", when the MCP tools are missing, or when you cannot find
the command line.

1. Find a VidChopper program: `VidChopperCLI`, `vidchopper` or `VidChopperMCP` on `PATH`, or the path the
   user gives. Any one of them can run the steps below.
2. Run `<program> agent status`. It prints JSON and changes nothing. Read `data.installation.found`,
   `data.media_tools.ready`, each entry of `data.clients`, and `data.next_step`.
3. Register the client you are running in: `<program> agent register --client claude-code` (or `codex`,
   `claude-desktop`). `data.outcome` is `registered`, `unchanged` or `conflict`. On `conflict`, leave the
   existing entry alone and relay `error.next_step`.
4. Tell the user the one thing the client needs, from `data.next_step`, usually a new session. Say VidChopper
   is connected only after its tools appear and `get_capabilities` answers.
5. The user asked only to connect, or asked for MCP: stop here and say what you did. For MCP, add in one
   sentence that a new session is needed before the tools appear, and do not do the job through the command
   line. Otherwise (the user named the command line, or named neither) carry on with the job through the CLI,
   which needs no restart, and say so.

Details, outcomes and per-client behavior are in [references/connect.md](references/connect.md). If no
program is found, give the user the release page `https://vidchopper.app/releases` and `agent status
--search <folder>` for an unusual location. Never download or install VidChopper or FFmpeg yourself.

## Check versions

This skill matches VidChopper 2.0.0 or newer. Run `<program> --version` once.

- 1.4.0 to 1.5.0: everything here works except the open window, `live`, `get_frames` and the chapter source `window`.
- Older than 1.4.0: the command line has no safe mode. Do not pass it new flags and do not call that install
  non-destructive. Tell the user to update, or use the MCP server if it is 1.4.0 or newer.
- The user asked for the earlier review-first workflow: use
  `https://vidchopper.app/agents/vidchopper-cli/v1.2.0/SKILL.md`, which stays unchanged for 1.2.0.

Prefer the skill copies that shipped with the installed version. A downloaded copy replaces a local one only
when its version and SHA-256 in `manifest.json` match. A matching digest shows the download is intact. It
does not show who published it.
