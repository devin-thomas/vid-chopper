# Connecting an agent to VidChopper

A local agent can find an installed VidChopper, register its MCP server with the agent client the user runs, and
confirm that the server starts, all without the desktop app and without the user copying a path or editing a
configuration file. This page describes what `agent` does, what it changes, and where each client needs the user.

The same logic backs the desktop app's optional setup screen. Nothing here needs the GUI, a network connection or
an upload: the agent and VidChopper run on the same computer. A remote or cloud agent cannot reach local files, so
it should give the user the commands below to run locally instead.

## The agent command

Both `VidChopperCLI` and `VidChopperMCP` accept the same command group. An agent that finds either executable
can run it. Every subcommand prints one JSON document on standard output in the same envelope the MCP tools use:
`{"ok": true, "data": {...}, "warnings": []}` or `{"ok": false, "error": {"code", "message", "next_step",
"details"}, "warnings": []}`.

| Command | What it does | Changes anything |
| --- | --- | --- |
| `agent status [--search <folder>]...` | Finds the install, reports FFmpeg and each client, and names the next step. | No |
| `agent register --client <name> [--dry-run]` | Adds one `vidchopper` entry to that client for the current user, after the server passes a handshake check. | One entry in one client's configuration |
| `agent unregister --client <name> [--dry-run]` | Removes the `vidchopper` entry, only when it is VidChopper's. | One entry in one client's configuration |
| `agent manifest --root <folder> --mcp <path> [--cli <path>] [--gui <path>] [--skill <path>]...` | Prints `vidchopper-install.json` for a package folder, with SHA-256 hashes. | No |

`<name>` is `claude-code`, `claude-desktop` or `codex`. `--scope user` is accepted and is the only scope: the entry
holds a path that is specific to this computer, so VidChopper never writes it into a project file that a
repository would share.

Exit codes: `0` done (or nothing needed), `1` not done and the JSON says what to do (bad arguments, no install, no
client, conflict), `3` something failed while doing it (the client's command, a write, the handshake check).

Only the bare word `agent` as the first argument selects this command group. A folder of videos named exactly
`agent` (a video file needs an `.mp4`, `.mkv` or `.mov` extension, so only a folder can have that name) is therefore
written as `./agent` (`.\agent` on Windows) or with its parent folder, or after `chop`:
`VidChopperCLI chop agent chapters.json`. Any argument with a path separator or an extension, such as
`agent.mp4` or `/videos/agent`, is an input path.

## How discovery works

Discovery reads and runs only `--version` and `--describe`; it never starts the desktop app. Places are looked at
in this order, and the first install that passes every check is used:

1. The folder of the executable that is running the command.
2. Folders named with `--search`.
3. The command that a client configuration already uses for a `vidchopper` entry.
4. Every folder on `PATH` (aliases such as `~/.local/bin/vidchopper-mcp` are followed to the real install).
5. The standard locations: `/Applications/VidChopper.app` and `~/Applications/VidChopper.app` on macOS,
   `~/.local/bin` on macOS and Linux, and on Windows `%LOCALAPPDATA%\Programs\VidChopper` and
   `%ProgramFiles%\VidChopper`. The Windows ZIP can be extracted anywhere, and the 1.2.0 packaging defines no
   installer folder and no registry key, so these two are conventions only.
6. Only when nothing usable was found: a bounded search two folders deep under `~/Downloads`, `~/Desktop` and
   `~/Documents` (and, on Windows, under `%LOCALAPPDATA%\Programs` and `%ProgramFiles%`), stopping after 5,000
   entries. There is no scan of the disk.

An install is usable when its MCP executable runs `--version`, describes itself with `--describe` as the
`vidchopper-mcp` server over `stdio` with a `get_capabilities` tool, and every part of the install (manifest, MCP
server, CLI) reports the same version. If a `vidchopper-install.json` manifest is present, every path in it must
stay inside the package after symbolic links are followed, and every SHA-256 must match; a file that fails its hash
is not run. Without a manifest the install is reported as `not_verified`, which is normal for a binary copied to
`~/.local/bin`.

When nothing is found the JSON has a `next_step` such as the release page to install from and the
`--search <folder>` option for an unusual location.

### The install manifest

`vidchopper-install.json` sits in the package folder (for an app bundle, `VidChopper.app/Contents/Resources/`,
where `Contents` is the package root). Paths are relative to the package root, use `/`, and may not contain `..`.

```json
{
  "manifest_version": 1,
  "product": "VidChopper",
  "version": "1.4.0",
  "platform": {"os": "macos", "architecture": "arm64"},
  "components": {
    "gui": {"path": "MacOS/VidChopper", "sha256": "..."},
    "cli": {"path": "MacOS/VidChopperCLI", "sha256": "..."},
    "mcp": {"path": "MacOS/VidChopperMCP", "sha256": "...", "transport": "stdio",
            "tool_contract_version": 1, "protocol_versions": ["2026-07-28", "2025-11-25", "2025-06-18"]}
  },
  "skills": ["Resources/skills/vidchopper"],
  "requires": {"ffmpeg": "6.1 through 9.x", "network": false}
}
```

`agent manifest` generates it from the files on disk and from the executable's own `--describe`, so the manifest
records what the binary reports. It is evidence about a package, not a signature: it detects a damaged or mixed
install, and it does not prove who published the package.

## The clients

Each client is changed the way its own documentation describes. VidChopper uses a client's command line when that
is safe for the user's other settings (Claude Code), edits the configuration file as text where the client has no
command or its command would rewrite the user's file (Claude Desktop, Codex), and never replaces another entry.
Documentation checked on 2026-12-05.

| Client | How VidChopper registers | Where the entry lives | After registering |
| --- | --- | --- | --- |
| Claude Code | `claude mcp add --scope user vidchopper -- <path to VidChopperMCP>` ([docs](https://code.claude.com/docs/en/mcp)) | `~/.claude.json` (or `$CLAUDE_CONFIG_DIR/.claude.json`), key `mcpServers` | Claude Code reads servers when a session starts: open a new session. A same-named entry in a project's local scope or `.mcp.json` takes precedence over the user scope. `claude --bare` does not read registered servers; give it `--mcp-config` instead. |
| Codex | Adds a `[mcp_servers.vidchopper]` table to `config.toml` as a text splice, whether or not a `codex` command is installed; Codex's documentation lists editing that file as a supported way to configure a server ([docs](https://developers.openai.com/codex/mcp)) | `~/.codex/config.toml` (or `$CODEX_HOME/config.toml`) | Start a new Codex session. The desktop app and IDE extension need Restart. |
| Claude Desktop | Edits `claude_desktop_config.json`, key `mcpServers`; the app has no command line for this ([docs](https://modelcontextprotocol.io/docs/develop/connect-local-servers)) | macOS `~/Library/Application Support/Claude/`, Windows `%APPDATA%\Claude\`, Linux `$XDG_CONFIG_HOME/Claude/` or `~/.config/Claude/` | Quit Claude Desktop completely and open it again. |

The entry is a command and no arguments, without environment variables or other settings. Codex's own
`codex mcp add` rewrites the whole `config.toml` and drops inline comments, so VidChopper does not run it. Claude
Code's file holds the client's credentials, so VidChopper does not copy it and relies on the client's own backup.

If `config.toml` cannot be edited safely (it is not valid TOML, or `mcp_servers.vidchopper` is written as an inline
table or with dotted keys), VidChopper changes nothing and the error names the file. Its `next_step` then gives the
one remaining option, `codex mcp add vidchopper -- <path>`, with the warning that Codex rewrites the file and drops
inline comments. That command is never run on the user's behalf.

### What registration guarantees

- Only a `vidchopper` entry is added. Other servers, settings, comments, key order and line endings are not
  touched. For files VidChopper edits itself the change is a splice of the original text, and `--dry-run` prints
  the exact unified diff. For a client command, `--dry-run` prints the exact command line.
- The file is replaced only after a create-only backup (`<file>.vidchopper-backup-<time>-<id>`) is made, the new
  text is staged beside the original with the original's permissions, and the original is confirmed to be
  unchanged. If a client rewrites its file in that moment, nothing is written and the command can be repeated.
- Registering twice is a no-op (`unchanged`). An existing `vidchopper` entry that differs is a conflict and is left
  alone: a different server gets a `next_step` that tells the user to remove it themselves; a VidChopper entry at
  another path can be removed with `agent unregister`, which only removes an entry whose command is a VidChopper MCP
  executable.
- A server that fails the handshake check (it must start, introduce itself as `vidchopper-mcp` with the version
  `--describe` reported, and list exactly the tools `--describe` lists) is never registered.
- If a configuration file cannot be read as the format it should be (invalid JSON, an entry written as an inline TOML
  table), nothing is changed and the error names the file.

Whether the client then connects is the client's decision: a client may ask the user to approve a new server, and a
running session may need a restart. VidChopper reports `restart_required` and the exact sentence to tell the user;
it does not claim a client is connected on the strength of a written entry.

## The setup screen in the desktop app

`Advanced > MCP Setup...` opens an optional screen for a person who would rather click than ask an agent. It calls
the functions behind `agent status`, `agent register` and `agent unregister` (`src/acquisition/agent_setup.hpp`,
`client_registration.hpp`), so it finds the same install, reports the same client states and writes the same
entries. Agents and the MCP server never need it, and closing it changes nothing.

It shows three things:

- **The server.** Not found (with the next step), or found with its path, version and what was checked. Check
  server starts it the way a client would and lists its tools; a server that does not answer is reported as failed.
- **FFmpeg and ffprobe.** Found with their versions, or not found. Registering works without them; exports do not.
- **Each client**, as one of: Not installed, Needs attention (its configuration cannot be edited safely), Not
  registered, Registered, Registered with restart needed (changed in this session), Registered at another path,
  Name already in use (a different server owns the name) or Server check failed (nothing was registered).

The screen never says "connected". A written entry is "Registered", and whether a client has loaded the server is
that client's own state.

A change takes two steps. Preview change shows the exact command or the diff of the file and writes nothing.
Register, or Remove entry for a VidChopper entry that is already there, is available only for the client whose
change was just previewed, and a refresh withdraws that permission. Copy configuration puts the text for
registering by hand on the clipboard. Cancel operation, or Escape while something runs, stops the child processes
the operation started; a registration cancelled before the server check passed writes nothing.

Every control is reachable with Tab and has an Alt mnemonic; the arrow keys choose the client; each field has an
accessible name; every state is text, not only colour. The screen uses the app's dark theme.

## FFmpeg and Gatekeeper

FFmpeg and ffprobe 6.1 through 9.x are external. `agent status` reports whether they are found, and VidChopper
never downloads them. On macOS, `brew install ffmpeg` is the usual way; on Windows, put `ffmpeg.exe` and
`ffprobe.exe` on `PATH` or point VidChopper at them in Advanced Settings.

The macOS app and CLI are ad-hoc signed and are not notarized. A copy downloaded with a browser may need the
documented one-app approval in System Settings, under Privacy and Security, Open Anyway. Registration neither
needs nor performs it, and VidChopper never disables Gatekeeper or removes quarantine metadata. If the server is
blocked, `agent status` shows the executable as not running and the install guidance applies.

## How a user's agent connects

1. The user tells their agent: "Connect to VidChopper." The agent loads the VidChopper skill, which tells it to run
   `agent status` through whichever of `VidChopperCLI`, `vidchopper` or `VidChopperMCP` it can find (or the one at
   the path the user gives).
2. `status` returns the install it found, FFmpeg's state and each client's state. If the install is missing, the
   agent relays the `next_step`; if FFmpeg is missing, it says so and gives the install guidance.
3. For the client the agent itself runs in, it runs `agent register --client <name>`. The result contains the
   verified handshake and tool list, the scope (`user`), and `restart_required` with the instruction to give the
   user.
4. The user opens a new session (or restarts Claude Desktop, or presses Restart in Codex). The `vidchopper` tools
   appear; `get_capabilities` is the first call.
5. To undo it, the agent runs `agent unregister --client <name>`.

## Not covered

Cursor, VS Code and other clients are not registered by this command; the SPEC qualifies Claude Code, Claude
Desktop and Codex. A client is added by giving it an entry in the table above, a lookup of its current
documentation and the same tests.
