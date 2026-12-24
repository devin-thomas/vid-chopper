# The 20 tools

All tools belong to the MCP server `vidchopper`. Every result is `{"ok": true, "data": {...}, "warnings": []}` or
`{"ok": false, "error": {"code", "message", "hint", "retryable", "details"}, "warnings": []}`. Arguments reject
unknown fields. Paths are absolute and local; URLs are refused. Each tool's own description in `tools/list` has
a copyable example. This page says which to reach for.

## Contents

- [Look](#look)
- [Chapters](#chapters)
- [The open window](#the-open-window)
- [Export](#export)
- [Follow and check](#follow-and-check)

## Look

| Tool | Arguments | Use it to |
| --- | --- | --- |
| `get_capabilities` | optional `check_encoders` (true runs a short test of each hardware encoder) | See the version, whether ffmpeg and ffprobe are ready, open windows, encoders, stored settings, the create-only policy and limits. Call it first, and again after `TOOL_UNAVAILABLE`. |
| `probe_video` | `source` | Read duration, frame rate, streams and `embedded_chapters`. Changes nothing. |

## Chapters

| Tool | Arguments | Use it to |
| --- | --- | --- |
| `read_chapter_file` | `path`, optional `source` | Read a ChapterFile. A bad file comes back as `valid: false` with errors, not as a tool failure. Pass `source` to check the chapters fit the video. |
| `generate_chapters` | `source`, `count` | Get an even split into `count` chapters. Nothing is written. Pass the result inline. |
| `validate_chapters` | `source`, `chapter_source` | Check inline, file or embedded chapters against a video without exporting. |
| `save_chapter_file` | `path`, `chapters`, optional `source`, `format`, `output`, `encoder` | Write a new `.json`, `.yaml` or `.yml` ChapterFile. Use only when the user wants the chapters kept. A taken path fails with `OUTPUT_COLLISION`; choose another path. |

## The open window

These work in the VidChopper window the user has open. All but `open_in_window` and `get_frames` need one. `window` or
`source` picks a window when several are open.

| Tool | Arguments | Use it to |
| --- | --- | --- |
| `get_window` | optional `since_revision`, `wait_seconds` | Read the video, chapters with ids, `revision`, problems, output and export. With both options it waits until the user changes something. |
| `open_in_window` | `source` | Open a video where the user can watch, and start the app when it is not running. Only when they want to see it. |
| `edit_chapters` | `base_revision`, `operations`, optional `label` | Change chapters: `rename`, `move`, `split`, `remove`, `add`, `replace`. All apply or none. |
| `undo_edit` | none | Take back your own latest edit, while it is still the latest change. |
| `show_chapter` | `chapter`, optional `edge` | Show the user a chapter and the frames at its start or end. |
| `set_window_output` | any of `directory`, `container`, `audio`, `encoder`, `crf`, `cq`, `preset`, `threads` | Choose where and how this window exports. The user's own settings stay as they are. |
| `get_frames` | `cuts` or `at`, optional `source`, `width` | See frames as pictures. A cut gives the frame on each side. At most 12 in one call. |

In `edit_chapters`, `move` takes `start`, `end` or both, and a neighbour that shares the cut moves with it. `replace`
gives every chapter a new id, so prefer the smaller operations.

## Export

| Tool | Arguments | Use it to |
| --- | --- | --- |
| `plan_export` | `jobs` or `batch`, optional `aggregate_json_path`, `aggregate_csv_path`, `include_commands`, `stop_on_first_error` | Preview exact clip paths, settings and encoder, and get a `plan_id`. Creates no file or folder. A taken path is `OUTPUT_COLLISION`. |
| `start_export` | `plan_id`, or `jobs`, or `batch` (exactly one), optional `in_background` | Start the export and get a `run_id`. A plan is optional. One video with the chapters its open window shows is exported in that window. |

## Follow and check

| Tool | Arguments | Use it to |
| --- | --- | --- |
| `get_export_status` | `run_id`, `wait_seconds` (up to 30) | Follow a run. Waits until something changes or the time is up. |
| `get_export_result` | `run_id`, optional `segment_offset`, `segment_limit` | Read the clips, manifests, collisions, errors and verification. Final once `terminal` is true. |
| `cancel_export` | `run_id` | Stop a run. Safe to repeat. Finished clips stay. |
| `list_export_jobs` | optional `state`, `cursor`, `limit` | Find runs of this server session, newest first. |
| `verify_outputs` | `run_id` or `manifest_path` | Probe the clips again with ffprobe and compare with the plan (within one second). |

Only `save_chapter_file` and `start_export` create files, and both create new ones. Edits in the window change no file.
