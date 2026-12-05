import { SiteLink } from "../router";

export function NotFoundPage() {
  return (
    <main className="page-stack">
      <section className="subpage-hero not-found-panel">
        <div>
          <h1>Page not found (404)</h1>
          <p>
            This route is not part of the VidChopper site. Use the canonical documentation index for supported product, CLI,
            ChapterFile, and release routes.
          </p>
          <div className="hero-actions">
            <SiteLink className="cta-primary" to="/docs">
              Open documentation
            </SiteLink>
            <SiteLink className="cta-secondary" to="/">
              Return home
            </SiteLink>
          </div>
        </div>
      </section>
    </main>
  );
}
