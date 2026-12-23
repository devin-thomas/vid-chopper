import { Check, Copy, Download } from "lucide-react";
import { type ReactNode, useEffect, useRef, useState } from "react";
import {
  type Package,
  type SystemId,
  macPackage,
  versionNumber,
  windowsPackage,
} from "../content/site";
import { cn } from "../lib/cn";
import { SiteLink } from "../router";

export const wrap = "mx-auto w-full max-w-6xl px-5 md:px-8";
export const pageHeading = "text-3xl font-semibold tracking-[-0.02em] text-balance focus:outline-none";
export const inlineLink = "text-accent-text underline underline-offset-4 hover:text-text";

const button =
  "inline-flex h-12 items-center justify-center gap-2 rounded-md px-5 font-medium transition-colors duration-100 [&_svg]:size-5 [&_svg]:shrink-0";
export const buttonStyle = {
  primary: cn(button, "bg-accent text-white hover:bg-accent-hover"),
  secondary: cn(button, "border border-line-strong bg-raised hover:bg-hover"),
};

export function useSystem(): SystemId {
  const agent = navigator.userAgent;
  if (/Mac|iPhone|iPad/.test(agent)) return "macos";
  // Android names Linux too, and none of the Linux downloads run on it.
  return /Linux/.test(agent) && !/Android/.test(agent) ? "linux" : "windows";
}

/** Linux has more than one download, so its button opens the page that explains them. */
const downloads: readonly { system: SystemId; name: string; href: string }[] = [
  { system: "windows", name: "Windows", href: windowsPackage.href },
  { system: "macos", name: "Mac", href: macPackage.href },
  { system: "linux", name: "Linux", href: "/download" },
];

export function DownloadButtons() {
  const system = useSystem();
  const ordered = [...downloads].sort((a, b) => Number(b.system === system) - Number(a.system === system));
  return (
    <div>
      <div className="grid max-w-md grid-cols-2 gap-3">
        {ordered.map((item, index) => {
          const look = index === 0 ? cn(buttonStyle.primary, "col-span-2") : cn(buttonStyle.secondary, "px-3");
          const label = index === 0 ? `Download for ${item.name}` : item.name;
          return item.system === "linux" ? (
            <SiteLink key={item.name} to={item.href} aria-label="Download for Linux" className={look}>
              <Download aria-hidden />
              {label}
            </SiteLink>
          ) : (
            <a key={item.name} href={item.href} aria-label={`Download for ${item.name}`} className={look}>
              <Download aria-hidden />
              {label}
            </a>
          );
        })}
      </div>
      <p className="mt-3 text-sm text-dim">
        Version {versionNumber}. Free and open source. Needs FFmpeg, which is also free.
      </p>
    </div>
  );
}

export function PackageRow({ item, suggested }: { item: Package; suggested: boolean }) {
  return (
    <li className="flex items-center gap-4 border-b py-4 last:border-b-0">
      <div className="min-w-0 flex-1">
        <h3 className="font-semibold first-letter:uppercase">{item.name}</h3>
        <p className="text-sm text-dim">{item.needs}</p>
        <p className="text-sm text-dim tabular-nums">{item.size}</p>
      </div>
      <a
        href={item.href}
        aria-label={`Download for ${item.name}`}
        className={cn(suggested ? buttonStyle.primary : buttonStyle.secondary, "shrink-0 px-4")}
      >
        <Download aria-hidden />
        Download
      </a>
    </li>
  );
}

export type CopyState = "idle" | "copied" | "failed";

/** Says "Copied" only once the browser has written the text. */
export function useCopy(text: string): [CopyState, () => Promise<CopyState>] {
  const [state, setState] = useState<CopyState>("idle");
  const timer = useRef<number | undefined>(undefined);
  useEffect(() => () => window.clearTimeout(timer.current), []);
  const copy = async () => {
    window.clearTimeout(timer.current);
    let result: CopyState = "copied";
    try {
      await navigator.clipboard.writeText(text);
      timer.current = window.setTimeout(() => setState("idle"), 1800);
    } catch {
      result = "failed";
    }
    setState(result);
    return result;
  };
  return [state, copy];
}

export function Code({ children }: { children: string }) {
  const [state, copy] = useCopy(children);
  // A long command gets the whole width on a phone, with the button under it.
  const long = children.length > 32;
  return (
    <div className={cn("flex items-start gap-x-2 rounded-lg border bg-panel py-1 pr-1 pl-4", long && "max-md:flex-col")}>
      <pre className="max-w-full min-w-0 flex-1 overflow-x-auto py-3 font-mono text-sm" tabIndex={0}>
        <code>{children}</code>
      </pre>
      <button
        type="button"
        onClick={() => void copy()}
        className={cn(
          "inline-flex h-11 shrink-0 items-center gap-2 rounded-md px-3 text-sm text-dim hover:bg-hover hover:text-text",
          long && "max-md:self-end",
        )}
      >
        {state === "copied" ? <Check aria-hidden className="size-4 text-ok" /> : <Copy aria-hidden className="size-4" />}
        <span aria-live="polite">{state === "copied" ? "Copied" : state === "failed" ? "Select it to copy" : "Copy"}</span>
      </button>
    </div>
  );
}

export function FactList({ facts }: { facts: readonly (readonly [string, ReactNode])[] }) {
  return (
    <dl className="mt-4">
      {facts.map(([name, value]) => (
        <div key={name} className="grid gap-x-8 border-b py-3 sm:grid-cols-[10rem_1fr]">
          <dt className="text-dim">{name}</dt>
          <dd>{value}</dd>
        </div>
      ))}
    </dl>
  );
}
