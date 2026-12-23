import { ChevronRight, Search } from "lucide-react";
import { Select } from "radix-ui";
import { useState } from "react";
import { InstallSteps, SystemTabs } from "../components/install-steps";
import { Code, inlineLink, pageHeading, useSystem, wrap } from "../components/ui";
import {
  type Guide,
  type GuideSection,
  type SystemId,
  docsGuideposts,
  guideGroups,
} from "../content/site";
import { cn } from "../lib/cn";
import { SiteLink, goTo, useSiteLocation } from "../router";

const guidesIn = (group: string, guides: readonly Guide[] = docsGuideposts) =>
  guides.filter((guide) => guide.group === group);

/** Everything a guide says, so the search also finds an option or an exit code. */
const searchText = new Map(
  docsGuideposts.map((guide) => [
    guide.slug,
    JSON.stringify([guide.group, guide.title, guide.summary, guide.sections]).toLowerCase(),
  ]),
);

function GuideIndex() {
  const [query, setQuery] = useState("");
  const words = query.toLowerCase().split(/\s+/).filter(Boolean);
  const found = docsGuideposts.filter((guide) => words.every((word) => searchText.get(guide.slug)?.includes(word)));
  return (
    <div className={cn(wrap, "pt-12 md:pt-16")}>
      <h1 tabIndex={-1} data-route-focus className={pageHeading}>
        VidChopper guides
      </h1>
      <div className="relative mt-6 max-w-lg">
        <Search aria-hidden className="absolute top-3.5 left-3.5 size-5 text-faint" />
        <input
          type="search"
          aria-label="Search the guides"
          placeholder="Search the guides…"
          value={query}
          onChange={(event) => setQuery(event.target.value)}
          className="h-12 w-full rounded-md border border-line-strong bg-window pr-4 pl-11 placeholder:text-faint"
        />
      </div>
      {found.length === 0 && (
        <p className="mt-10" role="status">
          No guide matches “{query}”.{" "}
          <button type="button" className={cn(inlineLink, "h-11")} onClick={() => setQuery("")}>
            Show all guides
          </button>
        </p>
      )}
      <div className="mt-10 grid gap-x-16 gap-y-12 md:grid-cols-2">
        {guideGroups
          .filter((group) => guidesIn(group, found).length > 0)
          .map((group) => (
            <section key={group}>
              <h2 className="text-xl font-semibold">{group}</h2>
              <ul className="mt-2">
                {guidesIn(group, found).map((guide) => (
                  <li key={guide.slug} className="border-b last:border-b-0">
                    <SiteLink to={guide.path} className="group flex items-center justify-between gap-4 py-4">
                      <span>
                        <span className="block font-medium group-hover:text-accent-text">{guide.title}</span>
                        <span className="block text-sm text-dim">{guide.summary}</span>
                      </span>
                      <ChevronRight aria-hidden className="size-5 shrink-0 text-faint" />
                    </SiteLink>
                  </li>
                ))}
              </ul>
            </section>
          ))}
      </div>
    </div>
  );
}

function GuideNav({ current }: { current: string }) {
  return (
    <nav aria-label="Guides" className="grid gap-6 text-sm">
      {guideGroups.map((group) => (
        <div key={group}>
          <h2 className="font-semibold">{group}</h2>
          <ul className="mt-1">
            {guidesIn(group).map((guide) => (
              <li key={guide.slug}>
                <SiteLink
                  to={guide.path}
                  aria-current={guide.slug === current ? "page" : undefined}
                  className="block border-l py-2 pl-3 text-dim hover:text-text aria-[current]:border-accent-text aria-[current]:text-text"
                >
                  {guide.title}
                </SiteLink>
              </li>
            ))}
          </ul>
        </div>
      ))}
    </nav>
  );
}

/** On a phone the list of guides is one picker. */
function GuidePicker({ current }: { current: Guide }) {
  return (
    <Select.Root value={current.path} onValueChange={goTo}>
      <Select.Trigger
        aria-label="Choose a guide"
        className="flex h-12 w-full items-center justify-between rounded-md border border-line-strong bg-window px-4 lg:hidden"
      >
        <Select.Value>{current.title}</Select.Value>
        <ChevronRight aria-hidden className="size-5 rotate-90 text-faint" />
      </Select.Trigger>
      <Select.Portal>
        <Select.Content
          position="popper"
          sideOffset={4}
          className="z-50 max-h-96 w-(--radix-select-trigger-width) rounded-lg border bg-raised p-1 shadow-xl shadow-black/30"
        >
          <Select.Viewport>
            {guideGroups.map((group) => (
              <Select.Group key={group}>
                <Select.Label className="px-3 pt-3 pb-1 text-sm text-faint">{group}</Select.Label>
                {guidesIn(group).map((guide) => (
                  <Select.Item
                    key={guide.slug}
                    value={guide.path}
                    className="flex h-11 items-center rounded-md px-3 outline-none data-highlighted:bg-hover data-[state=checked]:text-accent-text"
                  >
                    <Select.ItemText>{guide.title}</Select.ItemText>
                  </Select.Item>
                ))}
              </Select.Group>
            ))}
          </Select.Viewport>
        </Select.Content>
      </Select.Portal>
    </Select.Root>
  );
}

const sectionId = (title: string) =>
  title
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, "-")
    .replace(/^-|-$/g, "");

type SystemChoice = { system: SystemId; onSystem: (system: SystemId) => void };

function SectionBody({ section, system, onSystem }: { section: GuideSection } & SystemChoice) {
  if (section.install) return <InstallSteps system={system} onSystem={onSystem} />;
  const { command, macCommand, linuxCommand = macCommand } = section;
  return (
    <>
      {section.text?.map((paragraph) => <p key={paragraph}>{paragraph}</p>)}
      {section.steps !== undefined && (
        <ol className="list-decimal space-y-2 pl-6 marker:text-faint">
          {section.steps.map((step) => (
            <li key={step}>{step}</li>
          ))}
        </ol>
      )}
      {section.points !== undefined && (
        <ul className="list-disc space-y-2 pl-5 marker:text-faint">
          {section.points.map((point) => (
            <li key={point}>{point}</li>
          ))}
        </ul>
      )}
      {command !== undefined && macCommand !== undefined && linuxCommand !== undefined && (
        <SystemTabs system={system} onSystem={onSystem}>
          {(shown) => {
            const text = { windows: command, macos: macCommand, linux: linuxCommand }[shown];
            return (
              <>
                <Code>{text}</Code>
                {shown !== "windows" && text.startsWith("vidchopper ") && (
                  <p className="mt-2 text-sm text-dim">
                    {shown === "linux" ? "The Ubuntu package adds the vidchopper command, and so does the " : "The "}
                    <SiteLink to="/download" className={inlineLink}>
                      {shown === "linux" ? "Linux" : "Mac"} command-line download
                    </SiteLink>
                    {shown === "linux" ? "." : " adds the vidchopper command."}
                  </p>
                )}
              </>
            );
          }}
        </SystemTabs>
      )}
      {section.links !== undefined && (
        <ul>
          {section.links.map((link) => (
            <li key={link.href}>
              <a href={link.href} className={cn(inlineLink, "inline-flex min-h-11 items-center")}>
                {link.label}
              </a>
            </li>
          ))}
        </ul>
      )}
    </>
  );
}

function GuideArticle({ guide }: { guide: Guide }) {
  const [system, setSystem] = useState(useSystem());
  const ordered = guideGroups.flatMap((group) => guidesIn(group));
  const next = ordered[ordered.indexOf(guide) + 1];
  return (
    <div className={cn(wrap, "grid gap-x-12 gap-y-8 pt-8 md:pt-12 lg:grid-cols-[13rem_minmax(0,1fr)_11rem]")}>
      <div className="hidden lg:block">
        <GuideNav current={guide.slug} />
      </div>
      <GuidePicker current={guide} />
      <article className="min-w-0">
        <h1 tabIndex={-1} data-route-focus className={pageHeading}>
          {guide.title}
        </h1>
        <p className="mt-3 text-dim">{guide.summary}</p>
        {guide.sections.map((section) => (
          <section key={section.title} id={sectionId(section.title)} className="mt-12 scroll-mt-6">
            <h2 className="text-xl font-semibold">{section.title}</h2>
            <div className="mt-4 max-w-prose space-y-4">
              <SectionBody section={section} system={system} onSystem={setSystem} />
            </div>
          </section>
        ))}
        {next !== undefined && (
          <div className="mt-14 border-t pt-4">
            <SiteLink to={next.path} className="group flex min-h-11 items-center justify-between gap-4">
              <span>
                <span className="block text-sm text-dim">Next guide</span>
                <span className="block font-medium group-hover:text-accent-text">{next.title}</span>
              </span>
              <ChevronRight aria-hidden className="size-5 text-faint" />
            </SiteLink>
          </div>
        )}
      </article>
      <nav aria-label="On this page" className="hidden text-sm lg:block">
        <h2 className="font-semibold">On this page</h2>
        <ul className="mt-1">
          {guide.sections.map((section) => (
            <li key={section.title}>
              <a href={`#${sectionId(section.title)}`} className="block py-2 text-dim hover:text-text">
                {section.title}
              </a>
            </li>
          ))}
        </ul>
      </nav>
    </div>
  );
}

export function DocsPage() {
  const { pathname } = useSiteLocation();
  const guide = docsGuideposts.find((candidate) => candidate.path === pathname);
  return guide === undefined ? <GuideIndex /> : <GuideArticle key={guide.slug} guide={guide} />;
}
