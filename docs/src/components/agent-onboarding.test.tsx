import { readFileSync } from "node:fs";
import path from "node:path";
import { cleanup, render, screen, within } from "@testing-library/react";
import userEvent from "@testing-library/user-event";
import { afterEach, describe, expect, it, vi } from "vitest";
import { AgentOnboarding } from "./agent-onboarding";
import {
  agentOnboardingPrompt,
  agentSkillUrl,
  docsUrl,
  releasePageUrl,
} from "../content/site";

afterEach(() => {
  cleanup();
  vi.restoreAllMocks();
});

function setClipboard(writeText?: (value: string) => Promise<void>) {
  Object.defineProperty(navigator, "clipboard", {
    configurable: true,
    value: writeText === undefined ? undefined : { writeText },
  });
}

describe("AgentOnboarding", () => {
  it("points the prompt at the vidchopper skill and keeps media local", () => {
    expect(agentSkillUrl).toBe("https://vidchopper.app/agents/vidchopper/SKILL.md");
    expect(agentOnboardingPrompt).toContain(agentSkillUrl);
    expect(agentOnboardingPrompt).toContain("discover my local VidChopper installation");
    expect(agentOnboardingPrompt).toContain("connect the appropriate interface");
    expect(agentOnboardingPrompt.length).toBeLessThanOrEqual(300);
    for (const upload of ["upload", "send", "share"]) {
      expect(agentOnboardingPrompt).not.toContain(upload);
    }
  });

  it("names each agent beside its mark", () => {
    render(<AgentOnboarding />);

    const agents = within(screen.getByRole("list", { name: "Agents this prompt is for" })).getAllByRole("listitem");
    expect(agents.map((agent) => agent.textContent)).toEqual(["ChatGPT", "Claude", "Grok Bot", "Muse"]);
    for (const agent of agents) {
      expect(agent.querySelector("img")?.getAttribute("src")).toMatch(/svg/);
    }
  });

  it("copies the exact prompt from the keyboard and says so", async () => {
    const writeText = vi.fn<(value: string) => Promise<void>>().mockResolvedValue(undefined);
    const storageWrite = vi.spyOn(Storage.prototype, "setItem");
    const initialUrl = window.location.href;
    const user = userEvent.setup();
    setClipboard(writeText);
    render(<AgentOnboarding />);

    await user.tab();
    expect(screen.getByLabelText("Agent starter prompt")).toHaveFocus();
    await user.tab();
    expect(screen.getByRole("button", { name: "Copy agent prompt" })).toHaveFocus();
    await user.keyboard("{Enter}");

    expect(writeText).toHaveBeenCalledWith(agentOnboardingPrompt);
    expect(screen.getByRole("status")).toHaveTextContent("Prompt copied");
    expect(screen.getByLabelText("Agent starter prompt")).toHaveValue(agentOnboardingPrompt);
    expect(storageWrite).not.toHaveBeenCalled();
    expect(window.location.href).toBe(initialUrl);
  });

  it.each([
    ["is refused", vi.fn().mockRejectedValue(new Error("permission denied"))],
    ["is unavailable", undefined],
  ])("selects the prompt when copying %s", async (_reason, writeText) => {
    const user = userEvent.setup();
    setClipboard(writeText);
    render(<AgentOnboarding />);

    await user.click(screen.getByRole("button", { name: "Copy agent prompt" }));

    const prompt = screen.getByLabelText<HTMLTextAreaElement>("Agent starter prompt");
    expect(screen.getByRole("status")).toHaveTextContent("copy it yourself");
    expect(prompt).toHaveFocus();
    expect(prompt.value.slice(prompt.selectionStart, prompt.selectionEnd)).toBe(agentOnboardingPrompt);
  });

  it("uses the same prompt and direct navigation in the no-JavaScript fallback", () => {
    const html = readFileSync(path.join(process.cwd(), "index.html"), "utf8");

    expect(html).toContain("<noscript>");
    expect(html.indexOf("<noscript>")).toBeLessThan(html.indexOf('<div id="root"></div>'));
    expect(html).toContain(agentOnboardingPrompt);
    expect(html).toContain(`href="${agentSkillUrl}"`);
    expect(html).toContain(`href="${docsUrl}"`);
    expect(html).toContain(`href="${releasePageUrl}"`);
  });
});
