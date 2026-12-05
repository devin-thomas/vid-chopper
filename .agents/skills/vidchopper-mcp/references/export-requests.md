# Export requests

`plan_export` and `start_export` take the same request. Pass exactly one of `jobs`, `batch` or (for
`start_export`) `plan_id`. `plan_id` stands alone: it cannot be combined with any other field.

## Contents

- [Jobs](#jobs)
- [Chapter sources](#chapter-sources)
- [Batch](#batch)
- [Settings](#settings)
- [Aggregate manifests](#aggregate-manifests)
- [Clip and manifest names](#clip-and-manifest-names)

## Jobs

One entry per video. Each has `source` and `chapter_source`, and optionally `output_directory` and `settings`.

```json
{
  "jobs": [
    {
      "source": "/Users/me/Videos/event.mp4",
      "chapter_source": {"kind": "file", "path": "/Users/me/Videos/event.chapters.json"},
      "output_directory": "/Users/me/Videos/event_clips"
    }
  ]
}
```

`output_directory` is an absolute folder. It may be new; missing folders are created. Without it, clips go to
the ChapterFile's `output.folder` beside the video, by default `<video name>_chapters`. Several jobs may share
a folder only when no planned path repeats; a repeat is rejected before anything is written.

## Chapter sources

Exactly one per job:

| `kind` | Shape | Use |
| --- | --- | --- |
| `file` | `{"kind":"file","path":"/abs/chapters.json"}` | A ChapterFile that exists (`.json`, `.yaml`, `.yml`). |
| `inline` | `{"kind":"inline","chapters":[...]}` | Chapters you have in hand. Optional `output` and `encoder` blocks as in a ChapterFile. |
| `embedded` | `{"kind":"embedded"}` | The chapters stored inside the video. |

A chapter is `{"name", "start", "end"}` with optional `outputName`. Times are `HH:MM:SS.mmm`, `MM:SS` or integer
milliseconds. A job takes 1 to 255 chapters. They are in order, do not overlap, last at least one second each, and
end inside the video. Use the user's names and times as given; any natural text is a valid name.

## Batch

For a folder of videos, or one video with a ChapterFile folder, instead of listing jobs:

```json
{
  "batch": {
    "source": "/Users/me/Videos/talks",
    "chapter_files": "/Users/me/Videos/talks-chapters",
    "output_directory": "/Users/me/Videos/talks-clips"
  }
}
```

`source` is one video or a folder of videos. `chapter_files` is one ChapterFile (used for every video) or a folder
whose file names match the videos (`event.mp4` pairs with `event.json`). Use `"use_embedded_chapters": true`
instead of `chapter_files` to use each video's own chapters; videos without chapters are listed under `skipped`.
Missing, duplicate or orphan pairs are rejected. `settings` may be added.

## Settings

Optional `settings` on a job or batch override the stored settings and the ChapterFile for this call:

| Field | Values |
| --- | --- |
| `encoder` | `auto` (default behavior), `x264`, `hevc_nvenc`, `hevc_videotoolbox` |
| `crf` | `0` to `51`, x264 quality |
| `cq` | `0` to `51`, NVENC quality |
| `preset` | an encoder preset name such as `slow` or `p5` |
| `threads` | `0` to `255`; `0` is the ffmpeg default |
| `verify` | `true` or `false`; the server verifies clips either way |

There is no field for ffmpeg arguments, overwrite behavior or executable paths. A stored overwrite preference is
neutralized and shown under `policy` in the result.

An explicit hardware `encoder` that cannot encode makes `start_export` fail with `ENCODER_UNAVAILABLE`; the server
never switches to x264 for it mid-run. `auto` falls back to x264 before the export starts.

## Aggregate manifests

`aggregate_json_path` and `aggregate_csv_path` are absolute paths for one combined manifest of all jobs. They must
not exist yet; an existing path is `OUTPUT_COLLISION`. Without them no aggregate file is written.
`stop_on_first_error: true` stops after the first failed clip.

## Clip and manifest names

Clips are named from the pattern `%index% - %name%` unless the ChapterFile sets `output.namingPattern`. The
characters `< > : " / \ | ? *` in a name become `_` in the file name, so "What is a skill?" becomes
`02 - What is a skill_.mp4`. Read the real paths from the plan or result.

Each job writes `vidchopper-manifest-<run id>-<job number>.json` in its output folder. The run id is chosen when the
export starts, so the exact names come from `start_export` (`data.artifacts`) and `get_export_result`.

Examples to copy are in `../assets/export-request.inline.json` and `../assets/export-request.batch.json`.
