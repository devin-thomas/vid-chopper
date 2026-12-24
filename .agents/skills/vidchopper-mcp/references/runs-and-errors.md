# Runs, results and errors

## Contents

- [Run states](#run-states)
- [Status fields](#status-fields)
- [Result fields](#result-fields)
- [Error codes](#error-codes)
- [Window error codes](#window-error-codes)
- [Limits](#limits)

## Run states

`queued` (waits for a free slot and starts by itself), `running`, `cancelling`, then one final state:
`succeeded`, `failed` or `cancelled`. `terminal` is true only for the final ones. A run reports exactly one
final state. If a run finishes before your cancel arrives, you see its real final state.

## Status fields

`get_export_status` returns `data` with: `state`, `terminal`, `percent` (0 to 100 from the planned clip lengths),
`phase`, `clips` (`requested`, `published`, `running`, `failed`, `cancelled`, `not_started`), `current`,
`messages`, `error_count`, `queue_position` while queued, `retry_after_seconds`, `summary` once final, and `in_window`.
`in_window` true means the export runs in the open window: it goes on when this session ends.
While `terminal` is false, call again with `wait_seconds` set to `retry_after_seconds` (up to 30).

## Result fields

`get_export_result` returns `data` with:

| Field | Meaning |
| --- | --- |
| `run` | The status block above, including `execution_id`. |
| `outcome` | One sentence. |
| `segments[]` | Per clip: `job_index`, `chapter_index`, `name`, `start`, `end`, `expected_duration_ms`, `output_path`, `state` (`published`, or a not-published state), `publication_method`, and `verification` with `checked`, `passed`, `actual_duration_ms`. |
| `manifests[]` | Per manifest: `kind`, `path`, `state` (`created`), `method`. |
| `jobs[]` | Per video: `source`, `output_directory`, `encoder`, `clips`, `stopped_early`. |
| `collisions[]` | Paths another process took during the run. |
| `errors[]` | What went wrong, bounded. |
| `verification` | Totals: `checked`, `passed`, `failed`, `not_checked`. |

Long runs page their clips: pass `segment_offset` from `next_segment_offset`.

Success means `run.state` is `succeeded`, every clip is `published` with `verification.passed`, and every
manifest is `created`. A manifest failure leaves the clips in place and the run `failed`; report both.

## Error codes

| Code | Meaning | Do |
| --- | --- | --- |
| `INVALID_ARGUMENT` | A missing, unknown or out-of-range field. | Fix the field named in `message`. |
| `INVALID_SETTINGS` | A settings value is not accepted. | Fix `settings`. |
| `INVALID_CHAPTER_SOURCE` | The ChapterFile, inline chapters or embedded chapters are unusable. | Use `validate_chapters` and fix them. |
| `NO_EMBEDDED_CHAPTERS` | The video has no chapters stored in it. | Use a ChapterFile, inline chapters or `generate_chapters`. |
| `INVALID_BATCH_PAIRING` | A batch has a missing, duplicate or orphan pair. | Fix the folders or list `jobs`. |
| `SOURCE_NOT_FOUND` | The video does not exist. | Check the path. |
| `SOURCE_CHANGED` | The video changed since the plan. | Plan again. |
| `PROBE_FAILED` | ffprobe could not read the video. | Report the video and `message`. |
| `TOOL_UNAVAILABLE` | ffmpeg or ffprobe is missing or cannot start. | `get_capabilities`, then report. |
| `ENCODER_UNAVAILABLE` | A requested hardware encoder cannot encode. | Use `auto` or `x264`, or report. |
| `OUTPUT_COLLISION` | A planned path exists, would replace an input, or another run reserved it. Nothing was created. | New `output_directory`, unless the user fixed the destination. |
| `OUTPUT_PATH_TOO_LONG` | A planned path is longer than the file system allows. | Use a shorter `output_directory`. |
| `PERMISSION_DENIED` | The destination is not writable. | Pick another folder. |
| `PLAN_NOT_FOUND`, `PLAN_STALE` | The plan id is unknown, evicted or out of date, or the user changed the chapters in the window since. | Read the window again, then plan again. |
| `RUN_NOT_FOUND` | No such run in this server session. | `list_export_jobs`; ids reset on restart. |
| `QUEUE_FULL`, `RUN_LIMIT_REACHED` | Too many runs are waiting or kept. | Try again later; report if it persists. |
| `EXPORT_FAILED` | A clip failed to render. | Read `get_export_result`. |
| `VERIFICATION_FAILED` | A clip did not match its planned length and was not published. | Report the clip. |
| `MANIFEST_WRITE_FAILED` | The clips exist but a manifest could not be written. | Report both. |
| `CANCELLED` | The call was cancelled. | Start it again only if the user still wants it. |
| `SHUTTING_DOWN` | The server is stopping. | Reconnect in a new session. |
| `RESULT_TOO_LARGE` | The answer exceeds the server's size limit. | Ask for fewer clips with `segment_limit`. |
| `INTERNAL_ERROR` | A fault in the server. | Report `message`; do not retry blindly. |

## Window error codes

| Code | Meaning | Do |
| --- | --- | --- |
| `NO_WINDOW` | No window is open, or none shows this video. | `open_in_window` when the user wants to see it, else work without a window. |
| `NO_VIDEO` | The window has no video open. | `open_in_window`. |
| `WINDOW_DIFFERS` | The export has other chapters than the open window shows. Nothing was created. | Use chapter source `window`, which holds what the user changed. `in_background: true` only when they want this other list. |
| `SEVERAL_WINDOWS` | More than one fits. | Pass `window` with an id from the details. |
| `EDIT_CONFLICT` | The user or another agent changed one of these chapters after your revision. Nothing was changed. | Read the chapters in `details`, keep what they did, and edit again from the revision there. |
| `INVALID_EDIT` | An operation cannot be done. `details.operation` counts from 1. Nothing was changed. | Fix it. |
| `NOTHING_TO_UNDO` | The latest change is not yours. | Make a new edit. |
| `EXPORTING` | The window is exporting. | Follow it, or `cancel_export`. |
| `UNSAVED_CHANGES` | The window holds edits that were not saved. | Ask the user, or save or export first. |
| `PERSON_BUSY` | The user is moving a cut. | Try again. |
| `AGENTS_STOPPED` | The user pressed Stop. | Stop and tell them. |
| `FRAMES_OFF`, `FRAMES_UNAVAILABLE` | The user turned frames off, or none could be read. | Work from times and names. |
| `WINDOW_CLOSED`, `WINDOW_NOT_RESPONDING` | The window went away, or is busy. | `get_window` before you repeat an edit. |
| `APP_NOT_FOUND` | The desktop app is not installed with this server. | Ask the user to open VidChopper. |
| `VERSION_MISMATCH` | The app and the server are different versions. | Tell the user which to update. |

`error.retryable` is true when changing the request (for example the destination) can work.

## Limits

Two exports run at once by default and extra runs wait in a queue. Runs, plans and their ids live only in the
server process; after a restart, check old clips with `verify_outputs` and a `manifest_path`. The server never
fetches URLs and never resumes a run from an earlier session.
