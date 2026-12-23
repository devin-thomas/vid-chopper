import { useState } from "react";
import { InstallSteps } from "../components/install-steps";
import { PackageRow, inlineLink, pageHeading, useSystem, wrap } from "../components/ui";
import {
  appImagePackage,
  linuxCommandLinePackage,
  macCommandLinePackage,
  macPackage,
  releaseDate,
  releasePageUrl,
  ubuntuPackage,
  versionNumber,
  windowsPackage,
} from "../content/site";
import { cn } from "../lib/cn";
import { SiteLink } from "../router";

const packages = [
  windowsPackage,
  macPackage,
  macCommandLinePackage,
  ubuntuPackage,
  appImagePackage,
  linuxCommandLinePackage,
];

export function DownloadPage() {
  const detected = useSystem();
  const [system, setSystem] = useState(detected);
  const suggested = packages.find((item) => item.system === detected);
  return (
    <div className={cn(wrap, "pt-12 md:pt-16")}>
      <h1 tabIndex={-1} data-route-focus className={pageHeading}>
        Download VidChopper {versionNumber}
      </h1>
      <p className="mt-3 text-dim">
        Released {releaseDate}.{" "}
        <SiteLink to="/releases" className={inlineLink}>
          See what changed
        </SiteLink>
      </p>
      <div className="mt-10 grid gap-x-16 gap-y-14 lg:grid-cols-2">
        <section>
          <h2 className="text-xl font-semibold">Choose your computer</h2>
          <ul className="mt-2">
            {packages.map((item) => (
              <PackageRow key={item.name} item={item} suggested={item === suggested} />
            ))}
          </ul>
          <p className="mt-4 text-sm text-dim">
            To check a download, compare it with the SHA-256 file beside it on the{" "}
            <a href={releasePageUrl} className={inlineLink}>
              GitHub release
            </a>
            .
          </p>
        </section>
        <section>
          <h2 className="mb-4 text-xl font-semibold">Install it</h2>
          <InstallSteps system={system} onSystem={setSystem} />
        </section>
      </div>
    </div>
  );
}
