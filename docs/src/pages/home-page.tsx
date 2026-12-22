import { type ReactNode, useEffect } from "react";
import appAgents from "../assets/app-agents.webp";
import appCutClose from "../assets/app-cut-close.webp";
import appCut from "../assets/app-cut.webp";
import appExisting from "../assets/app-existing.webp";
import appExportClose from "../assets/app-export-close.webp";
import appExport from "../assets/app-export.webp";
import { AgentOnboarding } from "../components/agent-onboarding";
import { TryACut } from "../components/try-a-cut";
import { AppPicture, DownloadButtons, FactList, inlineLink, wrap } from "../components/ui";
import { repositoryUrl } from "../content/site";
import { cn } from "../lib/cn";
import { scrollSectionIntoView } from "../lib/dom-safety";
import { SiteLink, useSiteSearchParams } from "../router";

const sectionHeading = "text-2xl font-semibold tracking-[-0.015em] text-balance";
const sideBySide = "grid gap-6 md:grid-cols-[minmax(0,5fr)_minmax(0,8fr)] md:gap-12";

const uses: readonly { title: string; text: string; picture: ReactNode }[] = [
  {
    title: "See both sides of every cut",
    text: "VidChopper shows the last frame of one chapter next to the first frame of the next. Drag the cut, step through frames until it’s right, or type a time.",
    picture: (
      <AppPicture
        src={appCut}
        close={appCutClose}
        alt="VidChopper with a filmstrip, a chapter list and the two frames on either side of a cut"
        width={2213}
        height={1425}
      />
    ),
  },
  {
    title: "Follow the export clip by clip",
    text: "Every chapter becomes its own numbered file. If an export stops, the finished clips stay saved and you can export only the rest.",
    picture: (
      <AppPicture
        src={appExport}
        close={appExportClose}
        alt="VidChopper after a cancelled export: the first clip is saved, and one button exports the other seven"
        width={2213}
        height={1425}
      />
    ),
  },
  {
    title: "Keep the files you already have",
    text: "If a clip already exists, VidChopper asks once, before it starts, and offers a new folder.",
    picture: (
      <div className="mx-auto max-w-sm">
        <AppPicture
          src={appExisting}
          alt="VidChopper asking what to do about eight clips that already exist, with a new folder chosen"
          width={825}
          height={995}
        />
      </div>
    ),
  },
];

const facts = [
  ["Systems", "Windows 10 and 11 (64-bit), and Macs with Apple silicon and macOS 15 or newer"],
  ["Opens", "MP4, MKV and MOV. The app also opens M4V, AVI and WebM"],
  ["Saves", "MP4 or MKV. MOV videos can stay MOV"],
  ["Needs", "FFmpeg 6.1 to 9, installed separately"],
  [
    "Price",
    <>
      Free, with the{" "}
      <a href={repositoryUrl} className={inlineLink}>
        source code on GitHub
      </a>
    </>,
  ],
] as const;

export function HomePage() {
  const section = useSiteSearchParams().get("section");
  useEffect(() => {
    if (section !== "features") return;
    const target = document.getElementById("features");
    if (target !== null) scrollSectionIntoView(target);
  }, [section]);

  return (
    <>
      <div className={cn(wrap, "grid items-end gap-x-12 gap-y-6 pt-12 pb-10 md:pt-16 lg:grid-cols-2")}>
        <h1
          tabIndex={-1}
          data-route-focus
          className="text-4xl leading-[1.08] font-semibold tracking-[-0.03em] text-balance focus:outline-none md:text-5xl"
        >
          Split a long video into chapter clips
        </h1>
        <div>
          <p className="mb-5 max-w-prose text-dim">
            Open a video, set where each chapter starts, and save every chapter as its own file. VidChopper is a desktop
            app for Windows and Mac, and your videos never leave your computer.
          </p>
          <DownloadButtons />
        </div>
      </div>
      <div className={wrap}>
        <TryACut />
      </div>
      <div className={cn(wrap, "mt-24 grid gap-24 md:mt-32")}>
        <div id="features" className="grid scroll-mt-8 gap-16 md:gap-24">
          {uses.map((use) => (
            <section key={use.title} className={cn(sideBySide, "items-center")}>
              <div>
                <h2 className={sectionHeading}>{use.title}</h2>
                <p className="mt-3 text-dim">{use.text}</p>
              </div>
              {use.picture}
            </section>
          ))}
        </div>
        <section className={sideBySide}>
          <div>
            <h2 className={sectionHeading}>Ask an agent to cut the video</h2>
            <p className="mt-3 text-dim">
              Copy this prompt into an agent that can run programs on your computer. It finds VidChopper, reads your
              videos and creates the clips.
            </p>
            <p className="mt-3 text-dim">
              VidChopper can also add itself to Claude Code, Claude Desktop and Codex. Connected that way, an agent can’t
              replace or delete a file.
            </p>
            <SiteLink to="/docs/mcp-server" className={cn(inlineLink, "mt-3 inline-flex h-11 items-center")}>
              Connect an agent
            </SiteLink>
          </div>
          <div className="grid gap-6">
            <AgentOnboarding />
            <div className="hidden md:block">
              <AppPicture
                src={appAgents}
                alt="VidChopper’s Connect an agent window, with Register buttons for Claude Code and Codex"
                width={1200}
                height={690}
              />
            </div>
          </div>
        </section>
        <section>
          <h2 className={sectionHeading}>What it works with</h2>
          <FactList facts={facts} />
        </section>
      </div>
    </>
  );
}
