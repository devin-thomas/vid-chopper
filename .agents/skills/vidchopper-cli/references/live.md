# Work in the open window

`VidChopperCLI live <command>` edits the chapters of a VidChopper window while the user watches. It needs VidChopper
2.0.0, and the desktop app on the same computer and user account.

## Contents

- [Commands](#commands)
- [Operations](#operations)
- [Errors](#errors)

## Commands

Every command prints one JSON document: `{"ok": true, "data": {...}, "warnings": []}` or `{"ok": false, "error":
{"code", "message", "hint", "retryable", "details"}, "warnings": []}`. The exit code is 0 or 1.

| Command | Does |
| --- | --- |
| `live list` | Lists the open windows and their videos. |
| `live open <video>` | Opens a video in the window, and starts the app when it is not running. Only when the user wants to see it. |
| `live show` | Reads the video, chapters with ids, `revision`, problems, output and export. `--wait <seconds>` waits for a change after `--since <revision>`. |
| `live edit --base-revision <rev> --operations <json>` | Changes chapters. `-` reads the operations from standard input. `--label <text>` is what the user sees. |
| `live undo` | Takes back your own latest edit, while it is still the latest change. |
| `live select <chapter-id>` | Shows the user a chapter. `--edge start` or `--edge end` picks the cut. |
| `live output` | Sets `--output-directory`, `--container`, `--audio`, `--encoder`, `--crf`, `--cq`, `--preset` or `--threads` for this window. |
| `live export` | Exports what the window shows. Takes the options of `live output`. `--wait <seconds>` follows it to the end. |
| `live cancel` | Stops the export. Finished clips stay. |
| `live frames --save-to <folder>` | Saves JPEG frames: `--cut c2:start` gives the frame on each side of a cut, `--at <time>` one frame. At most 12 in one call. |

`--window <id>` or `--source <video>` picks a window when several are open. `--as <name>` is your name in the window;
undo goes by it, so use the same one each time.

An export in the window belongs to the window: the user sees it, and it goes on when your session ends. It never
replaces a file.

## Operations

`--operations` is a JSON list. All of them apply, or none.

```json
[
  {"op": "rename", "id": "c1", "name": "Intro"},
  {"op": "move", "id": "c2", "start": "00:01:12.000"},
  {"op": "split", "at": "00:05:00.000", "name": "Questions"},
  {"op": "remove", "id": "c4"},
  {"op": "add", "name": "Outro", "start": "00:09:00.000", "end": "00:09:30.000"},
  {"op": "replace", "chapters": [{"name": "All", "start": "00:00:00.000", "end": "00:09:30.000"}]}
]
```

`move` takes `start`, `end` or both. A neighbour that shares the cut moves with it. `replace` gives every chapter a new
id, so prefer the smaller operations. Ids stay with a chapter when others move.

## Errors

| Code | Meaning | Do |
| --- | --- | --- |
| `NO_WINDOW` | No window is open, or none shows this video. | `live open` when the user wants to see it, else work without a window. |
| `NO_VIDEO` | The window has no video open. | `live open`. |
| `SEVERAL_WINDOWS` | More than one fits. | Pass `--window` with an id from the details. |
| `EDIT_CONFLICT` | The user or another agent changed one of these chapters after your revision. Nothing was changed. | Read the chapters in `details`, keep what they did, and edit again from the revision there. |
| `INVALID_EDIT` | An operation cannot be done. `details.operation` counts from 1. Nothing was changed. | Fix it. |
| `NOTHING_TO_UNDO` | The latest change is not yours. | Make a new edit. |
| `EXPORTING` | The window is exporting. | Wait, or `live cancel`. |
| `UNSAVED_CHANGES` | The window holds edits that were not saved. | Ask the user, or export first. |
| `PERSON_BUSY` | The user is moving a cut. | Try again. |
| `AGENTS_STOPPED` | The user pressed Stop. | Stop and tell them. |
| `FRAMES_OFF` | The user turned frames off. | Work from times and names. |
| `WINDOW_CLOSED`, `WINDOW_NOT_RESPONDING` | The window went away, or is busy. | `live list`, then decide. |
| `VERSION_MISMATCH` | The app and the command line are different versions. | Tell the user which to update. |
| `OUTPUT_COLLISION` | A clip with this name exists. | Export to another folder. |
