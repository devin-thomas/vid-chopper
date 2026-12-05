import { useEffect, useRef } from "react";
import appIcon from "../assets/app-icon.png";
import releaseShot from "../assets/vidchopper-real-export.png";
import { Icon } from "../components/icon";
import { scrollSectionIntoView } from "../lib/dom-safety";
import { SiteLink, useSiteSearchParams } from "../router";
import {
  changelogEntries,
  previousReleases,
  releaseChecklist,
  releaseFacts,
  releaseHighlights,
  releaseMacCliUrl,
  releaseMacDmgUrl,
  releaseVersion,
  releaseZipUrl,
  releasesUrl,
} from "../content/site";

export function ReleasePage() {
  const searchParams = useSiteSearchParams();
  const changelogRef = useRef<HTMLElement | null>(null);

  useEffect(() => {
    if (searchParams.get("section") === "changelog") {
      if (changelogRef.current !== null) {
        scrollSectionIntoView(changelogRef.current);
      }
    }
  }, [searchParams]);

  return (
    <main className="page-stack">
      <section className="subpage-hero release-hero">
        <div className="release-hero-copy">
          <div className="hero-kicker">Release portal</div>
          <h1>
            Download the current Windows or Apple Silicon Mac release without
            building Qt locally.
          </h1>
          <p>
            Use the portable ZIP on Windows or the DMG on Apple Silicon Macs,
            then point VidChopper at ffmpeg and ffprobe if they are not already
            on your PATH.
          </p>
          <div className="hero-actions">
            <a className="cta-primary" href={releaseZipUrl}>
              <Icon name="download" /> Windows ZIP
            </a>
            <a className="cta-secondary" href={releaseMacDmgUrl}>
              <Icon name="download" /> Mac DMG
            </a>
            <SiteLink className="cta-secondary" to="/docs">
              Read docs first
            </SiteLink>
          </div>
        </div>
        <div className="release-hero-stack">
          <div className="product-shot product-shot-release">
            <div className="shot-badge shot-badge-top">Current shipped UI</div>
            <img
              src={releaseShot}
              alt="Real VidChopper export controls and chapter table from the native desktop release."
            />
          </div>
          <div className="release-hero-card">
            <div className="release-mark">
              <img src={appIcon} alt="" />
              <span>Windows + Apple Silicon Mac</span>
            </div>
            <div className="release-chip">Current release</div>
            <h2>{releaseVersion}</h2>
            <p>
              Download the same packaged app surface shown here: Qt runtime
              bundled, platform runtime included, and `ffmpeg`/`ffprobe`
              configured separately.
            </p>
          </div>
        </div>
      </section>

      <section className="release-matrix">
        <article className="release-card">
          <h3>Package facts</h3>
          <dl className="release-facts-grid">
            {releaseFacts.map((fact) => (
              <div key={fact.label}>
                <dt>{fact.label}</dt>
                <dd>{fact.value}</dd>
              </div>
            ))}
          </dl>
        </article>
        <article className="release-card">
          <h3>Published packages</h3>
          <ul>
            <li>Windows x64 portable ZIP with the GUI, CLI and MCP server</li>
            <li>Apple Silicon macOS DMG with the native app, CLI and MCP server</li>
            <li>
              <a href={releaseMacCliUrl}>Standalone Mac CLI archive</a>
            </li>
            <li>Required Qt and platform runtime files</li>
            <li>Three agent skills and an install manifest with SHA-256 digests</li>
            <li>Release readme, notices, and license files</li>
          </ul>
        </article>
        <article className="release-card">
          <h3>Still required separately</h3>
          <ul>
            <li>ffmpeg</li>
            <li>ffprobe</li>
            <li>
              Any optional codec/environment setup outside the portable bundle
            </li>
          </ul>
        </article>
      </section>

      <section className="release-callout">
        <div>
          <h2>Install in three steps</h2>
          <ol>
            {releaseChecklist.map((step) => (
              <li key={step}>{step}</li>
            ))}
          </ol>
        </div>
        <div className="release-note-card">
          <strong>Why the portable route exists</strong>
          <p>
            The repo can validate the core without Qt, but GUI builds still
            depend on a Qt SDK. The published ZIP and DMG are the clean paths
            for people who want the product rather than the build setup.
          </p>
        </div>
      </section>

      <section className="release-history">
        <div className="release-history-panel">
          <h2>Release highlights</h2>
          <ul>
            {releaseHighlights.map((item) => (
              <li key={item}>{item}</li>
            ))}
          </ul>
        </div>
        <div className="release-history-panel">
          <h2>Previous releases</h2>
          <div className="release-list">
            {previousReleases.map((release) => (
              <div key={release.version} className="release-list-row">
                <strong>{release.version}</strong>
                <span>{release.date}</span>
                <p>{release.note}</p>
              </div>
            ))}
          </div>
          <a className="ghost-link" href={releasesUrl}>
            <Icon name="github" /> Open GitHub releases
          </a>
        </div>
      </section>

      <section ref={changelogRef} className="release-history changelog-panel">
        <div className="release-history-panel">
          <h2>Changelog</h2>
          <p>
            The stable release story is grounded in actual shipped repo
            behavior, not placeholder bullets.
          </p>
        </div>
        <div className="release-history-panel changelog-list">
          {changelogEntries.map((entry) => (
            <article key={entry.title} className="changelog-entry">
              <div className="release-chip">{entry.tag}</div>
              <h3>{entry.title}</h3>
              <p>{entry.detail}</p>
            </article>
          ))}
        </div>
      </section>
    </main>
  );
}
