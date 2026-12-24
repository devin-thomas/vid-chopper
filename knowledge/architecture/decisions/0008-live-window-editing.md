# ADR 0008: Agents edit the open window

## Status

Accepted. Supersedes the parts of ADR 0004 that defer live GUI collaboration, and extends ADR 0005 and ADR 0006.

## Context

Since 1.4.0 an agent works beside the desktop app: the MCP server has its own chapters and its own exports, and the person
sees neither. People want to watch an agent work and to work along with it.

## Alternatives Considered

- A chapter file that both sides watch: no order between edits, no way to refuse a stale one, and no answer to whether the
  person has seen it.
- A background service that owns the document: a second lifetime to manage, for an app with one window per process.
- An MCP server inside the app over HTTP: opens a port, and ties agents to a running app.
- The open window owns its document, and the MCP server and the command line connect to it.

## Decision

- The window is the authority for its chapters. Agents edit through atomic batches that name the revision they are based
  on. A batch that touches a chapter changed since is refused.
- The rules live in `src/live` and `src/core/chapter_history`, without Qt, threads or a clock, so tests can walk through
  every order of events on the shipped code. The Qt adapter only paints and passes requests to the UI thread.
- The connection is a named pipe or a Unix socket for the same user. Windows are found by the name of their endpoint, not
  through a file: a packaged agent app can see another application data folder than the desktop app does.
- A reply to an edit is sent after the window has painted it.
- Existing tools become live: `start_export` runs in the open window when it shows the same chapters. This changes where a
  run lives, so the tool contract is version 2 and the release is 2.0.0.
- ADR 0005 holds for files. Unsaved chapters in the window may be changed, and every such change can be undone.
- ADR 0006 holds for background runs. An export in the window belongs to the window and outlives the agent's session.
- Agents may look at frames unless the person turns that off.

## Consequences

- Two writers share one undo history. A step carries the name of its author.
- Views may not assume that a chapter keeps its place in the list. Rows and typed text belong to a chapter id.
- The app and the command-line tools have to speak the same version of the exchange. A mismatch is an explicit error.
- The app gains no network port, account or service.

## Migration Impact

`QUndoStack` is replaced by `ChapterHistory`. `VidChopperCLI live` is a new command word, so a folder named `live` is
written `./live`. ChapterFiles, manifests, settings keys and the existing commands do not change.
