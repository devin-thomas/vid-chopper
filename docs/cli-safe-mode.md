# CLI safe mode

`--non-destructive` runs the CLI under the same create-only policy as the MCP server. It is meant for
agents and scripts that must run a requested export without a confirmation step and without any chance of
replacing something that exists. Without the flag the CLI behaves exactly as before.

## What safe mode guarantees

- Nothing that exists is overwritten, replaced, skipped or renamed. That covers clips, per-Job and aggregate
  manifests, ChapterFiles, settings files, folders and unrelated files. The source video is only read.
- Every output path is checked, and reserved across processes, before FFmpeg starts. If any path is taken
  the run changes nothing and reports each collision with its exact path and reason.
- Clips are rendered into a private staging folder beside the destination, verified there, and published with
  an operating-system no-replace operation. FFmpeg never opens a final path and never receives `-y`.
- Nothing asks for confirmation. A request that passes the checks runs.
- The settings file is only read. Safe mode never creates, writes or truncates `VidChopperCLI.ini` or its
  folder, even for a non-dry run.
- Output durations are always verified, whatever the stored settings say.
- A stored overwrite preference (`output.overwriteMode`, or the CLI default of overwrite) is ignored. The
  result shows it under `policy.inherited_overwrite_preference` and whether it was neutralized.

The guarantee holds under ordinary operating-system and file-system conditions. A GUI or an ordinary CLI run
may still overwrite its own outputs later; safe mode cannot constrain independent writes by other programs.

## Command line

```text
VidChopperCLI.exe <input-video> <chapters.json|chapters.yaml> --non-destructive [options]
VidChopperCLI.exe <input-video> --embedded --non-destructive [options]
```

| Flag | Value | Meaning |
| --- | --- | --- |
| `--non-destructive` | none | Enable safe mode. |
| `--dry-run` | none | Plan and check every output path. Creates nothing. |
| `--output-directory` | path | Write clips and manifests here instead of the ChapterFile `output.folder`. Safe mode only. Relative paths are resolved against the current directory. |
| `--execution-id` | id | Name the run: letters, digits and `-`, up to 64 characters. Manifest names contain it. Generated when omitted. Safe mode only. |
| `--json` | none | Print one JSON document on stdout instead of text. Safe mode only. |

The other options keep their meaning: `--embedded`, `--config`, `--portable`, `--use-gui-config` (read only),
`--crf`, `--cq`, `--preset`, `--threads`, `--stop-on-first-error`, `--aggregate-json` and `--aggregate-csv`.
Aggregate paths are honored only as new files.

Options that ask for the opposite are rejected with a clear error instead of being ignored: `-y`, `--yes`,
`--overwrite`, `--overwrite-mode`, `--force`, `--replace`, `--skip-existing`, `--rename`, `--no-confirm` and
`--confirm`. `--json`, `--output-directory` and `--execution-id` are rejected without `--non-destructive`.

Extra FFmpeg arguments in a stored setting are rejected in safe mode, because they could open files the
checks cannot see.

## Names the run creates

- Clips keep the existing naming pattern and the ChapterFile `output.folder` rule, or go to
  `--output-directory`.
- A per-Job manifest is `vidchopper-manifest-<execution id>-<job number>.json` (and `.csv` when enabled),
  in the Job's output folder. The JSON and CSV files of one Job share a stem. The manifest records the
  execution id and the publication method of each clip; its schema version stays 1.
- Aggregate manifests are written only when `--aggregate-json` or `--aggregate-csv` is given, at exactly
  that path.

The result lists every one of these paths. Do not guess the names. Pass the same `--execution-id` to a
dry run and to the real run to get the same manifest names in both.

## Collisions

A collision is data, not a prompt. The run exits with code 1 before any work, nothing is created, and the
result lists each colliding path with a reason:

| Reason | Meaning |
| --- | --- |
| `target-exists` | A file, folder or link already exists at the path. |
| `input-alias` | The path is, or is another name for, the source video, a ChapterFile or a settings file the run reads. |
| `duplicate-planned-path` | Two outputs of the request map to the same path, ignoring case and links. |
| `reserved-by-other-run` | Another run, in this or another process, is about to create the path. |
| `parent-not-directory` | A parent of the path exists as something other than a folder. |
| `inaccessible` | The destination could not be inspected, created or locked. |
| `late-publication` | The path appeared while the run was working. It was left untouched (exit 2). |

Two outputs of one request that plan the same path are rejected by the planner as `OUTPUT_PLAN_REJECTED`
before the paths are checked.

An agent that was not given an exact destination can retry with `--output-directory` pointing at a new
folder. It must not retry a run that stopped after starting: inspect the result, which says which clips
were created, and run only the rest.

## Exit codes

| Code | Meaning |
| --- | --- |
| 0 | Success. In a dry run: the plan is valid and no path collides. |
| 1 | Validation or collision before any work, including a rejected option and a collision found by a dry run. |
| 2 | Execution failure after work started: FFmpeg failure, failed verification, a path that appeared mid-run, a manifest that could not be written. Clips already published are kept and listed. |
| 3 | Tooling: ffprobe or ffmpeg is missing or cannot start. |

The exit code alone is not a success claim. Read `data.summary` and `data.media_paths` to see what exists.

## Text result

Without `--json` the run prints progress and then a report on stdout, and errors on stderr:

```text
Safe mode: create-only. Nothing that exists is overwritten, replaced, skipped or renamed, and no settings file is written.
Execution id: 20261204T223015Z-9f3a1c7be204
Job 1/1: /Media/event.mp4
  Chapter source: /Media/event.chapters.json
  Output directory: /Media/event_chapters
  Chapter 1 (Opening): /Media/event_chapters/01 - Opening.mp4 [created]
  job-manifest-json: /Media/event_chapters/vidchopper-manifest-20261204T223015Z-9f3a1c7be204-1.json [created]
Summary: artifacts=2, planned=0, created=2, collisions=0, failed=0, not created=0
```

## JSON result

With `--json` stdout holds exactly one JSON document and stderr is empty. A command line that cannot be
parsed is reported in the same envelope when `--json` and `--non-destructive` are both present. The envelope
follows the MCP server's:

```json
{
  "schema_version": 1,
  "ok": true,
  "exit_code": 0,
  "data": {},
  "warnings": []
}
```

On failure `ok` is false and `error` is present. `data` is present whenever the request got as far as a plan,
so a collision still carries the plan and every artifact state.

| Field | Meaning |
| --- | --- |
| `schema_version` | Version of this document, currently 1. |
| `ok`, `exit_code` | The outcome, as the exit code. |
| `warnings` | Notes such as an ignored overwrite preference or a skipped source without chapters. |
| `error.code` | See the table below. |
| `error.message` | One sentence. |
| `error.retryable` | True when changing the request (for example the destination) can succeed. |
| `error.details` | `collisions`, `late_collisions`, `diagnostics`, `problems`, `media_paths`, `manifest_paths` or `manifest_errors`, depending on the code. |
| `data.mode` | `export` or `dry_run`. |
| `data.status` | `succeeded`, `failed`, `planned`, `collision` or `rejected`. |
| `data.execution_id` | The run's identity. It appears in every manifest name. |
| `data.policy` | `mode` `create_only`, `overwrite` `never`, `source_edits` false, `settings_written` false, `verification` `always`, and the inherited overwrite preference. |
| `data.jobs[]` | One entry per Source: `source`, `output_directory`, `encoder`, `effective_settings`, `chapter_source`, and `clips[]`. |
| `data.jobs[].clips[]` | `chapter`, `name`, `start_ms`, `end_ms`, `expected_duration_ms`, `path`, `state`, and after a run `verified`, `actual_duration_ms`, `publication_method` and `error`. A dry run also lists the exact `command`. |
| `data.artifacts[]` | Every file the run intends to create: `kind`, `path`, `job`, `chapter`, `state`. |
| `data.summary` | Counts of artifacts by state. |
| `data.media_paths`, `data.manifest_paths` | The paths that were created. Present for a run. |
| `data.skipped_sources[]` | Sources skipped because they have no embedded chapters (batch with `--embedded`). |

Clip and artifact `state` is `planned`, `collision`, `created`, `failed` or `not_created`.

| Error code | Exit | Meaning |
| --- | --- | --- |
| `INVALID_ARGUMENT` | 1 | A rejected option, a bad execution id, a missing input, unusable settings. |
| `INVALID_CHAPTER_SOURCE` | 1 | The ChapterFile or the embedded chapters are not usable. |
| `SOURCE_NOT_FOUND` | 1 | The source video does not exist. |
| `OUTPUT_PLAN_REJECTED` | 1 | The planner rejected the outputs, for example two clips with the same name. |
| `OUTPUT_COLLISION` | 1 or 2 | One or more planned paths are taken (1), or a path appeared during the run (2). Never retried by renaming. |
| `OUTPUT_NOT_ADMITTED` | 1 | The destination could not be prepared or reserved, without a path collision. |
| `PROBE_FAILED` | 3 | ffprobe could not read the source. |
| `TOOL_UNAVAILABLE` | 3 | FFmpeg or FFprobe could not be used during the run. |
| `EXPORT_FAILED` | 2 | A clip failed to render. |
| `VERIFICATION_FAILED` | 2 | A rendered clip did not match its planned duration and was not published. |
| `MANIFEST_WRITE_FAILED` | 2 | The clips exist but a manifest could not be written. The clips are kept. |

A failed run never removes published clips. A manifest failure never erases media.

## Same engine as the MCP server

Safe mode resolves the request with the shared request engine (`src/request`) and runs it through the
shared create-only facade (`src/services/create_only_export.hpp`). The same request through the CLI and
through the facade produces the same planned artifacts, ffmpeg commands, collisions and outcomes; only the
execution id differs when it is generated. `tests/test_safe_cli.cpp` checks this.
