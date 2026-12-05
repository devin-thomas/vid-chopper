# The 13 tools

All tools belong to the MCP server `vidchopper`. Every result is `{"ok": true, "data": {...}, "warnings": []}` or
`{"ok": false, "error": {"code", "message", "hint", "retryable", "details"}, "warnings": []}`. Arguments reject
unknown fields. Paths are absolute and local; URLs are refused. Each tool's own description in `tools/list` has
a copyable example. This page says which to reach for.

## Contents

- [Look](#look)
- [Chapters](#chapters)
- [Export](#export)
- [Follow and check](#follow-and-check)

## Look

| Tool | Arguments | Use it to |
| --- | --- | --- |
| `get_capabilities` | optional `check_encoders` (true runs a short test of each hardware encoder) | See the version, whether ffmpeg and ffprobe are ready, encoders, stored settings, the create-only policy and limits. Call it first, and again after `TOOL_UNAVAILABLE`. |
| `probe_video` | `source` | Read duration, frame rate, streams and `embedded_chapters`. Changes nothing. |

## Chapters

| Tool | Arguments | Use it to |
| --- | --- | --- |
| `read_chapter_file` | `path`, optional `source` | Read a ChapterFile. A bad file comes back as `valid: false` with errors, not as a tool failure. Pass `source` to check the chapters fit the video. |
| `generate_chapters` | `source`, `count` | Get an even split into `count` chapters. Nothing is written. Pass the result inline. |
| `validate_chapters` | `source`, `chapter_source` | Check inline, file or embedded chapters against a video without exporting. |
| `save_chapter_file` | `path`, `chapters`, optional `source`, `format`, `output`, `encoder` | Write a new `.json`, `.yaml` or `.yml` ChapterFile. Use only when the user wants the chapters kept. A taken path fails with `OUTPUT_COLLISION`; choose another path. |

## Export

| Tool | Arguments | Use it to |
| --- | --- | --- |
| `plan_export` | `jobs` or `batch`, optional `aggregate_json_path`, `aggregate_csv_path`, `include_commands`, `stop_on_first_error` | Preview exact clip paths, settings and encoder, and get a `plan_id`. Creates no file or folder. A taken path is `OUTPUT_COLLISION`. |
| `start_export` | `plan_id`, or `jobs`, or `batch` (exactly one) | Start the export in the background and get a `run_id`. A plan is optional. |

## Follow and check

| Tool | Arguments | Use it to |
| --- | --- | --- |
| `get_export_status` | `run_id`, `wait_seconds` (up to 30) | Follow a run. Waits until something changes or the time is up. |
| `get_export_result` | `run_id`, optional `segment_offset`, `segment_limit` | Read the clips, manifests, collisions, errors and verification. Final once `terminal` is true. |
| `cancel_export` | `run_id` | Stop a run. Safe to repeat. Finished clips stay. |
| `list_export_jobs` | optional `state`, `cursor`, `limit` | Find runs of this server session, newest first. |
| `verify_outputs` | `run_id` or `manifest_path` | Probe the clips again with ffprobe and compare with the plan (within one second). |

`generate_chapters`, `validate_chapters` and `plan_export` return chapters and paths only. Only `save_chapter_file`
and `start_export` create files, and both create new ones.
