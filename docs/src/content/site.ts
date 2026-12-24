import currentRelease from "../../../packaging/releases/1.5.0.json";

export const repositoryUrl = "https://github.com/devin-thomas/vid-chopper";
export const releasesUrl = `${repositoryUrl}/releases`;
export const siteUrl = "https://vidchopper.app";
export const docsUrl = `${siteUrl}/docs`;
export const chapterFileSchemaUrl = `${siteUrl}/schemas/chapter-config/v1/schema.json`;
export const chapterFileSampleUrl = `${siteUrl}/samples/chapter-config/v1/chapter-config.json`;
export const releaseMetadataUrl = `${siteUrl}/releases/v1.5.0/manifest.json`;
export const agentSkillVersion = "1.4.2";
export const agentSkillUrl = `${siteUrl}/agents/vidchopper/SKILL.md`;
export const agentCliSkillUrl = `${siteUrl}/agents/vidchopper-cli/SKILL.md`;
export const agentMcpSkillUrl = `${siteUrl}/agents/vidchopper-mcp/SKILL.md`;
export const agentSkillPackageUrl = `${siteUrl}/agents/vidchopper-skills/v${agentSkillVersion}/vidchopper-skills.zip`;
export const agentOnboardingPrompt = `Read ${agentSkillUrl}, discover my local VidChopper installation, connect the appropriate interface, and use it to process my videos.`;
export const releaseVersion = "v1.5.0";
export const releasePageUrl = `${repositoryUrl}/releases/tag/${releaseVersion}`;
export const releaseZipUrl =
  "https://github.com/devin-thomas/vid-chopper/releases/download/v1.5.0/VidChopper-1.5.0-windows-x64.zip";
export const releaseMacDmgUrl =
  "https://github.com/devin-thomas/vid-chopper/releases/download/v1.5.0/VidChopper-1.5.0-macos-arm64.dmg";
export const releaseMacCliUrl =
  "https://github.com/devin-thomas/vid-chopper/releases/download/v1.5.0/VidChopper-1.5.0-macos-arm64-cli.tar.gz";
export const releaseLinuxDebUrl =
  "https://github.com/devin-thomas/vid-chopper/releases/download/v1.5.0/VidChopper-1.5.0-linux-x64.deb";
export const releaseLinuxAppImageUrl =
  "https://github.com/devin-thomas/vid-chopper/releases/download/v1.5.0/VidChopper-1.5.0-linux-x64.AppImage";
export const releaseLinuxCliUrl =
  "https://github.com/devin-thomas/vid-chopper/releases/download/v1.5.0/VidChopper-1.5.0-linux-x64-cli.tar.gz";

export const versionNumber = releaseVersion.slice(1);

/** A release record has no date until it is published. */
function longDate(date: string | null) {
  return new Intl.DateTimeFormat("en-US", { dateStyle: "long", timeZone: "America/Chicago" }).format(new Date(date ?? Date.now()));
}

export const releaseDate = longDate(currentRelease.publishedAt);

function sizeOf(url: string) {
  const asset = currentRelease.assets.find((candidate) => candidate.url === url);
  if (asset === undefined) throw new Error(`The release has no file at ${url}`);
  return `${(asset.size / 1e6).toFixed(1)} MB`;
}

export type SystemId = "windows" | "macos" | "linux";
export type Package = { system: SystemId; name: string; needs: string; href: string; size: string };

export const windowsPackage: Package = {
  system: "windows",
  name: "Windows",
  needs: "Windows 10 or 11, 64-bit",
  href: releaseZipUrl,
  size: sizeOf(releaseZipUrl),
};
export const macPackage: Package = {
  system: "macos",
  name: "Mac",
  needs: "Apple silicon, macOS 15 or newer",
  href: releaseMacDmgUrl,
  size: sizeOf(releaseMacDmgUrl),
};
export const macCommandLinePackage: Package = {
  system: "macos",
  name: "Mac command line",
  needs: "Only for the terminal and agents, without the app",
  href: releaseMacCliUrl,
  size: sizeOf(releaseMacCliUrl),
};
export const ubuntuPackage: Package = {
  system: "linux",
  name: "Ubuntu",
  needs: "Ubuntu 24.04 or 26.04, 64-bit Intel or AMD",
  href: releaseLinuxDebUrl,
  size: sizeOf(releaseLinuxDebUrl),
};
export const appImagePackage: Package = {
  system: "linux",
  name: "other Linux (AppImage)",
  needs: "The app only, for 64-bit Intel or AMD with glibc 2.38 or newer",
  href: releaseLinuxAppImageUrl,
  size: sizeOf(releaseLinuxAppImageUrl),
};
export const linuxCommandLinePackage: Package = {
  system: "linux",
  name: "Linux command line",
  needs: "Only for the terminal and agents, without the app",
  href: releaseLinuxCliUrl,
  size: sizeOf(releaseLinuxCliUrl),
};

/** A step with `ffmpeg` also says where else FFmpeg can come from. An `otherwise` step replaces the numbered ones. */
export type Step = { title: string; text: string; code?: string; ffmpeg?: true; otherwise?: true };

export const installSteps: Record<SystemId, readonly Step[]> = {
  windows: [
    {
      title: "Install FFmpeg",
      text: "VidChopper uses FFmpeg to read and cut video. Open Windows Terminal, paste this command and press Enter.",
      code: "winget install Gyan.FFmpeg",
      ffmpeg: true,
    },
    { title: "Unzip VidChopper", text: "Put the folder anywhere you like. There is no installer." },
    { title: "Open VidChopper.exe", text: "Drop a video on the window to start." },
  ],
  macos: [
    {
      title: "Install FFmpeg",
      text: "VidChopper uses FFmpeg to read and cut video. Open Terminal, paste this command and press Enter. It needs Homebrew.",
      code: "brew install ffmpeg",
      ffmpeg: true,
    },
    {
      title: "Drag VidChopper to Applications",
      text: "Open the downloaded disk image, then drag the icon across.",
    },
    {
      title: "Allow it the first time",
      text: "VidChopper isn’t notarized by Apple, so macOS stops it once. Try to open it, then go to System Settings, Privacy & Security, and choose Open Anyway.",
    },
  ],
  linux: [
    {
      title: "Install it on Ubuntu",
      text: "Open a terminal in the folder with the download and run this command. It installs FFmpeg too, which VidChopper uses to read and cut video.",
      code: `sudo apt install ./${releaseLinuxDebUrl.split("/").at(-1)}`,
    },
    { title: "Open VidChopper", text: "It’s in your applications menu. Drop a video on the window to start." },
    {
      title: "On other Linux systems, use the AppImage",
      text: "Install FFmpeg 6.1 or newer from your system’s packages. Then allow the AppImage to run, and open it.",
      code: `chmod +x ${releaseLinuxAppImageUrl.split("/").at(-1)}`,
      otherwise: true,
    },
  ],
};

export type GuideLink = { label: string; href: string };
export type GuideSection = {
  title: string;
  /** Draws the install steps for the reader's computer in place of the text. */
  install?: true;
  text?: readonly string[];
  steps?: readonly string[];
  points?: readonly string[];
  /** A command for Windows PowerShell. */
  command?: string;
  /** The same command for the Mac terminal. */
  macCommand?: string;
  /** The same command for a Linux terminal, where it differs from the Mac one. */
  linuxCommand?: string;
  links?: readonly GuideLink[];
};
export type Guide = {
  slug: string;
  path: string;
  title: string;
  summary: string;
  group: string;
  sections: readonly GuideSection[];
};

export const guideGroups = ["Using the app", "Chapter files", "Command line", "Agents"] as const;

export const docsGuideposts: readonly Guide[] = [
  {
    slug: "getting-started",
    path: "/docs/getting-started",
    title: "Getting started",
    summary: "Install VidChopper and FFmpeg, then export your first clips.",
    group: "Using the app",
    sections: [
      { title: "Install VidChopper and FFmpeg", install: true },
      {
        title: "Export your first clips",
        steps: [
          "Drop a video on the VidChopper window, or choose Open video.",
          "If the video has its own chapters, they appear in the list. If it doesn’t, you start with six equal ones.",
          "Select a chapter to see the two frames at its cut. Drag the cut on the filmstrip, or use the arrows beside the time to move it one frame at a time.",
          "Choose Export clips. The files go in a new folder next to the video.",
        ],
      },
      {
        title: "Check the command line",
        text: [
          "The command line, VidChopperCLI, comes with the app, except in the AppImage. This command checks that it runs. On Windows, change the folder to where you put VidChopper.",
        ],
        command: `& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" --version`,
        macCommand: "/Applications/VidChopper.app/Contents/MacOS/VidChopperCLI --version",
        linuxCommand: "vidchopper --version",
      },
      {
        title: "Get a shorter command on a Mac",
        text: [
          "Download the Mac command-line package and open Install CLI.command. It adds vidchopper and vidchopper-mcp for your account, without an administrator password.",
        ],
      },
      {
        title: "Work offline",
        text: ["VidChopper needs no account and no internet connection, and it sends no usage data."],
      },
    ],
  },
  {
    slug: "support-boundary",
    path: "/docs/support-boundary",
    title: "Supported systems",
    summary: "The computers, video types and FFmpeg versions VidChopper works with.",
    group: "Using the app",
    sections: [
      {
        title: "Computers",
        points: [
          "Windows 10 or 11, 64-bit. The download is a folder with the app, the command line and the agent server.",
          "Macs with Apple silicon and macOS 15 or newer. The disk image has all three, and a smaller download has only the command line and the agent server.",
          "Ubuntu 24.04 and 26.04 on 64-bit Intel or AMD. The package has the app, the command line and the agent server.",
          "Other Linux systems with glibc 2.38 or newer can use the AppImage, which has only the app, and the command-line download. We test them on Ubuntu.",
          "Intel Macs and Linux on ARM aren’t supported.",
        ],
      },
      {
        title: "Videos",
        points: [
          "The app, the command line and agents open MP4, MKV and MOV.",
          "The app also opens M4V, AVI and WebM, and saves their clips as MP4 unless you choose MKV.",
          "Clips from a MOV video stay MOV unless you choose another type.",
        ],
      },
      {
        title: "FFmpeg",
        points: [
          "You install FFmpeg yourself. Versions 6.1 through 9 work.",
          "VidChopper looks for ffmpeg and ffprobe in the usual places. If it can’t find them, choose their location in the app under File, Settings, FFmpeg.",
        ],
      },
      {
        title: "Graphics cards",
        text: [
          "VidChopper encodes with NVIDIA NVENC on Windows and Linux, and VideoToolbox on a Mac when they work. When they don’t, it uses x264, which runs on any computer.",
        ],
      },
      {
        title: "Agents",
        text: ["VidChopper can add itself to Claude Code, Claude Desktop and Codex."],
        links: [
          { label: "Full support table", href: `${repositoryUrl}/blob/main/docs/support-matrix.md` },
        ],
      },
    ],
  },
  {
    slug: "embedded-chapters",
    path: "/docs/embedded-chapters",
    title: "Chapters already in the video",
    summary: "Start from the chapters a video carries inside it.",
    group: "Using the app",
    sections: [
      {
        title: "In the app",
        text: [
          "Open the video. If it has chapters, they appear in the list and you can change them. To go back to them later, choose Edit, Use the video’s own chapters.",
        ],
      },
      {
        title: "On the command line",
        text: [
          "Add --embedded in place of a chapter file. If the video has no chapters, the command stops and says so.",
          "With --dry-run it prints the chapters and file names and writes nothing.",
        ],
        command: `& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" "C:\\Media\\source-with-chapters.mkv" --embedded --dry-run`,
        macCommand: "vidchopper ~/Movies/source-with-chapters.mkv --embedded --dry-run",
        linuxCommand: "vidchopper ~/Videos/source-with-chapters.mkv --embedded --dry-run",
      },
    ],
  },
  {
    slug: "chapterfiles",
    path: "/docs/chapterfiles",
    title: "Chapter file format",
    summary: "Keep chapter names and times in a JSON or YAML file.",
    group: "Chapter files",
    sections: [
      {
        title: "Open and save one in the app",
        text: [
          "Drop a chapter file on the window after you open the video, or choose File, Open a chapter file. File, Save chapter file writes the current chapters as JSON.",
          "The app takes only the chapters. Output settings in the file are for the command line.",
        ],
      },
      {
        title: "What goes in it",
        points: [
          "Each chapter has a name, a start and an end.",
          "Chapters are in order and don’t overlap.",
          "The file can also set the output folder, the file names and the encoder.",
          "A field VidChopper doesn’t know, an empty name or a wrong time is an error, so a typo can’t pass unnoticed.",
        ],
        links: [
          { label: "Example file", href: chapterFileSampleUrl },
          { label: "JSON schema", href: chapterFileSchemaUrl },
        ],
      },
    ],
  },
  {
    slug: "chapterbuilder",
    path: "/docs/chapterbuilder",
    title: "Files from ChapterBuilder",
    summary: "Use a ChapterBuilder export without changing it.",
    group: "Chapter files",
    sections: [
      {
        title: "Use the file",
        text: [
          "ChapterBuilder saves version 1 chapter files, which VidChopper reads as they are. Open the video, then drop the file on the window. On the command line, pass its path after the video.",
        ],
      },
      {
        title: "Check the video’s length",
        text: [
          "The chapters have to fit inside the video. If your copy of the video is shorter than the one the file was made for, VidChopper marks the chapters that run past the end.",
        ],
      },
    ],
  },
  {
    slug: "cli",
    path: "/docs/cli",
    title: "Commands and options",
    summary: "Run VidChopperCLI on a video and a chapter file.",
    group: "Command line",
    sections: [
      {
        title: "Export clips",
        text: [
          "Give the video first, then the chapter file. This example only shows the plan, because of --dry-run.",
        ],
        command: `& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" "C:\\Media\\source.mp4" "C:\\Media\\chapters.json" --dry-run`,
        macCommand: "vidchopper ~/Movies/source.mp4 ~/Movies/chapters.json --dry-run",
        linuxCommand: "vidchopper ~/Videos/source.mp4 ~/Videos/chapters.json --dry-run",
      },
      {
        title: "Good to know",
        points: [
          "Use a chapter file or --embedded, not both.",
          "--crf sets the quality for x264. --cq sets it for NVENC, and doesn’t choose NVENC by itself.",
          "Without --non-destructive, an export replaces files that have the same name.",
          "agent as the first word connects VidChopper to an agent app, and live works in the open window. If you have a folder with one of these names, write it as ./agent or ./live.",
          "--help lists every option of the version you have.",
        ],
      },
    ],
  },
  {
    slug: "safe-mode",
    path: "/docs/safe-mode",
    title: "Safe mode",
    summary: "Create new files only, with no questions asked.",
    group: "Command line",
    sections: [
      {
        title: "Turn it on",
        text: ["Add --non-destructive. It’s meant for scripts and agents, and works by hand too."],
        command: `& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" "C:\\Media\\talk.mp4" "C:\\Media\\talk.chapters.json" --non-destructive --dry-run --output-directory "C:\\Media\\talk-clips"
& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" "C:\\Media\\talk.mp4" "C:\\Media\\talk.chapters.json" --non-destructive --output-directory "C:\\Media\\talk-clips" --json`,
        macCommand: `vidchopper talk.mp4 talk.chapters.json --non-destructive --dry-run --output-directory talk-clips
vidchopper talk.mp4 talk.chapters.json --non-destructive --output-directory talk-clips --json`,
      },
      {
        title: "What it promises",
        points: [
          "It never replaces, skips or renames a file that exists, and never writes a settings file.",
          "It checks every file name before it starts. If one is taken, it stops and creates nothing.",
          "--overwrite, --force and -y are refused.",
        ],
      },
      {
        title: "Options",
        points: [
          "--output-directory chooses the folder for the clips.",
          "--execution-id names the run. The name appears in the file names of the run’s record.",
          "--json prints one result with every file, conflict and error.",
        ],
        links: [
          {
            label: "Every field and error code",
            href: `${repositoryUrl}/blob/main/docs/cli-safe-mode.md`,
          },
        ],
      },
    ],
  },
  {
    slug: "dry-run-and-export",
    path: "/docs/dry-run-and-export",
    title: "Preview an export",
    summary: "See every file name before anything is written.",
    group: "Command line",
    sections: [
      {
        title: "Run it twice",
        text: [
          "Add --dry-run to see the plan. Then run the same command without it.",
          "The plan lists the number of chapters, every file it would write and whether that file exists already.",
        ],
        command: `& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" chop "C:\\Media\\source.mp4" "C:\\Media\\chapters.json" --aggregate-json "C:\\Media\\source_chapters\\run-manifest.json" --dry-run
& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" chop "C:\\Media\\source.mp4" "C:\\Media\\chapters.json" --aggregate-json "C:\\Media\\source_chapters\\run-manifest.json"`,
        macCommand: `vidchopper chop source.mp4 chapters.json --aggregate-json source_chapters/run-manifest.json --dry-run
vidchopper chop source.mp4 chapters.json --aggregate-json source_chapters/run-manifest.json`,
      },
      {
        title: "Files that already exist",
        text: [
          "A plain export replaces them. Read the plan first, or add --non-destructive so that it stops instead.",
        ],
      },
    ],
  },
  {
    slug: "manifests",
    path: "/docs/manifests",
    title: "Check the results",
    summary: "Read the record that each export leaves.",
    group: "Command line",
    sections: [
      {
        title: "What the command prints",
        text: [
          "A full success ends with exported=N, failed=0, skipped=0, where N is the number of chapters.",
        ],
      },
      {
        title: "The record",
        points: [
          "Each export can save a JSON file, a CSV file or both next to the clips. They list every clip, its times and how it went.",
          "In the JSON file, jobStatus is success only when every clip was written.",
          "For several videos at once, --aggregate-json and --aggregate-csv save one summary of the whole run.",
        ],
      },
      {
        title: "In the app",
        text: [
          "Settings, Clips has a switch for each kind of list. Settings, Exporting can check the length of every finished clip.",
        ],
      },
    ],
  },
  {
    slug: "settings-and-failures",
    path: "/docs/settings-and-failures",
    title: "Settings and exit codes",
    summary: "Which setting wins, and what each code means.",
    group: "Command line",
    sections: [
      {
        title: "Which setting wins",
        text: ["The command line looks in these places and uses the first value it finds."],
        steps: [
          "The options you type",
          "The chapter file",
          "VidChopperCLI.ini, the command line’s own settings",
          "The app’s settings, only with --use-gui-config",
          "The built-in defaults",
        ],
      },
      {
        title: "Exit codes",
        points: [
          "0: everything worked.",
          "1: nothing was started, because an option, a file or a chapter was wrong.",
          "2: the export failed partway. Clips that were already finished are kept.",
          "3: FFmpeg or ffprobe is missing or can’t run.",
        ],
        links: [
          { label: "Settings file reference", href: `${repositoryUrl}/blob/main/docs/cli-settings.md` },
        ],
      },
    ],
  },
  {
    slug: "live-editing",
    path: "/docs/live-editing",
    title: "Work together in the window",
    summary: "Watch an agent edit chapters in your open window, and edit along with it.",
    group: "Agents",
    sections: [
      {
        title: "Start",
        steps: [
          "Connect your agent app once, with Help, Connect an agent.",
          "Open a video in VidChopper, or ask the agent to open it for you.",
          "Tell the agent what you want, for example: name the chapters in the open VidChopper window.",
        ],
      },
      {
        title: "While the agent works",
        points: [
          "Its name and last change are at the top of the window. The chapters it changed are marked in blue for a few seconds.",
          "The view moves to each change. It stays where you are once you click, scroll or type. Follow turns it back on.",
          "You can edit at the same time. If you change a chapter first, the agent’s edit to it is refused and it has to look again.",
          "Undo takes back a whole agent step.",
          "Stop disconnects agents from this window until you choose Allow agents.",
        ],
      },
      {
        title: "Exports",
        text: [
          "When an agent exports what the window shows, the export runs in the window. You see each clip’s progress, and it goes on if the agent’s session ends. It never replaces a file.",
        ],
      },
      {
        title: "Frames",
        text: [
          "An agent can look at the frames beside a cut to check its work. To save time and tokens, turn this off in Settings, Agents.",
        ],
      },
      {
        title: "From a terminal",
        text: [
          "The command line can do the same with live. This shows the open window’s chapters as JSON.",
        ],
        command: `& "C:\\Tools\\VidChopper\\VidChopperCLI.exe" live show`,
        macCommand: "vidchopper live show",
        links: [
          { label: "Every command, rule and error", href: `${repositoryUrl}/blob/main/docs/live-editing.md` },
        ],
      },
    ],
  },
  {
    slug: "agent-skills",
    path: "/docs/agent-skills",
    title: "Agent skills",
    summary: "Three skills that teach an agent to use VidChopper.",
    group: "Agents",
    sections: [
      {
        title: "Which one does what",
        points: [
          "vidchopper finds VidChopper on your computer, connects the agent and picks one of the other two.",
          "vidchopper-cli cuts a video from the command line in safe mode. It suits one video that you describe in full.",
          "vidchopper-mcp uses the MCP server. It suits several videos, chapters that still need work, and long exports.",
        ],
      },
      {
        title: "Get them",
        text: [
          "Every VidChopper download except the AppImage has a skills folder. Copy the three folders to where your agent looks for skills, or use the links here.",
        ],
        links: [
          { label: "All three skills (ZIP)", href: agentSkillPackageUrl },
          { label: "vidchopper", href: agentSkillUrl },
          { label: "vidchopper-cli", href: agentCliSkillUrl },
          { label: "vidchopper-mcp", href: agentMcpSkillUrl },
        ],
      },
    ],
  },
  {
    slug: "mcp-server",
    path: "/docs/mcp-server",
    title: "MCP server",
    summary: "Connect Claude Code, Claude Desktop or Codex.",
    group: "Agents",
    sections: [
      {
        title: "Connect from the app",
        steps: [
          "In VidChopper, choose Help, Connect an agent.",
          "Choose Register next to your agent app. VidChopper shows the exact change first.",
          "Confirm it, then start a new session in Claude Code or Codex. Quit and reopen Claude Desktop.",
        ],
      },
      {
        title: "Connect from a terminal",
        text: [
          "The first command shows what is installed. The second shows the change, and the third makes it. For another app, use claude-desktop or codex.",
        ],
        command: `& "C:\\Tools\\VidChopper\\VidChopperMCP.exe" agent status
& "C:\\Tools\\VidChopper\\VidChopperMCP.exe" agent register --client claude-code --dry-run
& "C:\\Tools\\VidChopper\\VidChopperMCP.exe" agent register --client claude-code`,
        macCommand: `vidchopper agent status
vidchopper agent register --client claude-code --dry-run
vidchopper agent register --client claude-code`,
      },
      {
        title: "What the agent can do",
        points: [
          "Edit the chapters in your open window while you watch.",
          "Look at the frames on both sides of a cut.",
          "Read a video’s length, frame rate and chapters.",
          "Make, check and save chapters.",
          "Preview an export, start it, follow it and cancel it.",
          "Check each finished clip against the plan.",
        ],
      },
      {
        title: "Disconnect it",
        text: [
          "Choose Remove in the same window, or run agent unregister. Only VidChopper’s own entry is removed.",
        ],
        links: [
          {
            label: "How connecting works",
            href: `${repositoryUrl}/blob/main/docs/agent-connection.md`,
          },
        ],
      },
    ],
  },
  {
    slug: "safety",
    path: "/docs/safety",
    title: "What agents can’t do",
    summary: "The limits on files, your open window and settings.",
    group: "Agents",
    sections: [
      {
        title: "Files",
        text: [
          "Through the MCP server or safe mode, an agent can only create new files. It can’t replace, rename or delete one.",
          "An agent that runs the plain command line without --non-destructive can replace clips. The VidChopper skills always use safe mode.",
        ],
      },
      {
        title: "Your open window",
        text: [
          "An agent can’t change a chapter that you changed after it last looked, and nothing changes while you drag a cut. Undo takes back a whole agent step, and Stop keeps agents out.",
          "It can’t close a video that has unsaved chapter edits, or change your own settings.",
        ],
      },
      {
        title: "Network",
        text: [
          "VidChopper opens no network port. Only programs that run under your account on the same computer can reach the window.",
          "What your agent app does with the names, times and frames it reads is up to that app. Frames can be turned off in Settings, Agents.",
        ],
      },
      {
        title: "Settings and installs",
        text: [
          "VidChopper never installs FFmpeg or changes your PATH. The skills tell the agent to leave installing to you.",
        ],
      },
    ],
  },
];

export type Release = {
  version: string;
  date: string;
  summary: string;
  changes: readonly string[];
};

export const releases: readonly Release[] = [
  {
    version: versionNumber,
    date: releaseDate,
    summary: "An agent can edit chapters in your open window while you watch and edit along.",
    changes: [
      "Each change an agent makes appears in the window at once, marked with the agent’s name.",
      "You can edit at the same time. An agent can’t write over a change it hasn’t seen, and one Undo takes back its whole step.",
      "Agents can look at the frames on both sides of a cut. You can turn that off.",
      "When an agent exports what the window shows, the export runs in the window and goes on if the agent leaves.",
      "The command line can work in the open window too, with live.",
      "The MCP server has 20 tools. start_export now uses the open window when it shows the same chapters.",
    ],
  },
  {
    version: "1.5.0",
    date: "December 22, 2026",
    summary: "VidChopper runs on Linux, and has a new app window that shows both sides of every cut.",
    changes: [
      "Downloads for Linux: a package for Ubuntu 24.04 and 26.04, an AppImage and a command-line archive.",
      "See the last frame of one chapter next to the first frame of the next. Drag the cut, move it one frame at a time or type a time.",
      "Undo any edit, and drop a video or a chapter file on the window.",
      "Follow each clip as it exports. If an export stops, export only the clips that are left.",
      "Existing clips are one question, asked before the export starts.",
      "Settings in plain words.",
      "The app uses an NVIDIA graphics card on Windows and Linux when there is one.",
      "Stopping the command line also stops FFmpeg, and a failed export says why.",
    ],
  },
  {
    version: "1.4.0",
    date: "December 5, 2026",
    summary: "Agents can now use VidChopper on your computer.",
    changes: [
      "An MCP server with 13 tools to read videos, plan clips, export and check them. None of them can replace or delete a file.",
      "A safe command-line mode, --non-destructive, that only creates new files.",
      "Three agent skills in every download.",
      "A setup screen in the app that connects Claude Code, Claude Desktop and Codex.",
    ],
  },
  {
    version: "1.2.0",
    date: "September 4, 2026",
    summary: "First version for Macs with Apple silicon, as a disk image and a separate command-line download.",
    changes: [],
  },
  {
    version: "1.1.0",
    date: "August 11, 2026",
    summary: "The app and the command line share one export engine.",
    changes: [],
  },
];
