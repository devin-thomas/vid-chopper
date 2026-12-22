import { Menu as MenuIcon, X } from "lucide-react";
import { Dialog } from "radix-ui";
import { type ReactNode, useEffect, useRef, useState } from "react";
import routeContract from "../../routes.json";
import appIcon from "../assets/app-icon.png";
import { repositoryUrl, siteUrl } from "../content/site";
import { cn } from "../lib/cn";
import { applyRouteMetadata, focusWithoutScroll, scrollToTop } from "../lib/dom-safety";
import { SiteLink, useSiteLocation, useSiteSearchParams } from "../router";
import { wrap } from "./ui";

const navItems = [
  { label: "Guides", to: "/docs" },
  { label: "Releases", to: "/releases" },
] as const;

const routeTitles = new Map(Object.entries(routeContract.htmlTitles));
const headerLink = "inline-flex h-11 items-center rounded-md px-3 text-dim hover:text-text aria-[current]:text-text";
const footerLink = "inline-flex h-11 items-center px-2 hover:text-text";

export function Shell({ children }: { children: ReactNode }) {
  const location = useSiteLocation();
  const [menuOpen, setMenuOpen] = useState(false);
  const section = useSiteSearchParams().get("section");
  const previousRoute = useRef(`${location.pathname}${location.search}`);

  useEffect(() => {
    setMenuOpen(false);
    if (section === null) {
      scrollToTop();
    }
  }, [location.pathname, section]);

  useEffect(() => {
    const featuresView = location.pathname === "/" && section === "features";
    const titleRoute = featuresView ? "/features" : location.pathname;
    const title = routeTitles.get(titleRoute) ?? "Page not found | VidChopper";
    const canonicalPath = featuresView ? "/?section=features" : location.pathname;
    applyRouteMetadata(title, canonicalPath, siteUrl);
  }, [location.pathname, section]);

  useEffect(() => {
    const route = `${location.pathname}${location.search}`;
    if (previousRoute.current === route) return;
    previousRoute.current = route;

    const frame = window.requestAnimationFrame(() => {
      const target =
        document.querySelector<HTMLElement>("[data-route-focus]") ?? document.querySelector<HTMLElement>("main");
      if (target === null) return;
      if (!target.hasAttribute("tabindex")) {
        target.setAttribute("tabindex", "-1");
      }
      focusWithoutScroll(target);
    });

    return () => window.cancelAnimationFrame(frame);
  }, [location.pathname, location.search]);

  const current = (to: string) =>
    location.pathname === to || location.pathname.startsWith(`${to}/`) ? "page" : undefined;

  return (
    <div className="flex min-h-dvh flex-col">
      <a
        href="#main"
        className="sr-only focus:not-sr-only focus:absolute focus:top-2 focus:left-2 focus:z-50 focus:rounded-md focus:bg-raised focus:px-4 focus:py-2"
      >
        Skip to content
      </a>
      <header className="border-b">
        <div className={cn(wrap, "flex h-16 items-center justify-between")}>
          <SiteLink to="/" className="flex h-11 items-center gap-3 text-lg font-semibold tracking-[-0.01em]">
            <img src={appIcon} alt="" width={256} height={256} className="size-8" />
            VidChopper
          </SiteLink>
          <nav aria-label="Main" className="hidden items-center gap-1 md:flex">
            {navItems.map((item) => (
              <SiteLink key={item.to} to={item.to} aria-current={current(item.to)} className={headerLink}>
                {item.label}
              </SiteLink>
            ))}
            <a href={repositoryUrl} className={headerLink}>
              GitHub
            </a>
            <SiteLink
              to="/download"
              aria-current={current("/download")}
              className="ml-3 inline-flex h-11 items-center rounded-md bg-raised px-4 font-medium hover:bg-hover"
            >
              Download
            </SiteLink>
          </nav>
          <Dialog.Root open={menuOpen} onOpenChange={setMenuOpen}>
            <Dialog.Trigger aria-label="Open menu" className="-mr-3 grid size-11 place-items-center rounded-md md:hidden">
              <MenuIcon aria-hidden className="size-6" />
            </Dialog.Trigger>
            <Dialog.Portal>
              <Dialog.Content aria-describedby={undefined} className="fixed inset-0 z-50 bg-desk px-5 md:hidden">
                <div className="flex h-16 items-center justify-between">
                  <Dialog.Title className="text-lg font-semibold">Menu</Dialog.Title>
                  <Dialog.Close aria-label="Close menu" className="-mr-3 grid size-11 place-items-center rounded-md">
                    <X aria-hidden className="size-6" />
                  </Dialog.Close>
                </div>
                <nav aria-label="Main" className="grid text-xl">
                  {[...navItems, { label: "Download", to: "/download" }].map((item) => (
                    <SiteLink
                      key={item.to}
                      to={item.to}
                      aria-current={current(item.to)}
                      onClick={() => setMenuOpen(false)}
                      className="border-b py-4"
                    >
                      {item.label}
                    </SiteLink>
                  ))}
                  <a href={repositoryUrl} className="py-4">
                    GitHub
                  </a>
                </nav>
              </Dialog.Content>
            </Dialog.Portal>
          </Dialog.Root>
        </div>
      </header>
      <main id="main" className="flex-1">
        {children}
      </main>
      <footer className="mt-24 border-t">
        <div className={cn(wrap, "flex flex-wrap items-center justify-between gap-x-8 gap-y-2 py-6 text-sm text-dim")}>
          <p>VidChopper is made by Devin Thomas and shared under the MIT license.</p>
          <nav aria-label="Footer" className="-ml-2 flex flex-wrap gap-x-2">
            <SiteLink to="/docs" className={footerLink}>
              Guides
            </SiteLink>
            <SiteLink to="/releases" className={footerLink}>
              Releases
            </SiteLink>
            <a href={repositoryUrl} className={footerLink}>
              Source code
            </a>
          </nav>
        </div>
      </footer>
    </div>
  );
}
