export const repositoryUrl = "https://github.com/devin-thomas/vid-chopper";
export const releasesUrl = `${repositoryUrl}/releases`;
export const siteUrl = "https://vidchopper.app";
export const docsUrl = `${siteUrl}/docs`;
export const chapterFileSchemaUrl = `${siteUrl}/schemas/chapter-config/v1/schema.json`;
export const chapterFileSampleUrl = `${siteUrl}/samples/chapter-config/v1/chapter-config.json`;
export const releaseMetadataUrl = `${siteUrl}/releases/v1.4.0/manifest.json`;
export const agentSkillVersion = "1.4.0";
export const agentSkillUrl = `${siteUrl}/agents/vidchopper/SKILL.md`;
export const agentCliSkillUrl = `${siteUrl}/agents/vidchopper-cli/SKILL.md`;
export const agentMcpSkillUrl = `${siteUrl}/agents/vidchopper-mcp/SKILL.md`;
export const agentSkillPackageUrl = `${siteUrl}/agents/vidchopper-skills/v${agentSkillVersion}/vidchopper-skills.zip`;
export const agentOnboardingPrompt = `Read ${agentSkillUrl}, discover my local VidChopper installation, connect the appropriate interface, and use it to process my videos.`;
export const releaseVersion = "v1.4.0";
export const releasePageUrl = `${repositoryUrl}/releases/tag/${releaseVersion}`;
export const releaseZipUrl =
  "https://github.com/devin-thomas/vid-chopper/releases/download/v1.4.0/VidChopper-1.4.0-windows-x64.zip";
export const releaseMacDmgUrl =
  "https://github.com/devin-thomas/vid-chopper/releases/download/v1.4.0/VidChopper-1.4.0-macos-arm64.dmg";
export const releaseMacCliUrl =
  "https://github.com/devin-thomas/vid-chopper/releases/download/v1.4.0/VidChopper-1.4.0-macos-arm64-cli.tar.gz";

export const docsLinks = [
  {
    title: "ChapterFile schema",
    description:
      "Version 1 machine-readable JSON Schema for ChapterFiles consumed by the released CLI.",
    href: chapterFileSchemaUrl,
  },
  {
    title: "Safe ChapterFile sample",
    description:
      "A versioned JSON sample with deterministic sibling output naming and explicit chapter ranges.",
    href: chapterFileSampleUrl,
  },
  {
    title: "VidChopper agent skills",
    description:
      "Three first-party skills: connect an agent, cut videos from the command line, or cut them through MCP.",
    href: `${docsUrl}/agent-skills`,
  },
  {
    title: "vidchopper agent skill",
    description:
      "The skill to start from: it connects an agent to the local install and chooses the command line or MCP.",
    href: agentSkillUrl,
  },
  {
    title: "CLI safe mode reference",
    description:
      "Every safe mode flag, collision reason, exit code, error code and field of the --json result.",
    href: `${repositoryUrl}/blob/main/docs/cli-safe-mode.md`,
  },
  {
    title: "Agent connection reference",
    description:
      "How the agent command finds an install, what it writes for Claude Code, Claude Desktop and Codex, and the install manifest.",
    href: `${repositoryUrl}/blob/main/docs/agent-connection.md`,
  },
  {
    title: "1.4.0 support matrix",
    description:
      "Windows 10/11 x64 and Apple Silicon macOS end-user support, with Linux remaining source/CI only.",
    href: `${repositoryUrl}/blob/main/docs/support-matrix.md`,
  },
  {
    title: "1.4.0 release evidence",
    description:
      "Candidate identity, package hashes, the checks that ran on each machine, and the agent qualification runs.",
    href: `${repositoryUrl}/blob/main/docs/1.4.0-release-evidence.md`,
  },
  {
    title: "Release metadata",
    description:
      "Version, source commit, package URLs, sizes, checksums, and schema compatibility for v1.4.0.",
    href: releaseMetadataUrl,
  },
  {
    title: "Repository source docs",
    description:
      "Detailed settings, schema, verification, architecture, and future-agent evidence in source control.",
    href: `${repositoryUrl}/tree/main/docs`,
  },
] as const;

export const releaseFacts = [
  { label: "Version", value: releaseVersion },
  { label: "Platforms", value: "Windows x64 + Apple Silicon Mac" },
  { label: "Packages", value: "Windows ZIP + Mac DMG/CLI" },
  { label: "Runtime", value: "Qt bundled; FFmpeg external" },
] as const;

export const workflowSteps = [
  {
    title: "Import a source video",
    text: "Probe a local file with ffprobe and start from embedded chapters or a generated starter layout.",
  },
  {
    title: "Edit exact chapter ranges",
    text: "Rename, retime, and inspect chapters in a dense desktop workflow built for long-form media cleanup.",
  },
  {
    title: "Export clean clips",
    text: "Run sequential ffmpeg exports with GPU-aware defaults, progress visibility, and explicit output control.",
  },
] as const;

export const releaseHighlights = [
  "Windows 10/11 x64 ZIP and Apple Silicon macOS DMG, with a standalone Mac command-line archive",
  "A native MCP server, VidChopperMCP, with 13 tools for local agents: create-only exports that cannot overwrite or delete a file",
  "A safe command-line mode, --non-destructive, that never replaces, skips or renames anything that exists",
  "Three agent skills in every package, and an optional MCP setup screen in the desktop app",
  "Explicit JSON/YAML ChapterFiles, dry-run planning, exports, and manifests",
  "Exact Windows and Mac packages checked, byte for byte, before publication",
] as const;

export const releaseChecklist = [
  "Choose the Windows ZIP, the Apple Silicon macOS DMG or the standalone Mac CLI archive from the current GitHub release.",
  "Extract the Windows folder, or open the DMG and drag VidChopper to Applications.",
  "Install ffmpeg and ffprobe separately, or set their paths in Advanced Settings.",
  "Launch VidChopper and export from the native desktop workflow.",
  "To let a local agent cut videos, open Advanced > MCP Setup... or run VidChopperCLI agent status.",
] as const;

export const previousReleases = [
  {
    version: "v1.2.0",
    date: "Windows and Apple Silicon Mac stable",
    note: "First Apple Silicon macOS release, with the DMG and a standalone CLI archive.",
  },
  {
    version: "v1.1.0",
    date: "Windows stable",
    note: "Windows release with the shared Unix foundation.",
  },
  {
    version: "v0.3.0-beta",
    date: "Portable CLI beta",
    note: "First portable GUI and Qt-free CLI package.",
  },
  {
    version: "v0.2.0-alpha",
    date: "Desktop alpha",
    note: "Portable Qt workflow and Pages release portal.",
  },
  {
    version: "v0.1.1-alpha",
    date: "Alpha maintenance",
    note: "Early portable-package corrections.",
  },
  {
    version: "v0.1.0-alpha",
    date: "Initial alpha release",
    note: "First portable GitHub prerelease.",
  },
] as const;

export const changelogEntries = [
  {
    title: "An MCP server for local agents",
    detail:
      "VidChopperMCP is a native stdio server with 13 tools: probe, check chapters, plan, export in the background, follow, cancel and verify. It opens no network port, and no tool can overwrite or delete a file.",
    tag: "MCP",
  },
  {
    title: "A command line that never overwrites",
    detail:
      "--non-destructive creates new files only, reports an occupied path with its exact location before any work starts, and never writes the settings file. Without the flag the command line behaves as in 1.2.0.",
    tag: "CLI",
  },
  {
    title: "Three agent skills",
    detail:
      "vidchopper connects an agent and chooses between the command line and MCP, vidchopper-cli runs safe-mode exports, and vidchopper-mcp uses the server tools. They ship in every package and are hosted on this site.",
    tag: "Agents",
  },
  {
    title: "One shared engine",
    detail:
      "The desktop app and CLI now share process execution, probing, planning, export, progress, verification, and manifests.",
    tag: "CLI",
  },
  {
    title: "Proven portable package",
    detail:
      "Clean runners test the exact Windows and Mac candidates before protected stable publication.",
    tag: "Release",
  },
  {
    title: "Native Apple Silicon release",
    detail:
      "The Mac DMG and standalone CLI support macOS 15+ arm64 with native settings and VideoToolbox-aware defaults.",
    tag: "macOS",
  },
  {
    title: "Responsive desktop shell",
    detail:
      "GPU detection no longer blocks startup, logs remain bounded, and the existing visual workflow is preserved.",
    tag: "Desktop",
  },
] as const;

export const keyFeatures = [
  {
    title: "Chapter-aware import",
    detail:
      "Start from embedded metadata when it exists, or seed a clean six-part layout when it does not.",
  },
  {
    title: "Timestamp editing",
    detail:
      "Work in millisecond or frame-based time displays while keeping the chapter plan internally consistent.",
  },
  {
    title: "Advanced export control",
    detail:
      "Tune naming, container, encoder, seek mode, audio handling, manifest output, and overwrite behavior.",
  },
  {
    title: "GPU-aware defaults",
    detail:
      "Prefer HEVC NVENC on Windows or VideoToolbox on Apple Silicon when supported, then fall back to x264.",
  },
  {
    title: "Safe command line",
    detail:
      "VidChopperCLI --non-destructive creates new files only and reports any path that is already taken before it starts.",
  },
  {
    title: "MCP server for agents",
    detail:
      "VidChopperMCP gives Claude Code, Claude Desktop and Codex 13 local tools to probe, plan, export and verify, with no network port.",
  },
] as const;

export const roadmap = [
  { item: "Desktop feature round through v0.2.0-alpha", status: "Shipped" },
  {
    item: "Complete Qt-free CLI and safety gates for v0.3.0-beta",
    status: "Shipped",
  },
  {
    item: "Verify the ChapterBuilder companion contract end to end",
    status: "Shipped",
  },
  {
    item: "Converge GUI and CLI on one shared engine for stable v1.1.0",
    status: "Shipped",
  },
  {
    item: "Ship cumulative Windows and Apple Silicon macOS v1.2.0",
    status: "Shipped",
  },
  {
    item: "Ship the MCP server, the safe command-line mode and three agent skills in v1.4.0",
    status: "Shipped",
  },
] as const;

export const docsGuideposts = [
  {
    slug: "getting-started",
    path: "/docs/getting-started",
    title: "Getting started",
    summary:
      "Install the Windows or Apple Silicon Mac package and verify local tools before reading or changing user media.",
    points: [
      "Use the v1.4.0 Windows x64 ZIP, the Apple Silicon macOS DMG or the standalone Mac CLI archive from the stable GitHub release.",
      "Every package holds the command line (VidChopperCLI) and the MCP server (VidChopperMCP); the Windows ZIP and the DMG also hold the desktop app. ffmpeg and ffprobe are installed or configured separately.",
      "On a Mac, Install CLI.command in the standalone archive installs ~/.local/bin/vidchopper and ~/.local/bin/vidchopper-mcp without sudo.",
      "Keep the source video, ChapterFile, manifests, and clips local. The documentation site never receives them.",
    ],
    command: `& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" --version
ffmpeg -version
ffprobe -version`,
  },
  {
    slug: "agent-skills",
    path: "/docs/agent-skills",
    title: "Agent skills",
    summary:
      "Three skills for agents. Each works on its own, runs on your computer, and keeps media, paths, and clips local.",
    points: [
      "vidchopper connects an agent to the local VidChopper and chooses the command line or MCP.",
      "vidchopper-cli cuts a video with VidChopperCLI --non-destructive, which only creates new files and needs no confirmation.",
      "vidchopper-mcp cuts videos through the VidChopper MCP tools and follows each export in the background until it ends.",
      "The command line suits a simple one-shot cut you describe fully. MCP suits structured or interactive work: chapters still to make or check, several videos, progress, and cancelling. Naming an interface always wins.",
      "The three skills ship with VidChopper 1.4.0 and are also hosted one by one, with a manifest of SHA-256 digests, and as one package.",
      "VidChopper 1.2.0 keeps its own unchanged skill, which never receives the safe-mode flags.",
    ],
    links: [
      { label: "Open the vidchopper skill", href: agentSkillUrl },
      { label: "Open the vidchopper-cli skill", href: agentCliSkillUrl },
      { label: "Open the vidchopper-mcp skill", href: agentMcpSkillUrl },
      { label: "Download all three skills", href: agentSkillPackageUrl },
      {
        label: "Open the unchanged 1.2.0 skill",
        href: `${siteUrl}/agents/vidchopper-cli/v1.2.0/SKILL.md`,
      },
    ],
  },
  {
    slug: "support-boundary",
    path: "/docs/support-boundary",
    title: "1.4.0 support boundary",
    summary:
      "Windows x64 and Apple Silicon macOS are supported end-user platforms; Linux remains source/CI compatible only.",
    points: [
      "Windows 10/11 x64 ships as a portable ZIP with the GUI, the CLI and the MCP server.",
      "Apple Silicon macOS 15+ ships as a DMG with all three, plus a standalone archive with the CLI and the MCP server; Intel Macs are not qualified.",
      "Linux source builds and CI results do not create a public Linux package or end-user support claim.",
      "FFmpeg and ffprobe remain external and are validated from 6.1 through major 9.x; Auto hardware failure falls back to x264 before export.",
      "There are no ffmpeg or ffprobe CLI flags; run --help on the packaged binary and use the settings documentation.",
      "Agent registration covers Claude Code, Claude Desktop and Codex.",
    ],
    links: [
      {
        label: "Open the support matrix",
        href: `${repositoryUrl}/blob/main/docs/support-matrix.md`,
      },
      {
        label: "Open the 1.4.0 release evidence",
        href: `${repositoryUrl}/blob/main/docs/1.4.0-release-evidence.md`,
      },
    ],
  },
  {
    slug: "cli",
    path: "/docs/cli",
    title: "CLI invocation",
    summary:
      "Pass explicit local paths and select exactly one chapter source. Direct and chop forms share the same released behavior.",
    points: [
      "A ChapterFile path and --embedded are mutually exclusive.",
      "Use --crf unless the effective plan selects NVENC; --cq alone does not select it.",
      "Add --non-destructive when an agent or a script runs the export. Safe mode has its own page.",
      "The word agent as the first argument selects the agent command, which connects VidChopper's MCP server to an agent client.",
      "Run --help on the packaged binary when a command or flag is uncertain.",
    ],
    command: `& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" "C:\\Media\\source.mp4" "C:\\Media\\chapters.json" --dry-run`,
  },
  {
    slug: "safe-mode",
    path: "/docs/safe-mode",
    title: "Safe mode",
    summary:
      "--non-destructive runs the CLI for agents and scripts: it creates new files only and never asks for confirmation.",
    points: [
      "Nothing that exists is overwritten, replaced, skipped or renamed, and no settings file is written, even by a real run.",
      "Every output path is checked before FFmpeg starts. A path that is already taken stops the run with exit 1 and nothing is created.",
      "--output-directory sends clips and manifests to a folder of your choice. --execution-id names the run, and each manifest file name contains it.",
      "--json prints one JSON result with every planned or created path, collision and error code.",
      "Exit 0 is done, 1 is rejected before any work, 2 is a failure after work started (finished clips are kept and listed), and 3 is FFmpeg or ffprobe missing.",
      "--overwrite, --force, -y and the other options that ask for the opposite are rejected. Without --non-destructive the CLI behaves as in 1.2.0.",
    ],
    command: `& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" "C:\\Media\\talk.mp4" "C:\\Media\\talk.chapters.json" --non-destructive --dry-run --output-directory "C:\\Media\\talk-clips"
& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" "C:\\Media\\talk.mp4" "C:\\Media\\talk.chapters.json" --non-destructive --output-directory "C:\\Media\\talk-clips" --json`,
    links: [
      {
        label: "Open the safe mode reference",
        href: `${repositoryUrl}/blob/main/docs/cli-safe-mode.md`,
      },
    ],
  },
  {
    slug: "mcp-server",
    path: "/docs/mcp-server",
    title: "MCP server",
    summary:
      "VidChopperMCP is a local stdio MCP server. It opens no network port, and no tool can overwrite or delete a file.",
    points: [
      "Inspect: get_capabilities (call it first), probe_video, read_chapter_file.",
      "Chapters: generate_chapters, validate_chapters, and save_chapter_file, which writes a new ChapterFile only.",
      "Export: plan_export previews every path, start_export runs in the background, and list_export_jobs, get_export_status, cancel_export and get_export_result follow it.",
      "Check: verify_outputs probes each finished clip again and compares its length with the plan.",
      "agent register --client claude-code, claude-desktop or codex adds one vidchopper entry for the current user after the server passes a start-up check. Add --dry-run to see the exact change first.",
      "Open a new session afterwards, or quit and reopen Claude Desktop. agent unregister removes only VidChopper's entry.",
      "The desktop app's Advanced > MCP Setup... screen does the same with a preview of each change.",
    ],
    command: `& "C:\\Tools\\VidChopper\\VidChopperMCP.exe" agent status
& "C:\\Tools\\VidChopper\\VidChopperMCP.exe" agent register --client claude-code --dry-run
& "C:\\Tools\\VidChopper\\VidChopperMCP.exe" agent register --client claude-code`,
    links: [
      {
        label: "Open the agent connection reference",
        href: `${repositoryUrl}/blob/main/docs/agent-connection.md`,
      },
    ],
  },
  {
    slug: "chapterfiles",
    path: "/docs/chapterfiles",
    title: "ChapterFiles",
    summary:
      "JSON and YAML use schema version 1 with ordered, non-overlapping chapter ranges and optional output/encoder overrides.",
    points: [
      "Validate against the canonical version 1 schema before dry-run, then let the CLI apply timeline validation.",
      "The published sample writes to the deterministic %source%_chapters sibling folder.",
      "Unknown fields, empty names, invalid timestamps, overlaps, and end-before-start ranges are errors.",
    ],
    links: [
      { label: "Open schema", href: chapterFileSchemaUrl },
      { label: "Open JSON sample", href: chapterFileSampleUrl },
    ],
  },
  {
    slug: "embedded-chapters",
    path: "/docs/embedded-chapters",
    title: "Embedded chapters",
    summary:
      "Select embedded metadata explicitly and inspect the resulting plan before any export.",
    points: [
      "Use --embedded only when ffprobe reports a usable embedded chapter set.",
      "If embedded chapters are absent, the CLI stops and reports the explicit ChapterFile alternative.",
      "Dry-run prints provenance, planned output names, and collisions without writing settings or output files.",
    ],
    command: `& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" "C:\\Media\\source-with-chapters.mkv" --embedded --dry-run`,
  },
  {
    slug: "chapterbuilder",
    path: "/docs/chapterbuilder",
    title: "ChapterBuilder handoff",
    summary:
      "Use ChapterBuilder's version 1 JSON output directly; do not translate it into a new format or invent integration flags.",
    points: [
      "The release gate accepts the byte-identical 16-chapter TNS 2XKO #36 fixture without edits.",
      "Keep downloaded VODs and generated clips outside the repository and off remote services.",
      "Confirm the source duration covers every ChapterBuilder range before export.",
    ],
  },
  {
    slug: "dry-run-and-export",
    path: "/docs/dry-run-and-export",
    title: "Dry-run and confirmed export",
    summary:
      "Treat dry-run as a read-only plan and export as a separate consequential action that needs explicit confirmation.",
    points: [
      "Require exit code 0, Planned chapters: N, exact destination paths, and Existing output: no before an automatic handoff.",
      "Without --non-destructive the CLI overwrites by default. List every collision and obtain explicit approval, or use safe mode, which refuses any taken path.",
      "Immediately recheck every planned path after approval. If a path appeared or changed, stop and re-gate.",
      "Run the identical command without --dry-run only after the review is accepted.",
    ],
    command: `& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" chop "C:\\Media\\source.mp4" "C:\\Media\\chapters.json" --aggregate-json "C:\\Media\\source_chapters\\run-manifest.json" --dry-run
& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" chop "C:\\Media\\source.mp4" "C:\\Media\\chapters.json" --aggregate-json "C:\\Media\\source_chapters\\run-manifest.json"`,
  },
  {
    slug: "manifests",
    path: "/docs/manifests",
    title: "Manifest verification",
    summary:
      "Exit code zero is necessary but not sufficient: verify the reported files and machine-readable job state.",
    points: [
      "The CLI prints Summary: exported=N, failed=0, skipped=0 for a fully successful run.",
      "Each job manifest must report jobStatus: success and every segment processState: success.",
      "Match segment count and output-file count to the dry-run chapter count, then probe every clip.",
      "Aggregate JSON/CSV manifests are optional run-level summaries; a write failure makes the run nonzero.",
    ],
  },
  {
    slug: "settings-and-failures",
    path: "/docs/settings-and-failures",
    title: "Settings and failures",
    summary:
      "CLI flags win over ChapterFile, CLI settings, optional GUI import, and built-in defaults; failures stay actionable.",
    points: [
      "Dry-runs and safe mode never create VidChopperCLI.ini. A normal run may create it beside the executable.",
      "Exit 1 is usage or validation, exit 2 is export/manifest failure, and exit 3 is probe/tool startup failure.",
      "After exit 2, verify and report individually preserved successful clips but withhold overall success.",
      "Do not retry with guessed paths, changed settings, or unsupported flags.",
    ],
  },
  {
    slug: "safety",
    path: "/docs/safety",
    title: "Safety boundaries",
    summary:
      "Local inspection is read-only by default; overwrite, install, upload, publish, spend, and external-system changes remain human gates.",
    points: [
      "Agents should export with --non-destructive or through the MCP server; both create new files only.",
      "Never upload source media, ChapterFiles, private paths, manifests, or clips merely to make an agent workflow easier.",
      "Ask before downloads, installations, PATH edits, settings changes, exports with collisions, or external publication.",
      "A broad instruction does not authorize unlisted paths or a new class of consequential action.",
      "Report exact local output locations and bounded error context without leaking private data into remote logs.",
    ],
  },
] as const;

export const docsQuickLinks = [
  { label: "ChapterFile schema", href: chapterFileSchemaUrl },
  { label: "JSON sample", href: chapterFileSampleUrl },
  { label: "Release metadata", href: releaseMetadataUrl },
  { label: "GitHub release", href: `${releasesUrl}/tag/${releaseVersion}` },
] as const;
