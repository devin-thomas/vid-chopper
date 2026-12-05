---
name: vidchopper-mcp
description: Cut local videos into chapter clips through the VidChopper MCP server tools. Use when the vidchopper tools are available and the job needs probing, inline chapters, an even split, several videos, a long export that runs in the background, progress, cancelling, or checking finished clips. Also use when the user asks for MCP or the VidChopper tools.
license: MIT
metadata:
  vidchopper.skill-contract-version: "2"
  vidchopper.mcp-version: "1.4.0"
  vidchopper.tool-contract-version: "1"
  vidchopper.chapterfile-schema-version: "1"
  vidchopper.export-manifest-schema-version: "1"
---

# VidChopper MCP

Keep the video, ChapterFile, paths and clips on the user's computer. The server runs there and sends nothing out.

The server is create-only. It never overwrites, replaces or deletes a file, and no tool can. A request to cut
a video is the permission to export it: start the export and report the result. Do not ask for a preview or a
second yes.

## Before the first call

The tools come from the MCP server `vidchopper`. In Claude Code they are named `mcp__vidchopper__<tool>`. When
you cannot see them, connect first: read the Connect section of the `vidchopper` skill, or
`../vidchopper/references/connect.md` when that skill is installed. Registering needs a new session, so tell the
user and stop. Do not call the CLI in place of tools the user asked for.

Call `get_capabilities` once. Continue only when ffmpeg and ffprobe are ready; otherwise report which is missing.

## Cut a video

1. Get the chapters. Use the first that fits:
   - A ChapterFile the user has: `{"kind":"file","path":"/abs/path.json"}`.
   - Times the user typed: `{"kind":"inline","chapters":[{"name":"Intro","start":"00:00:00.000","end":"00:01:15.500"}]}`.
     Use the user's names and times as given.
   - The video's own chapters: `probe_video` (argument `source`) lists `embedded_chapters`; then `{"kind":"embedded"}`.
   - An even split: `generate_chapters` with `count`, then pass its chapters inline.
2. Call `start_export`. It returns a `run_id` at once and the export keeps running. One entry in `jobs` per
   video, and `output_directory` goes inside the job, only when the user named a destination:

```json
{"jobs": [{"source": "/abs/talk.mp4", "chapter_source": {"kind": "file", "path": "/abs/talk.chapters.json"}, "output_directory": "/abs/talk_clips"}]}
```
3. Call `get_export_status` with the `run_id` and `wait_seconds` 20. Repeat with the same `wait_seconds` while
   `terminal` is false. Always pass `wait_seconds`: without it the call answers at once and repeating it is
   a busy loop.
4. When `terminal` is true, call `get_export_result`. Report success only when `run.state` is `succeeded`,
   every clip is `published`, and `verification.failed` and `verification.not_checked` are 0.
5. Give the user the exact `output_path` of each clip and the exact manifest `path` values. Manifest names
   contain the run id, so never guess them.

Use `plan_export` before `start_export` only when the user asks to see the paths first, or when you need the
exact clip paths before running. A direct export needs no plan.

## Handle a collision

`OUTPUT_COLLISION` means a clip, manifest or aggregate path is taken or reserved by another run. Nothing was
created. `error.details.collisions[]` lists each path and `reason`.

- The user gave an exact destination: report the paths and stop.
- Otherwise call again with an `output_directory` that does not exist yet, for example the old folder name with a
  number added. Never delete, move or overwrite the existing files.

Other errors, by `error.code`: `PLAN_STALE` or `SOURCE_CHANGED` (plan again), `QUEUE_FULL` (wait, then start
again), `INVALID_ARGUMENT` or `INVALID_CHAPTER_SOURCE` (fix the input named in `message`), `TOOL_UNAVAILABLE` or
`ENCODER_UNAVAILABLE` (call `get_capabilities` and report). Read `error.hint` and `error.retryable`.

## Rules for runs

- Start an export once. If you are unsure it started, call `list_export_jobs` before starting again.
- A run that ended `failed` or `cancelled` keeps its finished clips. Do not repeat the whole job: read
  `get_export_result`, then export only the chapters that are not `published`, into a new `output_directory`.
- To stop a run, call `cancel_export`. Finished clips stay; the clip being encoded is discarded.
- `percent` 100 is not success. Only `state` is.
- `verify_outputs` re-checks clips with ffprobe from a `run_id`, or from a `manifest_path` of an earlier session.
  The server forgets run ids when it restarts.

## Load only what you need

- [references/tools.md](references/tools.md): all 13 tools, their arguments and when to use each.
- [references/export-requests.md](references/export-requests.md): `jobs` and `batch` shapes, settings,
  aggregate manifests, with examples you can copy.
- [references/runs-and-errors.md](references/runs-and-errors.md): states, result fields, error codes.
- `assets/` holds request examples and the offline ChapterFile schema.
