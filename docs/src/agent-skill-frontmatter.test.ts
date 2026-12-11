// @vitest-environment node
import { existsSync, readdirSync, readFileSync } from "node:fs";
import path from "node:path";
import { describe, expect, it } from "vitest";
import { parseDocument } from "yaml";

// Skill servers and agent hosts read the frontmatter of every SKILL.md with a strict YAML parser. A plain value that
// contains ": " is read as a nested mapping and the whole skill is dropped, so every skill must parse without errors.
// Tests run from docs/, so the repository root is its parent.
const repositoryRoot = path.resolve(process.cwd(), "..");
const skillsRoot = path.join(repositoryRoot, ".agents", "skills");
const siteRoutes = JSON.parse(readFileSync(path.join(repositoryRoot, "docs", "routes.json"), "utf8")) as {
  assets: Array<{ route: string; source: string }>;
};

const maximumDescriptionLength = 1024;

function frontmatterOf(file: string): string {
  const text = readFileSync(file, "utf8");
  const match = /^---\n([\s\S]*?)\n---\n/.exec(text);
  if (match === null || match[1] === undefined) {
    throw new Error(`${file} has no frontmatter block.`);
  }
  return match[1];
}

function parseStrictly(source: string, label: string): unknown {
  const document = parseDocument(source, { version: "1.2", strict: true, uniqueKeys: true });
  const problems = [...document.errors, ...document.warnings].map((problem) => problem.message);
  expect(problems, `${label} must parse as YAML without errors or warnings`).toEqual([]);
  return document.toJS();
}

const skillNames = readdirSync(skillsRoot, { withFileTypes: true })
  .filter((entry) => entry.isDirectory())
  .map((entry) => entry.name)
  .sort();

describe("agent skill frontmatter", () => {
  it("finds the three first-party skills", () => {
    expect(skillNames).toEqual(["vidchopper", "vidchopper-cli", "vidchopper-mcp"]);
  });

  describe.each(skillNames)("%s", (skill) => {
    const skillFile = path.join(skillsRoot, skill, "SKILL.md");

    it("parses as strict YAML with the required fields", () => {
      const parsed = parseStrictly(frontmatterOf(skillFile), `${skill}/SKILL.md`) as Record<string, unknown>;
      expect(parsed.name).toBe(skill);
      expect(typeof parsed.description).toBe("string");
      expect((parsed.description as string).trim()).not.toBe("");
      expect((parsed.description as string).length).toBeLessThanOrEqual(maximumDescriptionLength);
      expect(parsed.license).toBe("MIT");
      const metadata = parsed.metadata as Record<string, unknown>;
      expect(Object.keys(metadata).length).toBeGreaterThan(0);
      for (const [key, value] of Object.entries(metadata)) {
        expect(typeof value, `metadata ${key} must be a string`).toBe("string");
      }
    });

    it("parses its agent interface file as strict YAML", () => {
      const interfaceFile = path.join(skillsRoot, skill, "agents", "openai.yaml");
      expect(existsSync(interfaceFile)).toBe(true);
      parseStrictly(readFileSync(interfaceFile, "utf8"), `${skill}/agents/openai.yaml`);
    });

    // The route validator checks that stable and current versioned copies match.
    it("parses the published stable skill as strict YAML", () => {
      const route = `/agents/${skill}/SKILL.md`;
      const asset = siteRoutes.assets.find((entry) => entry.route === route);
      if (asset === undefined) {
        throw new Error(`Missing published skill route: ${route}`);
      }
      const source = path.join(repositoryRoot, asset.source);
      const parsed = parseStrictly(frontmatterOf(source), route) as Record<string, unknown>;
      expect(parsed.name).toBe(skill);
      expect(typeof parsed.description).toBe("string");
    });
  });
});
