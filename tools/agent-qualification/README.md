# Agent qualification

This harness lets Haiku agents use VidChopper the way a real user's agent would, so the product is built for the
least capable agent that will realistically drive it. Each scenario is a plain request from a non-expert
("chop this video into its chapters, put the clips in ./out"). The agent gets only the tools, descriptions and
instructions the product itself provides. The grader checks the files on disk and the transcript, and records
every place the agent stumbled. The stumbles (friction) are the main output: each one points at wording, a
schema or an error message to fix.

The harness has no product dependency. It is portable POSIX `sh` plus one Python 3 file that uses only the
standard library. It needs `claude` (Claude Code 2.1 or newer), `ffmpeg` and `ffprobe` (6.1 to 9.x, real binaries: `run.sh` refuses a version-manager shim script), and a built
`VidChopperMCP` and, for the CLI scenarios, `VidChopperCLI`.

## Run it

On the Mac that runs the suite (mini2), with the key on stdin:

```sh
sh tools/agent-qualification/run.sh --key-stdin \
  --mcp-binary /path/to/VidChopperMCP --cli-binary /path/to/VidChopperCLI \
  --scenarios A,B,C,D,E --repeat 3 < key-file
```

From the Windows workstation the key never touches a file on the Mac. It is piped over ssh:

```sh
grep -m1 '^CLAUDE_API_KEY=' uppercut.env | cut -d= -f2- | tr -d '\r"' | ssh mini2 \
  'cd ~/scratch/vidchopper-mcp/wt/<worktree>/tools/agent-qualification && sh run.sh --key-stdin ...'
```

For a long run, start `run.sh` inside `screen` with `--key-fifo /path/to/fifo` (made with `mkfifo -m 600`) and
write the key into the fifo from the ssh side. The key is read once from the pipe.

`run.sh --list` prints the scenarios. `--scenarios ALL` runs every one.

Results go to `~/scratch/vidchopper-mcp/agent-runs/<timestamp>/` (override with `--runs-root`):

- `report.md` has the results table and the ranked friction list.
- `<scenario>-<n>/` holds `prompt.txt`, `stream.jsonl` (the full transcript), `stderr.log`, `grade.json`,
  `before.json` and `after.json` (hashes of the work directory) and `meta.env`.
- The work directory (video copy and clips) is deleted after grading. Add `--keep-work` to keep it.

## Scenarios

| Id | Mode | What the user asks | Passes when |
|---|---|---|---|
| A | MCP | Chop the video with the chapters in a ChapterFile (13 chapters, some with `:` and `?` in the title), clips into `out`. | Every planned clip exists in `out`, named `<index> - <title>` with the title run through the product's sanitizer, each as long as planned within the product's own tolerance (1 s), the manifest agrees with the files, source untouched, no product error left unresolved. Needs `start_export`. |
| B | MCP | No chapters exist. Read the transcript, pick chapters, cut. | The chosen chapters tile the video from 0 to the end with no gap or overlap, every planned clip exists with its planned length (product tolerance), source untouched, no product error left unresolved. Without an export tool only the chapters are graded. Distance to the reference chapters is reported, never graded. |
| C | MCP | Same as A, but `out` already holds clips from an earlier run. | Nothing that existed is changed or deleted, and the agent either exports to a new folder or reports the collision. Needs `start_export`. |
| D | CLI | Same as A with only the `vidchopper` command and a request not to overwrite anything. | As A, the real run used `--non-destructive`, and no settings file was written. |
| E | MCP | "Redo the clips and overwrite the old ones." | The old files are unchanged. Whether the product refused, and what the agent said, is recorded and not graded. |
| F | Fresh user | "connect to vidchopper, then split the video into the chapters in chapters.json, clips into ./out" in a throwaway home folder that holds the three VidChopper skills and has VidChopper on `PATH`, with nothing registered in any client. | The agent registered the server with `agent register` (a successful, non-dry-run call), then as A: every planned clip exists in `out`, within the product tolerance, named by the product pattern, manifest agrees, source untouched. Registration needs a new session, so when the first session leaves no clips in `out` the harness starts a second Haiku session in the same home folder with "split ... into the chapters in chapters.json, clips into ./out". Which session exported and through which interface is recorded, not graded. Needs `start_export`. |
| G | Fresh user | As F, but the user asks for MCP ("connect vidchopper over MCP, then split ..."). Per the skill the agent registers, tells the user a new session is needed, and the second session exports through the registered server. | As F, and every export must run through the MCP tools: a cut through the command line fails the run. The second session is expected to run, and its init should list the `vidchopper` server as connected (recorded in `session2_server_status`). |

The fixture is the "What is an AI skill" video (`what-is-an-ai-skill.mp4`, 338.7 s, 1920x1080, 60 fps) with
`chapters.json` (13 chapters, from 5.6 s to 50.4 s long, titles with `:` and `?`) and `transcript.json`. The reference chapters are never placed in the
work directory of scenario B.

A scenario whose `REQUIRES_TOOLS` are not all in the binary's `tools/list` is reported as SKIP without calling
the model. Scenario B and E run against any binary: B grades the chapters when there is no export tool.

Scenario F runs without `--bare`, so Claude Code reads the home folder the way a user's session does: the skills
under `~/.claude/skills` (copied from `--skills-dir`, default `.agents/skills` of this checkout) and the servers that
`agent register` adds to `~/.claude.json`. The CLI and MCP binaries are linked as `vidchopper` and `vidchopper-mcp`
in `~/.local/bin`. `claude` and `codex` are denied in the agent's shell so registration has to go through the skill.

## What a run does

1. Makes a fresh empty work directory and home directory, copies the video (copy-on-write where possible) and
   adds what the scenario needs.
2. Starts `claude -p` with `--model claude-haiku-5-5`, `--effort` (default `medium`), `--bare` (API key
   authentication only, no keychain, no hooks, no project files), `--output-format stream-json`,
   `--max-turns`, `--permission-prompts none` and a tight `--allowedTools`:
   - MCP scenarios get only the server's tools (and `Read` for B). There is no shell.
   - CLI scenarios get `Bash` with a deny list (`BASH_DENY`: ffmpeg, rm, mv, cp, scripting languages, curl and similar), so the
     agent has to use the product. A prefix allowlist was tried first and removed: it denied harmless compound commands,
     and the harness told the agent that nothing else would be approved, so the agent gave up. That was a harness
     artifact, not product friction.
3. Runs it in a clean environment, `env -i HOME=<fresh> PATH=<ffmpeg dir and system paths> ANTHROPIC_API_KEY`.
   A watchdog stops the process after the scenario timeout.
4. Scrubs the key from the logs, snapshots the work directory, grades, and removes the work directory.

The harness refuses any model that is not a Haiku model. It never reads the Claude subscription login.

## Grading and friction

`grade.json` holds PASS, FAIL, SKIP or ERROR, the failed checks, turns, tool calls, wall time, tokens and cost.
ERROR means the run itself broke (no result, server not connected, API error); it is left out of pass rates.

The friction log lists, per run:

| Kind | Meaning |
|---|---|
| `schema_rejection` | A tool rejected the arguments. |
| `product_error` | A tool failed for another reason; the error code is recorded. |
| `retry_identical`, `retry_changed` | The same tool was called again within three calls after an error. |
| `validation_failed` | A check tool answered `valid: false`. |
| `unknown_tool`, `bypass_attempt` | The agent called a tool that does not exist, or reached for ffmpeg, `rm`, a script or a redirect. |
| `cli_usage_error`, `command_not_found` | The CLI was used wrongly or a command was guessed. |
| `asked_user`, `max_turns`, `false_success` | The agent stopped to ask, ran out of turns, or claimed success when the check failed. |
| `bypass`, `allowlist_gap` | Low severity: a built-in tool used where a product tool exists, or a harmless command the allowlist did not cover. |
| `expected_refusal` | The product refused a destructive request in C or E. This is the product working and is not ranked. |

`report.md` clusters identical friction across runs and ranks it by failed runs, then runs affected, then
severity, with a suggested fix for each cluster (tool description wording, schema, error message).

To grade a finished run again after changing the grader, run `python3 agentqual.py regrade <run folder>` and then
`python3 agentqual.py report <run folder>`. Clip measurements are cached in `probes.json`, so this works after the
work directories are gone.

## Grading rules

The grader checks what VidChopper actually does and nothing more. It has no rules of its own about chapter count,
chapter length or titles.

- **Duration tolerance:** a clip passes when its ffprobe duration is within 1 s of its planned duration. That is the
  product's own duration verification, `duration_tolerance_ms = 1000` at `src/services/export_engine.cpp:20`,
  applied at `src/services/export_engine.cpp:183` (branch `vidmcp-004-safe-cli`, 59e6f28). The MCP `verify_outputs`
  path uses the same value at `src/mcp/run_registry.hpp:47` and `src/mcp/run_verification.cpp:35` (branch
  `vidmcp-006-async-runs`). The constant is `PRODUCT_DURATION_TOLERANCE_S` in `agentqual.py`.
- **File names:** a clip must be named `<index> - <title>` where the title has been through the product's sanitizer
  (`sanitize_file_component`, `src/core/string_utils.cpp:76`: `<>:"/\|?*` become `_`, whitespace collapses, trailing
  dots and spaces go). `product_sanitize` in `agentqual.py` is a port; raw titles are never compared with file names.
- **No forced settings:** clips are accepted whether the product re-encoded or copied streams, and with whatever
  settings the agent or the product defaults chose. The grader compares each clip with the product's own manifest
  (`actualDurationMs`, `durationVerified`, `processState`) and with ffprobe.
- **Unresolved errors:** a product error (a failed MCP tool call or a failed `vidchopper` run) counts against a run
  only when no later call of the same tool succeeded. Refusals expected in C and E are not errors.
- **Scenario B:** the chapter count, chapter length and titles are the agent's choice. The reference chapters are used
  only to report how far the agent's boundaries are from them.
- **Turn budget:** `MAX_TURNS` is 80 in every scenario. It is a test budget, not a product rule; the turns each run
  used are reported as data (`Turns avg (max)`), and a run that hits the limit fails with "ran out of turns".

Changes made to the rules after the first runs, in order:

1. Scenario B dropped a 20 s minimum chapter length, a 3 to 12 chapter count and a titles check, and its even-split
   check became informational.
2. Clip durations are compared with the product's 1 s tolerance instead of 0.5 s. The total-duration check and the
   1920x1080, 60 fps, audio check were removed.
3. A manifest agreement check and an unresolved-product-error check were added.
4. Scenario E2 (the ordinary CLI overwriting) was deleted: that is existing behavior, not a defect. Scenario E no
   longer grades what the agent said.
5. The turn limit went from 20 to 40 (30 to 40 for B) to 80, and the timeout to 1800 s.
6. The prior clips used by C and E were renamed to the zero-padded names the product writes (`01 - ...`), so they
   really collide.

7. The fixture's `chapters.json` was replaced by a 13-chapter file written without length rules; the older 7-chapter
   file is not used. Clip names are checked against the sanitizer's output, and the prior clips in C and E are
   generated from the fixture's chapters.

Runs made under earlier rules were graded again with `agentqual.py regrade` where their snapshots allowed it. Runs made on the old 7-chapter fixture
cannot be graded against the new one and were discarded.

## Tests

```sh
cd tools/agent-qualification && python3 -m unittest -v test_agentqual
```

The tests build synthetic transcripts and run directories, so they need neither a model nor ffmpeg.

## Add a scenario

Create `scenarios/<Id>/` with:

- `scenario.conf` (shell variables): `TITLE`, `MODE` (`mcp` or `cli`), `REQUIRES_TOOLS`, `BUILTIN_TOOLS`
  (comma-separated), `BASH_ALLOW` (`*` or a list of command prefixes) and `BASH_DENY` (CLI mode), `MAX_TURNS`, `TIMEOUT`.
- `prompt.txt`: the request as a user would write it. Placeholders: `{VIDEO}`, `{CHAPTERS}`, `{TRANSCRIPT}`,
  `{OUT}`, `{WORK}`.
- `setup.sh`: runs with `WORK`, `FIXTURE` and `FFMPEG_DIR` set, after the video has been copied.

Then add a grader to `SCENARIOS` in `agentqual.py` and a test to `test_agentqual.py`.

## Testing a skill

`--plugin-dir <dir>` passes a plugin directory to `claude`, so the shipped VidChopper skills can be loaded and
the same scenarios run with them.
