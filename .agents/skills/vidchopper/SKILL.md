---
name: vidchopper
description: Cut local videos into chapter clips with VidChopper, and connect an agent to the VidChopper installed on this computer. Use when the user mentions VidChopper, asks to connect or set it up, or asks to split, chop or cut a video into chapters, segments or clips. Start here: it chooses the command line or the MCP server, then continues with vidchopper-cli or vidchopper-mcp.
license: MIT
metadata:
  vidchopper.skill-contract-version: "2"
  vidchopper.product-version: "1.4.0"
---

# VidChopper

VidChopper cuts a local video into one clip per chapter. It runs on the user's computer, and so do you.
Keep the video, ChapterFile, paths and clips there. If you run somewhere that cannot read the user's files,
give the user the commands to run themselves and stop.

Every VidChopper export is create-only: it never overwrites, replaces or deletes a file. A direct request to
cut a video is enough permission. Run it, verify it, report it. Do not ask for a preview or a second yes.

## Choose the interface

1. The user named one: use it. "Command line", "CLI", "script" mean the command line. "MCP", "the tools",
   "connect MCP" mean MCP. When the named one is unavailable, say so and give the fix from Connect below.
   Offer the other only as an offer.
2. Otherwise pick by the job:

| The job | Use |
| --- | --- |
| One quick cut: one video, chapters already in a ChapterFile or inside the video, clips adding up to about two minutes of video or less | CLI: [vidchopper-cli](../vidchopper-cli/SKILL.md) |
| Chapters still to make, check or change: times typed in chat, an even split, a look at the video first | MCP: [vidchopper-mcp](../vidchopper-mcp/SKILL.md) |
| More than one video, or clips adding up to more than about two minutes of video | MCP |
| The user wants progress, status or a way to cancel | MCP |

3. Still unsure: MCP when its tools are already visible in this session, otherwise the CLI.
4. The chosen interface is not ready and the other can do the job: use the other and tell the user in one
   line which you used and why. Both are create-only. Step 1 overrides this.

The reason for two minutes: a CLI run holds your shell until the last clip is written, and agent shells often
stop a command after about two minutes. MCP exports run in the background.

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
5. The user asked only to connect: stop here and say what you did. Otherwise carry on with the job through
   the CLI (it needs no restart) and say so, unless the user asked for MCP.

Details, outcomes and per-client behavior are in [references/connect.md](references/connect.md). If no
program is found, give the user the release page `https://vidchopper.app/releases` and `agent status
--search <folder>` for an unusual location. Never download or install VidChopper or FFmpeg yourself.

## Check versions

This skill matches VidChopper 1.4.0 or newer. Run `<program> --version` once.

- Older than 1.4.0: the command line has no safe mode. Do not pass it new flags and do not call that install
  non-destructive. Tell the user to update, or use the MCP server if it is 1.4.0 or newer.
- The user asked for the earlier review-first workflow: use
  `https://vidchopper.app/agents/vidchopper-cli/v1.2.0/SKILL.md`, which stays unchanged for 1.2.0.

Prefer the skill copies that shipped with the installed version. A downloaded copy replaces a local one only
when its version and SHA-256 in `manifest.json` match. A matching digest shows the download is intact. It
does not show who published it.
