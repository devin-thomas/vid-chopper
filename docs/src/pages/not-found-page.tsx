import { buttonStyle, pageHeading, wrap } from "../components/ui";
import { cn } from "../lib/cn";
import { SiteLink } from "../router";

export function NotFoundPage() {
  return (
    <div className={cn(wrap, "py-24")}>
      <h1 tabIndex={-1} data-route-focus className={pageHeading}>
        This page doesn’t exist
      </h1>
      <p className="mt-3 max-w-prose text-dim">
        The address may have changed. The guides and the download are still here.
      </p>
      <div className="mt-6 flex flex-wrap gap-3">
        <SiteLink to="/docs" className={buttonStyle.primary}>
          Browse the guides
        </SiteLink>
        <SiteLink to="/download" className={buttonStyle.secondary}>
          Download VidChopper
        </SiteLink>
      </div>
    </div>
  );
}
