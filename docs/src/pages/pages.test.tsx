import { cleanup, fireEvent, render, screen, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, describe, expect, it, vi } from "vitest";
import App from "../App";
import { docsGuideposts, guideGroups, releaseMacDmgUrl, releaseZipUrl } from "../content/site";
import { pictureOf, startingCuts, stops } from "../lib/floodgun";

function open(route: string) {
  window.history.replaceState(null, "", route);
  render(<App />);
}

afterEach(() => {
  cleanup();
  window.history.replaceState(null, "", "/");
});

describe("Home page", () => {
  it("offers a download for each system, the guides and the agent prompt", () => {
    open("/");
    expect(screen.getByRole("link", { name: "Download for Windows" })).toHaveAttribute("href", releaseZipUrl);
    expect(screen.getByRole("link", { name: "Download for Mac" })).toHaveAttribute("href", releaseMacDmgUrl);
    expect(screen.getByRole("link", { name: "Download for Linux" })).toHaveAttribute("href", "/download");
    expect(screen.getAllByRole("link", { name: "Guides" })[0]).toHaveAttribute("href", "/docs");
    expect(screen.getByRole("button", { name: "Copy agent prompt" })).toBeVisible();
  });

  it("moves a cut from the keyboard and shows the frames on both sides of it", () => {
    open("/");
    const cut = screen.getByRole("slider", { name: "Cut between Mecha Heron and Ember Quarry" });
    expect(cut).toHaveAttribute("aria-valuetext", "0:31.548");
    expect(screen.getByAltText("The frame where Ember Quarry starts")).toHaveAttribute("src", pictureOf(1891));

    fireEvent.keyDown(cut, { key: "ArrowRight" });
    expect(cut).toHaveAttribute("aria-valuetext", "0:31.564");
    expect(screen.getByAltText("The frame where Mecha Heron ends")).toHaveAttribute("src", pictureOf(1891));
    expect(screen.getByAltText("The frame where Ember Quarry starts")).toHaveAttribute("src", pictureOf(1892));
  });

  it("stops a cut before the next chapter gets too short", () => {
    open("/");
    const cut = screen.getByRole("slider", { name: "Cut between Mecha Heron and Ember Quarry" });
    for (let presses = 0; presses < 40; ++presses) fireEvent.keyDown(cut, { key: "ArrowRight", shiftKey: true });
    const position = Number(cut.getAttribute("aria-valuenow"));
    expect(position).toBeLessThanOrEqual(2906 - 60);
    expect(position).toBeGreaterThan(2906 - 120);
  });

  it("has the exact pictures for every place a cut can be", () => {
    for (const cut of startingCuts) expect(stops).toContain(cut);
    for (const stop of stops) {
      expect(pictureOf(stop - 1), `frame ${stop - 1}`).toBeDefined();
      expect(pictureOf(stop), `frame ${stop}`).toBeDefined();
    }
  });
});

describe("Guides", () => {
  it("lists every guide once, under its group", () => {
    open("/docs");
    const main = within(screen.getByRole("main"));
    for (const guide of docsGuideposts) {
      expect(guideGroups).toContain(guide.group);
      expect(main.getAllByText(guide.title)).toHaveLength(1);
    }
  });

  it("finds a guide by an option it explains, and says when nothing matches", async () => {
    const user = userEvent.setup();
    open("/docs");
    const search = screen.getByRole("searchbox", { name: "Search the guides" });
    await user.type(search, "--execution-id");
    expect(within(screen.getByRole("main")).getAllByRole("listitem")).toHaveLength(1);
    expect(screen.getByRole("link", { name: /Safe mode/ })).toHaveAttribute("href", "/docs/safe-mode");

    await user.clear(search);
    await user.type(search, "zzz");
    await user.click(screen.getByRole("button", { name: "Show all guides" }));
    expect(within(screen.getByRole("main")).getAllByRole("listitem")).toHaveLength(docsGuideposts.length);
  });

  it.each(docsGuideposts.map((guide) => [guide.path, guide.title]))("shows %s", (path, title) => {
    open(path);
    expect(screen.getByRole("heading", { level: 1 })).toHaveTextContent(title);
    expect(document.title).toBe(`${title} | VidChopper Docs`);
  });

  it("shows a command for the chosen system", async () => {
    const user = userEvent.setup();
    open("/docs/cli");
    await user.click(screen.getByRole("tab", { name: "Mac" }));
    expect(screen.getByRole("tabpanel")).toHaveTextContent("vidchopper ~/Movies/source.mp4");
    await user.click(screen.getByRole("tab", { name: "Linux" }));
    expect(screen.getByRole("tabpanel")).toHaveTextContent("vidchopper ~/Videos/source.mp4");
    await user.click(screen.getByRole("tab", { name: "Windows" }));
    expect(screen.getByRole("tabpanel")).toHaveTextContent("VidChopperCLI.exe");
  });
});

describe("Download page", () => {
  it("offers every package once", () => {
    open("/download");
    const links = within(screen.getByRole("main")).getAllByRole("link", { name: /^Download for / });
    expect(new Set(links.map((link) => link.getAttribute("href"))).size).toBe(6);
  });

  it.each([
    ["Mozilla/5.0 (X11; Linux x86_64) Chrome/143", "Linux"],
    ["Mozilla/5.0 (Linux; Android 16; Pixel 10) Chrome/143 Mobile", "Windows"],
    ["Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) Safari/605", "Mac"],
  ])("opens the install steps for %s", (agent, tab) => {
    const spy = vi.spyOn(navigator, "userAgent", "get").mockReturnValue(agent);
    open("/download");
    expect(screen.getByRole("tab", { name: tab })).toHaveAttribute("aria-selected", "true");
    spy.mockRestore();
  });
});

describe("Other pages", () => {
  it.each([
    ["/download", "Download VidChopper 1.4.0"],
    ["/releases", "Releases"],
    ["/nothing-here", "This page doesn’t exist"],
  ])("shows %s", (path, heading) => {
    open(path);
    expect(screen.getByRole("heading", { level: 1 })).toHaveTextContent(heading);
  });
});
