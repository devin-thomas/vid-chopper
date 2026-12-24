# Live editing

An agent can work in the VidChopper window a person has open. The person sees each change as it is made and can edit at
the same time. This page describes the rules, the connection and how they are tested.

The MCP server (`get_window`, `edit_chapters` and the other window tools) and the command line (`VidChopperCLI live`) are
two ways to the same connection.

## Rules

- **One document.** The open window holds the only copy of the chapters. Agents send it edits and never keep a copy that
  counts.
- **Revisions.** Every change to the chapters makes a new revision, undo and redo included. A revision such as `k3f9a-12`
  names the video, the window and the change, so one that was read somewhere else never fits.
- **Batches.** An agent's edit is a list of operations. All of them apply, or none, and they are one step in Undo.
- **Conflicts.** An edit names the revision it is based on. If a chapter it touches has changed since, whoever changed it,
  the edit is refused with `EDIT_CONFLICT`, and the reply holds the newest chapters. Edits to other chapters go through.
  A new chapter list touches every chapter.
- **The person comes first.** The person's own edits always apply. While the person drags a cut, agents' edits wait, for 10
  seconds at most. Text being typed stays with its chapter when the list changes around it.
- **What the person did.** Chapters the person named or cut are marked `edited_by_person`, so an agent knows what to keep.
- **Undo.** Undo and Redo go through one history, whoever made the change. An agent can take back only its own latest
  step.
- **Shown means shown.** The reply to an edit comes after the window has painted it, and says how long that took. When the
  window is hidden or minimised, the reply says so.
- **Follow.** The window moves to each change an agent makes, until the person clicks, scrolls or types. The Follow button
  turns it back on.
- **Stop.** The Stop button disconnects agents and keeps them out until the person chooses Allow agents.
- **Files.** An agent's export creates new files only, whatever the window's own settings say about existing files. An agent
  cannot open another video while the window holds unsaved chapter edits.
- **Settings.** Output settings an agent chooses count for that window until it closes, or until the person changes a
  setting. They are never saved.
- **Frames.** Agents can look at frames. Settings, Agents turns this off, for the window and for the MCP server and command
  line without one. `agents.seeFrames=false` in `VidChopperCLI.ini` does the same for these two.

## Exports

`start_export` with the chapter source `window`, or with one video and exactly the chapters its open window shows, exports
in the window. The person sees it there, and it goes on when the agent's session ends. `in_background: true` keeps an export
in the MCP server, where it ends with the server.

A plan works the same way: `start_export` with its `plan_id` makes the planned files in the window. When a person changed
the chapters since a plan of the window's chapters, it answers `PLAN_STALE` and creates nothing.

An export of the open video with other chapters than the window shows is refused with `WINDOW_DIFFERS`, unless
`in_background: true` asks for it. `plan_export`, `validate_chapters` and `start_export` add a warning when somebody
changed the window after the agent last read it, and `edit_chapters` lists such changes in `changes_by_others`.

The run of a window export is followed with the same tools as any other. Its status has `in_window: true`.

## Connection

The window listens on a named pipe on Windows (`\\.\pipe\vidchopper-live-<user>-<process>`) and on a Unix socket elsewhere:
`vidchopper/<process>.sock` in `/run/user/<uid>` on Linux and in the user's temporary folder on a Mac, or
`/tmp/vidchopper-<uid>` when there is none. It opens no network port.

Only the same user on the same computer can connect. The pipe's access rules name that user alone, and the socket is in a
folder nobody else can enter. A caller checks that the window belongs to its own user before it sends anything.

Each connection carries one JSON line each way:

```json
{"live": 1, "caller": {"id": "mcp-51f0c2aa", "name": "Claude Code"}, "method": "edit", "params": {"base_revision": "k3f9a-12", "operations": []}}
{"ok": true, "data": {"revision": "k3f9a-13", "shown": true, "shown_after_ms": 9}}
```

Closing the connection takes a request back if it has not started. `live` is the version of this exchange. A window and a
program that speak different versions say which of them to update.

This is an internal interface between parts of one release. Programs should use the MCP server or the command line.

## How it is tested

| Test | What it does |
| --- | --- |
| `vidchopper_test_chapter_history` | Random editing sessions against the shipped document, compared after every step with a second, simpler implementation. `--sessions` sets how many. |
| `vidchopper_test_live_session` | Every order of events for one person and two agents, up to `--depth` events, on the shipped rules. |
| `vidchopper_test_live_channel` | Real pipes and sockets: many callers at once, callers that leave, and windows that close at any moment. |
| `vidchopper_test_live_window` | The real window with mouse and keyboard events and two agents at once, and how fast an edit is painted with 255 chapters. |
| `vidchopper_test_mcp_window_tools`, `vidchopper_test_live_cli` | The tools and commands against a scripted window. |

The first two check after every step that no edit wrote over a change its author had not seen, and that undo restores the
exact chapters.
