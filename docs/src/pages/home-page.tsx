import { useEffect } from "react";
import appWindow from "../assets/app-window.webp";
import { AgentOnboarding } from "../components/agent-onboarding";
import { TryACut } from "../components/try-a-cut";
import { DownloadButtons, FactList, inlineLink, wrap } from "../components/ui";
import { repositoryUrl } from "../content/site";
import { cn } from "../lib/cn";
import { scrollSectionIntoView } from "../lib/dom-safety";
import { SiteLink, useSiteSearchParams } from "../router";

const sectionHeading = "text-2xl font-semibold tracking-[-0.015em] text-balance";

const uses = [
  {
    title: "Get every cut right",
    text: "The last frame of one chapter sits next to the first frame of the next. Step one frame at a time, or type a time.",
  },
  {
    title: "Export the clips",
    text: "Every chapter becomes its own numbered file. If an export stops, the finished clips stay saved and you can export only the rest.",
  },
  {
    title: "Keep the files you already have",
    text: "If a clip already exists, VidChopper asks before it starts and offers a new folder.",
  },
] as const;

const facts = [
  ["Systems", "Windows 10 and 11 (64-bit), Macs with Apple silicon and macOS 15 or newer, and Ubuntu 24.04 and 26.04"],
  ["Opens", "MP4, MKV, MOV, M4V, AVI and WebM"],
  ["Saves", "MP4, MKV or MOV"],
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
            app for Windows, Mac and Linux. It needs no account and no internet connection.
          </p>
          <DownloadButtons />
        </div>
      </div>
      <div className={wrap}>
        <TryACut />
      </div>
      <div className={cn(wrap, "mt-24 grid gap-24 md:mt-32")}>
        <section id="features" className="scroll-mt-8">
          <h2 className={sectionHeading}>What the app does</h2>
          <figure className="mt-2">
            <figcaption className="mb-4 text-dim">This is a screenshot of VidChopper on Windows.</figcaption>
            <img
              src={appWindow}
              alt="The VidChopper window, with a filmstrip, a list of eight chapters and the two frames on either side of a cut"
              width={2213}
              height={1425}
              loading="lazy"
              className="block h-auto w-full rounded-lg outline -outline-offset-1 outline-line"
            />
          </figure>
          <div className="mt-10 grid gap-x-12 gap-y-8 md:grid-cols-3">
            {uses.map((use) => (
              <div key={use.title}>
                <h3 className="font-semibold">{use.title}</h3>
                <p className="mt-1 text-dim">{use.text}</p>
              </div>
            ))}
          </div>
        </section>
        <section className="grid gap-6 md:grid-cols-[minmax(0,5fr)_minmax(0,8fr)] md:gap-12">
          <div>
            <h2 className={sectionHeading}>Have an AI agent do it</h2>
            <p className="mt-3 text-dim">
              You don’t need an agent to use VidChopper. If you have one that can run programs on your computer, install
              VidChopper, then paste this prompt into the agent.
            </p>
            <SiteLink to="/docs/mcp-server" className={cn(inlineLink, "mt-3 inline-flex h-11 items-center")}>
              Read the agent guide
            </SiteLink>
          </div>
          <AgentOnboarding />
        </section>
        <section>
          <h2 className={sectionHeading}>What it works with</h2>
          <FactList facts={facts} />
        </section>
      </div>
    </>
  );
}
