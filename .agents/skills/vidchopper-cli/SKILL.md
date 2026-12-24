---
name: vidchopper-cli
description: Run VidChopperCLI in create-only safe mode (--non-destructive) to cut a local video into chapter clips, check the clips afterwards, and edit chapters live in the open VidChopper window (VidChopperCLI live). Use when the user asks for the VidChopper command line or CLI, or when the vidchopper skill picks the command line for a quick one-shot cut from a ChapterFile, from chapters embedded in the video, or from times the user gave.
license: MIT
metadata:
  vidchopper.skill-contract-version: "3"
  vidchopper.cli-version: "2.0.0"
  vidchopper.chapterfile-schema-version: "1"
  vidchopper.export-manifest-schema-version: "1"
---

# VidChopper CLI

Run every export with `--non-destructive`. That mode only creates new files: nothing that exists is overwritten,
replaced, skipped or renamed, no settings file is written, and nothing asks for confirmation. The user's request to
cut the video is the permission. Do not ask for a preview or a second yes.

## Check the program

1. Find it: `VidChopperCLI` (Windows `VidChopperCLI.exe`), or `vidchopper` on macOS. If you cannot, follow the
   Connect section of the `vidchopper` skill.
2. Run `VidChopperCLI --version`. `live` needs 2.0.0. The rest needs 1.4.0, whose `--help` lists `--non-destructive`.
   An older program has no safe mode: do not use it with these flags and do not call it non-destructive. Tell the
   user to update, or use the `vidchopper-mcp` skill if the MCP server is 1.4.0 or newer.
3. FFmpeg and ffprobe 6.1 through 9.x must be installed. `VidChopperCLI agent status` reports them. Give the user
   the install command if they are missing; install nothing yourself unless asked.

## Cut the video

1. Choose the chapter source:
   - A ChapterFile the user has: use it exactly as it is.
   - The video's own chapters: add `--embedded`. Check with `ffprobe` that the video has them.
   - Times the user typed: write a new ChapterFile (JSON, see
     [references/chapterfile.md](references/chapterfile.md)) at a path that does not exist yet, beside the video
     or in a folder you create. If the path is taken, pick another name.
2. Run, with absolute quoted paths:

```sh
VidChopperCLI "/Videos/talk.mp4" "/Videos/talk.chapters.json" --non-destructive --json
```

```powershell
& "C:\Tools\VidChopper\VidChopperCLI.exe" "C:\Videos\talk.mp4" "C:\Videos\talk.chapters.json" --non-destructive --json
```

   Add `--output-directory "<folder>"` when the user named a destination. Without it the clips go to the
   ChapterFile's `output.folder` beside the video (default `<video name>_chapters`).
3. `--json` prints exactly one JSON document on stdout. Read it, not the exit code alone: `ok`, `exit_code`,
   `data.status`, `data.jobs[].clips[]`, `data.media_paths`, `data.manifest_paths`, `data.summary`.
4. Report success only when `data.status` is `succeeded` and every clip has `state: "created"` and
   `verified: true`. Give the user the exact `data.media_paths` and `data.manifest_paths`. Manifest names contain
   a run id, so never guess them.

Run `--dry-run --non-destructive` only when the user asks to see the plan first. It creates nothing and lists
every path and collision.

## Work in the open window

`VidChopperCLI live` works in the VidChopper window the user has open. They see each edit as you make it. Use it when
the window shows the video, or when they want to watch. Every command prints one JSON document with `ok`.

```sh
VidChopperCLI live list
VidChopperCLI live open "/Videos/talk.mp4"
VidChopperCLI live show
VidChopperCLI live edit --base-revision k3f9a-12 --label "Name the chapters" --operations '[{"op":"rename","id":"c1","name":"Intro"}]'
VidChopperCLI live export --output-directory "/Videos/talk clips" --wait 600
```

1. `live show` gives the chapters with their ids and the `revision` to edit from. `edited_by_person` marks a chapter
   the user named or cut: keep its name and times, unless they ask for something else.
2. Send related changes in one `live edit`: all apply or none, and the user undoes them in one step. The reply comes
   when the change is on their screen, with the next `revision`.
3. `EDIT_CONFLICT` means the user changed one of those chapters first. Nothing was changed. `error.details` has the
   newest chapters and revision: keep what the user did and decide again.
4. `AGENTS_STOPPED` means the user pressed Stop. Stop, and tell them.

[references/live.md](references/live.md) has every command, operation and error.

## Handle a collision

Exit `1` with `error.code` `OUTPUT_COLLISION` means a planned path is taken. Nothing was created.
`error.details.collisions[]` lists each path and its reason.

- The user gave an exact destination: report the paths and stop.
- Otherwise run the same command again with `--output-directory` set to a folder that does not exist yet, for
  example the old folder name with a number added. Never delete, move or overwrite the existing files, and never
  reuse `-y`, `--overwrite` or similar. The program rejects them.

## Handle other results

| Exit | Meaning | You do |
| ---: | --- | --- |
| `0` | Done. | Check the success rule above. |
| `1` | Rejected before any work: bad option, bad ChapterFile, missing video, collision. | Fix the input named in `error.message`, or handle the collision. |
| `2` | Failed after work started. Published clips are kept. | Read `data.jobs[].clips[]` for each `state`. Do not run the whole job again. Cut only the chapters that are `failed` or `not_created`, into a new folder. |
| `3` | ffmpeg or ffprobe is missing or cannot start. | Report the tool and `error.message`. |

A manifest that fails to write leaves the clips in place. Report both facts.

## Load only what you need

- [references/live.md](references/live.md): working in the open window.
- [references/cli.md](references/cli.md): every flag, settings files, encoders, folders of videos, exit codes, older
  versions.
- [references/chapterfile.md](references/chapterfile.md): the ChapterFile format and writing one from typed times.
- [references/manifests.md](references/manifests.md): reading manifests and checking clips independently.
- `assets/chapter-config.schema.json` and the examples work offline.

If the user wants the review-first workflow for VidChopper 1.2.0, its skill stays at
`https://vidchopper.app/agents/vidchopper-cli/v1.2.0/SKILL.md`. Use it only when they ask, and never pass it
the flags above.
