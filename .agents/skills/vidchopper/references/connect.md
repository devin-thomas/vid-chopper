# Connect an agent to VidChopper

Use this when the `vidchopper` skill, or a sibling skill that found no VidChopper tools, sends you here. This
page ends with an instruction for the user. It does not route to another skill.

## Contents

- [Find a program](#find-a-program)
- [Read the status](#read-the-status)
- [Register a client](#register-a-client)
- [After registering](#after-registering)
- [Missing pieces](#missing-pieces)

## Find a program

Any of these runs the `agent` commands. Try them in this order and stop at the first that answers
`--version`:

| Where | Program |
| --- | --- |
| On `PATH` | `VidChopperCLI`, `vidchopper`, `VidChopperMCP` (Windows: `VidChopperCLI.exe`, `VidChopperMCP.exe`) |
| macOS app | `/Applications/VidChopper.app/Contents/MacOS/VidChopperCLI`, also under `~/Applications` |
| macOS standalone | `~/.local/bin/vidchopper`, `~/.local/bin/vidchopper-mcp` |
| Windows | `%LOCALAPPDATA%\Programs\VidChopper` or `%ProgramFiles%\VidChopper`; the ZIP can be extracted anywhere |
| The user's path | Whatever folder the user names; pass it as `agent status --search <folder>` |

`agent status` already looks in all of these, in the user's Downloads, Desktop and Documents folders (two
levels deep) and on `PATH`. It never scans the disk. Ask the user for a folder only after it finds nothing.

## Read the status

`<program> agent status [--search <folder>]` prints one JSON document. Fields to read:

| Field | Meaning |
| --- | --- |
| `data.installation.found`, `selected.usable` | A complete install exists and every part reports the same version. |
| `selected.version`, `selected.integrity` | The version, and `verified` or `not_verified` (no manifest, normal for a copied binary). |
| `selected.mcp.path`, `selected.cli.path` | The exact programs to use. |
| `data.media_tools.ready` | FFmpeg and ffprobe 6.1 through 9.x are found. |
| `data.clients[]` | For `claude-code`, `claude-desktop` and `codex`: `installed`, `entry` (`absent`, `identical`, `vidchopper_other`, `foreign`), `restart`. |
| `data.next_step` | What to do next, in a sentence. Relay it. |

Failures use `{"ok": false, "error": {"code", "message", "next_step"}}`. Exit code `0` is done, `1` is not done
and the JSON says what to do, `3` is something failing while it ran.

## Register a client

`<program> agent register --client <name>` where `<name>` is the client you are running in: `claude-code`,
`codex` or `claude-desktop`. Add `--dry-run` to see the exact change first; it writes nothing.

| `data.outcome` | Meaning | What you do |
| --- | --- | --- |
| `registered` | One `vidchopper` entry was added after the server passed a start-up check. | Give the user the restart step. |
| `unchanged` | The same entry is already there. | Say so; no restart is needed unless the session started before it was added. |
| `conflict` | A different `vidchopper` entry exists. VidChopper does not replace it. | Report `next_step`. A VidChopper entry at an older path can be removed with `agent unregister --client <name>`; another server's entry is the user's to remove. |
| `not_installed`, `unsupported` | The client is missing or not supported here. | Report `next_step`. For another client, show the entry from `--dry-run` as the manual step. |
| `failed` | The client's own command or a write failed. | Report the error and `next_step`. Nothing is half-written. |

Registration adds one entry for the current user and leaves other servers and settings alone. Remove it with
`agent unregister --client <name>`. The entry is a command path with no arguments and no secrets.

## After registering

A registered server is not a connected one. Say "connected" only after the VidChopper tools are visible and
`get_capabilities` answers.

| Client | The user does |
| --- | --- |
| Claude Code | Open a new session. A session that was already running does not see new servers. `claude --bare` ignores registered servers. |
| Codex | Start a new session. The desktop app and IDE extension need Restart. |
| Claude Desktop | Quit it completely and open it again. |

The client may also ask the user to approve the new server. Tell the user that if it happens.

## Missing pieces

- No VidChopper found: give `https://vidchopper.app/releases`. Windows: extract the ZIP anywhere. macOS: drag
  the app to Applications, or run the standalone installer. Then run `agent status --search <folder>`.
- FFmpeg missing: macOS `brew install ffmpeg`; Windows put `ffmpeg.exe` and `ffprobe.exe` on `PATH`. Give the
  user the command; run it only if they ask you to.
- macOS blocks a downloaded copy: the user approves that one app in System Settings, Privacy and Security,
  Open Anyway. Never disable Gatekeeper or strip quarantine metadata.
- A cloud or remote agent cannot reach the user's files: give the user the commands from this page to run
  on their computer. Do not upload anything.
