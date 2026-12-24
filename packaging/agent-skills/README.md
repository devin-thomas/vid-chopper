# VidChopper agent skills

This package holds the three VidChopper skills for VidChopper 2.0.0. Each is a folder with a `SKILL.md` and
works on its own.

| Folder | Use it to |
| --- | --- |
| `vidchopper` | Connect an agent to the VidChopper on this computer and choose between the command line and MCP. Start here. |
| `vidchopper-cli` | Cut a video into chapter clips with `VidChopperCLI --non-destructive`. |
| `vidchopper-mcp` | Cut videos through the VidChopper MCP server tools, with background exports. |

The last two can also edit chapters in the VidChopper window you have open, while you watch.

VidChopper runs on your computer. It needs no account and no internet connection.

## Install

Copy the three folders (not this README) into the skills folder your agent reads.

| Agent | Folder for all your projects | Folder for one project |
| --- | --- | --- |
| Claude Code | `~/.claude/skills/` | `.claude/skills/` in the project |
| Codex | `~/.agents/skills/` | `.agents/skills/` in the project |
| Another Agent Skills client | the client's user skills folder | `.agents/skills/` in the project |

For example, on macOS or Linux with Claude Code:

```sh
unzip vidchopper-skills.zip -d /tmp/vidchopper-skills
cp -R /tmp/vidchopper-skills/vidchopper* ~/.claude/skills/
```

On Windows with PowerShell:

```powershell
Expand-Archive vidchopper-skills.zip -DestinationPath "$env:TEMP\vidchopper-skills"
Copy-Item "$env:TEMP\vidchopper-skills\vidchopper*" "$env:USERPROFILE\.claude\skills\" -Recurse
```

The VidChopper app and standalone downloads include the same three folders next to the programs. Use the copy
that came with your installed version when you have it. Then start a new agent session and say "Connect to
VidChopper."

## Check the download

`manifest.json` in this package lists the SHA-256 of every file and of each skill archive. A matching digest shows
the download is intact. It does not show who published it.

## One skill at a time

Each skill is also hosted alone, with its own manifest, at `https://vidchopper.app/agents/<skill>/SKILL.md` and
`https://vidchopper.app/agents/<skill>/manifest.json`. Installing only `vidchopper-cli` or only `vidchopper-mcp`
works; the `vidchopper` skill adds connecting and choosing between them. Releases before 1.4.0 keep their own
unchanged skill files under `https://vidchopper.app/agents/vidchopper-cli/v1.2.0/`.
