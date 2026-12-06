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
const releasesRoot = path.join(repositoryRoot, "packaging", "releases", "agent-skills");

// The v1.4.0 release shipped these two copies with an unquoted description that contains ": ". Released artifacts
// never change, so the canonical skills carry the fix and the next skill release replaces them.
const releasedWithUnquotedDescription = new Set([
  "v1.4.0/vidchopper/SKILL.md",
  "v1.4.0/vidchopper-mcp/SKILL.md",
]);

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

function listFiles(directory: string, fileName: string): string[] {
  const found: string[] = [];
  for (const entry of readdirSync(directory, { withFileTypes: true })) {
    const entryPath = path.join(directory, entry.name);
    if (entry.isDirectory()) {
      found.push(...listFiles(entryPath, fileName));
    } else if (entry.name === fileName) {
      found.push(entryPath);
    }
  }
  return found;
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
  });

  it("parses every released skill copy, except the two v1.4.0 copies that shipped with the defect", () => {
    const released = listFiles(releasesRoot, "SKILL.md").map((file) =>
      path.relative(releasesRoot, file).split(path.sep).join("/"),
    );
    expect(released.length).toBeGreaterThan(0);
    for (const exception of releasedWithUnquotedDescription) {
      expect(released, `${exception} is no longer released`).toContain(exception);
    }
    for (const relative of released) {
      if (releasedWithUnquotedDescription.has(relative)) {
        continue;
      }
      const parsed = parseStrictly(frontmatterOf(path.join(releasesRoot, relative)), relative) as Record<
        string,
        unknown
      >;
      expect(typeof parsed.description, `${relative} description`).toBe("string");
    }
  });
});
