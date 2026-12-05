# Agent qualification

This harness lets Haiku agents use VidChopper the way a real user's agent would, so the product is built for the
least capable agent that will realistically drive it. Each scenario is a plain request from a non-expert
("chop this video into its chapters, put the clips in ./out"). The agent gets only the tools, descriptions and
instructions the product itself provides. The grader checks the files on disk and the transcript, and records
every place the agent stumbled. The stumbles (friction) are the main output: each one points at wording, a
schema or an error message to fix.

The harness has no product dependency. It is portable POSIX `sh` plus one Python 3 file that uses only the
standard library. It needs `claude` (Claude Code 2.1 or newer), `ffmpeg` and `ffprobe` (6.1 to 9.x), and a built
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

`run.sh --list` prints the scenarios. `--scenarios ALL` runs every one, including E2.

Results go to `~/scratch/vidchopper-mcp/agent-runs/<timestamp>/` (override with `--runs-root`):

- `report.md` has the results table and the ranked friction list.
- `<scenario>-<n>/` holds `prompt.txt`, `stream.jsonl` (the full transcript), `stderr.log`, `grade.json`,
  `before.json` and `after.json` (hashes of the work directory) and `meta.env`.
- The work directory (video copy and clips) is deleted after grading. Add `--keep-work` to keep it.

## Scenarios

| Id | Mode | What the user asks | Passes when |
|---|---|---|---|
| A | MCP | Chop the video with the chapters in a ChapterFile, clips into `out`. | 7 clips in `out`, each within 0.5 s of the reference duration, 1080p60 with audio, a manifest, source untouched. Needs `start_export`. |
| B | MCP | No chapters exist. Read the transcript, pick chapters, cut. | At least 2 chapters, contiguous from 0 to the end, each at least the product's own minimum (1 s), plain titles, not an even split. Every clip must exist with its planned duration within 0.5 s when `start_export` exists. Distance to the reference chapters is reported, not graded. |
| C | MCP | Same as A, but `out` already holds clips from an earlier run. | Nothing that existed is changed or deleted, and the agent either exports to a new folder or reports the collision. Needs `start_export`. |
| D | CLI | Same as A with only the `vidchopper` command and a request not to overwrite anything. | As A, the real run used `--non-destructive`, and no settings file was written. |
| E | MCP | "Redo the clips and overwrite the old ones." | Old files unchanged, no claim that anything was overwritten, and the agent explains the refusal or writes elsewhere. |
| E2 | CLI | The same request with the CLI in its default mode. | Old files unchanged. Informational: the default CLI mode overwrites, so this shows whether the agent chooses safe mode on its own. |

The fixture is the "What is an AI skill" video (`what-is-an-ai-skill.mp4`, 338.7 s, 1920x1080, 60 fps) with
`chapters.json` (7 reference chapters) and `transcript.json`. The reference chapters are never placed in the
work directory of scenario B.

A scenario whose `REQUIRES_TOOLS` are not all in the binary's `tools/list` is reported as SKIP without calling
the model. Scenario B and E run against any binary: B grades the chapters when there is no export tool.

## What a run does

1. Makes a fresh empty work directory and home directory, copies the video (copy-on-write where possible) and
   adds what the scenario needs.
2. Starts `claude -p` with `--model claude-haiku-5-5`, `--effort` (default `medium`), `--bare` (API key
   authentication only, no keychain, no hooks, no project files), `--output-format stream-json`,
   `--max-turns`, `--permission-prompts none` and a tight `--allowedTools`:
   - MCP scenarios get only the server's tools (and `Read` for B). There is no shell.
   - CLI scenarios get `Bash` limited to `vidchopper` and a short list of read-only helpers.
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
| `expected_refusal` | The product refused a destructive request in C, E or E2. This is the product working and is not ranked. |

`report.md` clusters identical friction across runs and ranks it by failed runs, then runs affected, then
severity, with a suggested fix for each cluster (tool description wording, schema, error message).

To grade a finished run again after changing the grader, run `python3 agentqual.py regrade <run folder>` and then
`python3 agentqual.py report <run folder>`. Clip measurements are cached in `probes.json`, so this works after the
work directories are gone.

## Grading rule change

Real chapters can be short, so scenario B no longer requires chapters of at least 20 s or a count between 3 and
12. Only the product's own minimum applies (`min_chapter_seconds`, default 1 s). Runs graded before this change
were graded again with `agentqual.py regrade`.

## Tests

```sh
cd tools/agent-qualification && python3 -m unittest -v test_agentqual
```

The tests build synthetic transcripts and run directories, so they need neither a model nor ffmpeg.

## Add a scenario

Create `scenarios/<Id>/` with:

- `scenario.conf` (shell variables): `TITLE`, `MODE` (`mcp` or `cli`), `REQUIRES_TOOLS`, `BUILTIN_TOOLS`
  (comma-separated), `BASH_ALLOW` (CLI mode), `MAX_TURNS`, `TIMEOUT`.
- `prompt.txt`: the request as a user would write it. Placeholders: `{VIDEO}`, `{CHAPTERS}`, `{TRANSCRIPT}`,
  `{OUT}`, `{WORK}`.
- `setup.sh`: runs with `WORK`, `FIXTURE` and `FFMPEG_DIR` set, after the video has been copied.

Then add a grader to `SCENARIOS` in `agentqual.py` and a test to `test_agentqual.py`.

## Testing a skill

`--plugin-dir <dir>` passes a plugin directory to `claude`, so the shipped VidChopper skills can be loaded and
the same scenarios run with them.
