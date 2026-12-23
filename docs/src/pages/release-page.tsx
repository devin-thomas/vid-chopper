import { inlineLink, pageHeading, wrap } from "../components/ui";
import { releases, releasesUrl, versionNumber } from "../content/site";
import { cn } from "../lib/cn";
import { SiteLink } from "../router";

const link = cn(inlineLink, "inline-flex h-11 items-center");

export function ReleasePage() {
  return (
    <div className={cn(wrap, "pt-12 md:pt-16")}>
      <h1 tabIndex={-1} data-route-focus className={pageHeading}>
        Releases
      </h1>
      <div className="mt-8">
        {releases.map((release) => (
          <section
            key={release.version}
            className="grid gap-x-12 gap-y-3 border-t py-8 md:grid-cols-[12rem_minmax(0,1fr)]"
          >
            <div>
              <h2 className="text-xl font-semibold tabular-nums">{release.version}</h2>
              <p className="text-sm text-dim">{release.date}</p>
            </div>
            <div className="max-w-prose">
              <p>{release.summary}</p>
              {release.changes.length > 0 && (
                <ul className="mt-3 list-disc space-y-2 pl-5 text-dim marker:text-faint">
                  {release.changes.map((change) => (
                    <li key={change}>{change}</li>
                  ))}
                </ul>
              )}
              <p className="mt-3 flex flex-wrap gap-x-5">
                {release.version === versionNumber && (
                  <SiteLink to="/download" className={link}>
                    Download {release.version}
                  </SiteLink>
                )}
                <a href={`${releasesUrl}/tag/v${release.version}`} className={link}>
                  {release.version} on GitHub
                </a>
              </p>
            </div>
          </section>
        ))}
      </div>
      <p className="border-t pt-6">
        <a href={releasesUrl} className={link}>
          Every release on GitHub
        </a>
      </p>
    </div>
  );
}
