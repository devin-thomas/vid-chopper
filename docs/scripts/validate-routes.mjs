import { execFile } from "node:child_process";
import { createHash } from "node:crypto";
import { createServer } from "node:http";
import { readFile, readdir, stat } from "node:fs/promises";
import path from "node:path";
import { promisify } from "node:util";
import {
  assetPath,
  cacheControl,
  distDirectory,
  expectedHeadersText,
  expectedRedirectsText,
  fingerprintedAssetRoute,
  htmlCachePolicy,
  htmlPath,
  releaseChannelForVersion,
  repositoryRoot,
  routes,
} from "./site-contract.mjs";

const execFileAsync = promisify(execFile);
// Releases that publish the macOS DMG and standalone CLI archive beside the Windows ZIP.
const macReleaseVersions = ["1.2.0", "1.4.0"];
// Every other release ships Windows, macOS and Linux together, and is incomplete without all of its packages.
const releasesBeforeLinux = [
  "0.3.0-beta",
  "1.0.0",
  "1.1.0",
  "1.2.0",
  "1.4.0",
];

const argumentsList = process.argv.slice(2);
let remoteOrigin = null;

for (let index = 0; index < argumentsList.length; index += 1) {
  const argument = argumentsList[index];
  if (argument === "--origin") {
    if (remoteOrigin !== null || index + 1 >= argumentsList.length) {
      throw new Error("--origin requires exactly one HTTPS origin.");
    }
    const candidate = new URL(argumentsList[index + 1]);
    if (
      candidate.protocol !== "https:" ||
      candidate.username !== "" ||
      candidate.password !== "" ||
      candidate.pathname !== "/" ||
      candidate.search !== "" ||
      candidate.hash !== ""
    ) {
      throw new Error(
        "--origin must be an HTTPS origin without credentials, path, query, or hash.",
      );
    }
    remoteOrigin = candidate.origin;
    index += 1;
    continue;
  }
  throw new Error(`Unsupported route validator argument: ${argument}`);
}

const remoteMode = remoteOrigin !== null;
const routeAssets = new Map(routes.assets.map((asset) => [asset.route, asset]));
const observedAssets = new Map();
const observedHtml = new Map();
const requestNonce = Date.now().toString(36);
const deploymentMetadataRoutes = new Set([
  "/_headers",
  "/_redirects",
]);

const mimeTypes = new Map([
  [".css", "text/css; charset=utf-8"],
  [".html", "text/html"],
  [".js", "text/javascript; charset=utf-8"],
  [".json", "application/json; charset=utf-8"],
  [".png", "image/png"],
  [".svg", "image/svg+xml"],
  [".yaml", "application/yaml; charset=utf-8"],
]);

function fail(message) {
  throw new Error(message);
}

function assert(condition, message) {
  if (!condition) fail(message);
}

function sha256(bytes) {
  return createHash("sha256").update(bytes).digest("hex");
}

function normalizedContentType(value) {
  return value
    ?.split(";")
    .map((part) => part.trim().toLowerCase())
    .join("; ");
}

function contentTypeMatches(actual, expected) {
  const normalizedActual = normalizedContentType(actual);
  const normalizedExpected = normalizedContentType(expected);
  if (normalizedActual === normalizedExpected) return true;

  // Static hosts may omit HTML's redundant charset parameter. The document-level
  // declaration check below keeps this exception narrow and rejects conflicts.
  return (
    normalizedActual === "text/html" &&
    normalizedExpected === "text/html; charset=utf-8"
  );
}

function assertHtmlDeclaresUtf8(body, route) {
  const encodingPrefix = new TextDecoder().decode(body.subarray(0, 1024));
  assert(
    /<meta\s+charset=["']utf-8["']\s*\/?\s*>/i.test(encodingPrefix),
    `${route}: HTML must declare UTF-8 within its first 1024 bytes`,
  );
  try {
    return new TextDecoder("utf-8", { fatal: true }).decode(body);
  } catch {
    fail(`${route}: HTML body is not valid UTF-8`);
  }
}

function requestUrl(origin, route, cacheBust = true) {
  const url = new URL(route, origin);
  if (remoteMode && cacheBust) {
    url.searchParams.set("vidchopper_verify", requestNonce);
  }
  return url;
}

function parseHeaders(text) {
  const parsed = new Map();
  let currentRoute = null;
  for (const line of text.split(/\r?\n/)) {
    if (line.length === 0) {
      currentRoute = null;
      continue;
    }
    if (!line.startsWith("  ")) {
      currentRoute = line;
      if (parsed.has(currentRoute)) {
        fail(`Duplicate _headers route: ${currentRoute}`);
      }
      parsed.set(currentRoute, new Map());
      continue;
    }
    if (currentRoute === null) fail("_headers contains an orphan header line.");
    const separator = line.indexOf(":");
    if (separator < 3) fail(`Malformed _headers line: ${line}`);
    const name = line.slice(2, separator).trim().toLowerCase();
    const value = line.slice(separator + 1).trim();
    const headers = parsed.get(currentRoute);
    if (headers.has(name)) {
      fail(`Duplicate ${name} header for ${currentRoute}`);
    }
    headers.set(name, value);
  }
  return parsed;
}

const builtHeadersText = await readFile(
  path.join(distDirectory, "_headers"),
  "utf8",
);
assert(
  builtHeadersText === expectedHeadersText(),
  "Built _headers bytes do not match the route contract.",
);
assert(
  (await readFile(path.join(distDirectory, "_redirects"), "utf8")) ===
    expectedRedirectsText(),
  "Built _redirects bytes do not match the route contract.",
);
const builtHeaders = parseHeaders(builtHeadersText);
assert(
  builtHeaders.size === routes.assets.length + routes.htmlRoutes.length + 1,
  "Built _headers must cover every asset, every HTML route, and the bundle splat.",
);
assert(
  builtHeaders.get(fingerprintedAssetRoute)?.get("cache-control") ===
    cacheControl("immutable"),
  "Fingerprinted bundles must be cached immutably.",
);
for (const route of routes.htmlRoutes) {
  assert(
    builtHeaders.get(route)?.get("cache-control") ===
      cacheControl(htmlCachePolicy),
    `HTML route ${route} must revalidate instead of serving a cached document.`,
  );
}

function contentType(route, file) {
  return (
    builtHeaders.get(route)?.get("content-type") ??
    mimeTypes.get(path.extname(file)) ??
    "application/octet-stream"
  );
}

async function resolveRequest(route) {
  if (deploymentMetadataRoutes.has(route)) {
    return {
      file: path.join(distDirectory, "404.html"),
      status: 404,
      contentType: "text/html",
    };
  }

  const asset = routeAssets.get(route);
  if (asset) {
    const file = assetPath(distDirectory, route);
    return {
      file,
      status: 200,
      contentType: contentType(route, file),
      cacheControl: builtHeaders.get(route)?.get("cache-control"),
    };
  }

  if (routes.htmlRoutes.includes(route)) {
    return {
      file: htmlPath(distDirectory, route),
      status: 200,
      contentType: "text/html",
      cacheControl: builtHeaders.get(route)?.get("cache-control"),
    };
  }

  const exactFile = assetPath(distDirectory, route);
  try {
    if ((await stat(exactFile)).isFile()) {
      return {
        file: exactFile,
        status: 200,
        contentType: contentType(route, exactFile),
      };
    }
  } catch (error) {
    if (
      !(error instanceof Error) ||
      !("code" in error) ||
      error.code !== "ENOENT"
    ) {
      throw error;
    }
  }

  return {
    file: path.join(distDirectory, "404.html"),
    status: 404,
    contentType: "text/html",
  };
}

let server = null;
let origin = remoteOrigin;

if (!remoteMode) {
  server = createServer(async (request, response) => {
    try {
      if (request.method !== "GET" && request.method !== "HEAD") {
        response.writeHead(405).end();
        return;
      }

      const route = decodeURIComponent(
        new URL(request.url ?? "/", "http://artifact.local").pathname,
      );
      if (route.includes("..")) {
        response.writeHead(404).end();
        return;
      }

      const resolved = await resolveRequest(route);
      const body = await readFile(resolved.file);
      const headers = {
        "Content-Type": resolved.contentType,
        "Content-Length": String(body.length),
        ...(resolved.cacheControl
          ? { "Cache-Control": resolved.cacheControl }
          : {}),
      };
      response.writeHead(resolved.status, headers);
      response.end(request.method === "HEAD" ? undefined : body);
    } catch (error) {
      response.writeHead(500, { "Content-Type": "text/plain; charset=utf-8" });
      response.end(error instanceof Error ? error.message : String(error));
    }
  });

  await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
  const address = server.address();
  if (address === null || typeof address === "string") {
    fail("Artifact server did not expose a TCP port.");
  }
  origin = `http://127.0.0.1:${address.port}`;
}

async function fetchRoute(route, expectedStatus, expectedType) {
  const url = requestUrl(origin, route);
  const getResponse = await fetch(url, { redirect: "manual" });
  const getContentType = getResponse.headers.get("content-type");
  assert(
    getResponse.status === expectedStatus,
    `GET ${route}: expected ${expectedStatus}, got ${getResponse.status}`,
  );
  assert(
    contentTypeMatches(getContentType, expectedType),
    `GET ${route}: unexpected content type ${getContentType}`,
  );
  const body = new Uint8Array(await getResponse.arrayBuffer());

  const headResponse = await fetch(url, {
    method: "HEAD",
    redirect: "manual",
  });
  const headContentType = headResponse.headers.get("content-type");
  assert(
    headResponse.status === expectedStatus,
    `HEAD ${route}: expected ${expectedStatus}, got ${headResponse.status}`,
  );
  assert(
    contentTypeMatches(headContentType, expectedType),
    `HEAD ${route}: unexpected content type ${headContentType}`,
  );
  assert(
    normalizedContentType(headContentType) === normalizedContentType(getContentType),
    `HEAD ${route}: content type differs from GET`,
  );
  assert(
    (await headResponse.arrayBuffer()).byteLength === 0,
    `HEAD ${route}: response included a body`,
  );
  if (!remoteMode && expectedStatus === 200) {
    assert(
      headResponse.headers.get("content-length") === String(body.length),
      `HEAD ${route}: length drift`,
    );
  }
  return { body, headers: getResponse.headers };
}

async function verifyCanonicalRedirect(from, to) {
  const sourceUrl = requestUrl(origin, from);
  const response = await fetch(sourceUrl, { redirect: "manual" });
  assert(
    [301, 302, 307, 308].includes(response.status),
    `GET ${from}: expected redirect, got ${response.status}`,
  );
  const location = response.headers.get("location");
  assert(location !== null, `GET ${from}: redirect is missing Location`);
  const destination = new URL(location, sourceUrl);
  assert(
    destination.origin === new URL(origin).origin,
    `GET ${from}: redirect crossed the canonical origin`,
  );
  assert(
    destination.pathname === to,
    `GET ${from}: expected redirect to ${to}, got ${destination.pathname}`,
  );
}

function assertReleaseMetadata(release, packageVersion, schemaVersion) {
  const expectedTag = `v${packageVersion}`;
  const expectedChannel = releaseChannelForVersion(packageVersion);
  const expectedReleaseUrl = `https://github.com/devin-thomas/vid-chopper/releases/tag/${expectedTag}`;
  const expectedAssetName = `VidChopper-${packageVersion}-windows-x64.zip`;
  const expectedAssetUrl = `https://github.com/devin-thomas/vid-chopper/releases/download/${expectedTag}/${expectedAssetName}`;
  const expectedChecksumName = `${expectedAssetName}.sha256`;
  const expectedAssetNames = [expectedAssetName, expectedChecksumName];
  // The macOS DMG and standalone CLI archive joined the release set in 1.2.0.
  const everySystem = !releasesBeforeLinux.includes(packageVersion);
  if (everySystem || macReleaseVersions.includes(packageVersion)) {
    const macDmgName = `VidChopper-${packageVersion}-macos-arm64.dmg`;
    const macCliName = `VidChopper-${packageVersion}-macos-arm64-cli.tar.gz`;
    expectedAssetNames.push(
      macDmgName,
      `${macDmgName}.sha256`,
      macCliName,
      `${macCliName}.sha256`,
    );
  }
  if (everySystem) {
    for (const suffix of ["x64.deb", "x64.AppImage", "x64-cli.tar.gz"]) {
      const linuxName = `VidChopper-${packageVersion}-linux-${suffix}`;
      expectedAssetNames.push(linuxName, `${linuxName}.sha256`);
    }
  }
  // A release-ready record is hash-qualified and not yet published: it has no publication time and its assets are
  // "qualified". The publication commit moves it to "published" with a time.
  const releaseReady = release.publicationStatus === "release-ready";
  const publishedAt = new Date(release.publishedAt);

  assert(release.schemaVersion === 1, "Release schemaVersion drifted.");
  assert(release.version === packageVersion, "Release version drifted.");
  assert(release.tag === expectedTag, "Release tag drifted.");
  assert(
    release.channel === expectedChannel,
    `Release channel must be ${expectedChannel}.`,
  );
  if (releaseReady) {
    assert(
      release.publishedAt === null,
      "A release-ready record must not carry a publication time.",
    );
  } else {
    assert(
      release.publicationStatus === "published" &&
        !Number.isNaN(publishedAt.valueOf()) &&
        publishedAt.toISOString().replace(".000Z", "Z") ===
          release.publishedAt,
      "Release publishedAt must be canonical RFC 3339 UTC.",
    );
  }
  assert(
    /^[a-f0-9]{40}$/.test(release.sourceCommit ?? ""),
    "Release sourceCommit must be a full lowercase Git SHA.",
  );
  assert(release.releaseUrl === expectedReleaseUrl, "Release URL drifted.");
  assert(
    release.docsUrl === "https://vidchopper.app/docs",
    "Release docs URL drifted.",
  );
  assert(release.cliVersion === packageVersion, "CLI version drifted.");
  assert(
    release.chapterFileSchemaVersion === schemaVersion,
    "ChapterFile schema version disagrees with the published schema.",
  );
  assert(
    release.exportManifestSchemaVersion === 1,
    "Export manifest schema version drifted.",
  );
  assert(
    Array.isArray(release.assets) &&
      release.assets.length === expectedAssetNames.length,
    "Release must declare every published package and checksum asset.",
  );
  for (const [index, expectedName] of expectedAssetNames.entries()) {
    const asset = release.assets[index];
    const expectedUrl = `https://github.com/devin-thomas/vid-chopper/releases/download/${expectedTag}/${expectedName}`;
    assert(asset?.name === expectedName, "Release asset name drifted.");
    assert(asset?.url === expectedUrl, "Release asset URL drifted.");
    assert(
      Number.isSafeInteger(asset?.size) && asset.size > 0,
      "Release asset size must be a positive safe integer.",
    );
    assert(
      /^[a-f0-9]{64}$/.test(asset?.sha256 ?? ""),
      "Release asset SHA-256 must be 64 lowercase hexadecimal characters.",
    );
    assert(
      asset?.status === (releaseReady ? "qualified" : "published"),
      releaseReady
        ? "Release asset must be qualified."
        : "Release asset must be published.",
    );
  }
  return { expectedAssetUrl, expectedTag };
}

function tokenizePowerShell(line) {
  const tokens = [];
  for (const match of line.matchAll(/"([^"]*)"|'([^']*)'|(\S+)/g)) {
    tokens.push(match[1] ?? match[2] ?? match[3]);
  }
  return tokens;
}

function validateCliCommand(line, flagArity, liveContract) {
  const tokens = tokenizePowerShell(line);
  assert(
    tokens[0] === "&",
    `CLI example must use PowerShell call syntax: ${line}`,
  );
  assert(
    /^C:\\.*\\VidChopperCLI\.exe$/i.test(tokens[1] ?? ""),
    `CLI example must use an explicit absolute executable path: ${line}`,
  );
  const argumentsOnly = tokens.slice(2);
  const standaloneFlags = argumentsOnly.filter(
    (argument) => argument === "--version" || argument === "--help",
  );
  if (standaloneFlags.length > 0) {
    assert(
      argumentsOnly.length === 1 && standaloneFlags.length === 1,
      `${standaloneFlags[0]} must be a standalone invocation: ${line}`,
    );
    return standaloneFlags[0] === "--version" ? "version" : "help";
  }

  if (argumentsOnly[0] === "live") {
    assert(
      liveContract.commands.includes(argumentsOnly[1]),
      `CLI example uses an unknown live command: ${line}`,
    );
    for (const flag of argumentsOnly.filter((argument) => argument.startsWith("--"))) {
      assert(
        liveContract.source.includes(`"${flag}"`),
        `CLI example uses an unknown live option ${flag}: ${line}`,
      );
    }
    return "live";
  }

  const usesChop = argumentsOnly[0] === "chop";
  let index = usesChop ? 1 : 0;
  const positionals = [];
  let usesEmbedded = false;
  let sawOption = false;
  const seenFlags = new Set();
  while (index < argumentsOnly.length) {
    const token = argumentsOnly[index];
    if (!token.startsWith("--")) {
      assert(
        !sawOption,
        `CLI example places a positional after options: ${line}`,
      );
      positionals.push(token);
      index += 1;
      continue;
    }
    sawOption = true;
    assert(flagArity.has(token), `CLI example uses an unknown flag ${token}`);
    assert(!seenFlags.has(token), `CLI example repeats ${token}: ${line}`);
    seenFlags.add(token);
    const arity = flagArity.get(token);
    if (token === "--embedded") usesEmbedded = true;
    assert(
      index + arity < argumentsOnly.length,
      `CLI example omits a value for ${token}: ${line}`,
    );
    if (arity === 1) {
      const value = argumentsOnly[index + 1];
      assert(
        !value.startsWith("--"),
        `CLI example omits a value for ${token}: ${line}`,
      );
      if (token === "--aggregate-json" || token === "--aggregate-csv") {
        assert(
          /^C:\\/i.test(value),
          `${token} must use an explicit Windows output path: ${line}`,
        );
      }
    }
    index += arity + 1;
  }

  assert(
    !(usesChop && usesEmbedded),
    `The released chop form requires a ChapterFile, not --embedded: ${line}`,
  );

  assert(
    positionals.length === (usesEmbedded ? 1 : 2),
    `CLI example has an invalid positional/source shape: ${line}`,
  );
  assert(
    /^C:\\/i.test(positionals[0]),
    `CLI input must use an explicit Windows path: ${line}`,
  );
  if (!usesEmbedded) {
    assert(
      /^C:\\.*\.(json|ya?ml)$/i.test(positionals[1]),
      `CLI ChapterFile must use an explicit JSON/YAML path: ${line}`,
    );
  }
  if (usesChop) return "chop-config";
  return usesEmbedded ? "direct-embedded" : "direct-config";
}

try {
  for (const route of routes.htmlRoutes) {
    const { body, headers } = await fetchRoute(
      route,
      200,
      "text/html; charset=utf-8",
    );
    assert(
      headers.get("cache-control") === cacheControl(htmlCachePolicy),
      `${route}: HTML cache policy drift`,
    );
    const html = assertHtmlDeclaresUtf8(body, route);
    observedHtml.set(route, html);
    if (remoteMode) {
      const expectedBody = new Uint8Array(
        await readFile(htmlPath(distDirectory, route)),
      );
      assert(
        Buffer.compare(body, expectedBody) === 0,
        `${route}: published HTML differs from the candidate artifact`,
      );
    }
    assert(
      html.includes('<div id="root"></div>'),
      `${route}: missing React root`,
    );
    const canonicalRoute =
      route === "/features" ? "/?section=features" : route;
    const canonicalUrl = new URL(canonicalRoute, routes.canonicalOrigin).href;
    assert(
      html.includes(`rel="canonical" href="${canonicalUrl}"`),
      `${route}: canonical URL drift`,
    );
    const expectedTitle = routes.htmlTitles[route];
    assert(
      html.includes(`<title>${expectedTitle}</title>`),
      `${route}: document title drift`,
    );
    assert(
      html.includes(`property="og:title" content="${expectedTitle}"`),
      `${route}: Open Graph title drift`,
    );
  }

  for (const asset of routes.assets) {
    const { body, headers } = await fetchRoute(
      asset.route,
      200,
      asset.contentType,
    );
    const source = new Uint8Array(
      await readFile(path.resolve(repositoryRoot, asset.source)),
    );
    assert(
      Buffer.compare(body, source) === 0,
      `${asset.route}: published bytes differ from ${asset.source}`,
    );
    assert(
      headers.get("cache-control") === cacheControl(asset.cache),
      `${asset.route}: cache policy drift`,
    );
    if (asset.cache === "immutable") {
      assert(
        sha256(body) === asset.sha256,
        `${asset.route}: immutable digest drift`,
      );
    }
    observedAssets.set(asset.route, body);
  }

  const stableSchemaRoute = "/schemas/chapter-config/schema.json";
  const schema = JSON.parse(
    new TextDecoder().decode(observedAssets.get(stableSchemaRoute)),
  );
  const schemaVersion = schema?.properties?.version?.const;
  assert(
    Number.isSafeInteger(schemaVersion) && schemaVersion > 0,
    "Published schema must declare a positive integer version const.",
  );
  const versionedSchemaRoute =
    `/schemas/chapter-config/v${schemaVersion}/schema.json`;
  const stableSampleRoute = "/samples/chapter-config/chapter-config.json";
  const versionedSampleRoute =
    `/samples/chapter-config/v${schemaVersion}/chapter-config.json`;
  const stableYamlRoute = "/samples/chapter-config/chapter-config.yaml";
  const versionedYamlRoute =
    `/samples/chapter-config/v${schemaVersion}/chapter-config.yaml`;

  for (const [stable, versioned] of [
    [stableSchemaRoute, versionedSchemaRoute],
    [stableSampleRoute, versionedSampleRoute],
    [stableYamlRoute, versionedYamlRoute],
  ]) {
    assert(
      observedAssets.has(stable) && observedAssets.has(versioned),
      `${stable} and ${versioned} must both be published`,
    );
    assert(
      Buffer.compare(
        observedAssets.get(stable),
        observedAssets.get(versioned),
      ) === 0,
      `${stable} and ${versioned} must publish byte-identical aliases`,
    );
  }

  assert(
    schema.$id === new URL(versionedSchemaRoute, routes.canonicalOrigin).href,
    "Published ChapterFile schema has a stale $id.",
  );

  const sample = JSON.parse(
    new TextDecoder().decode(observedAssets.get(stableSampleRoute)),
  );
  assert(
    sample.version === schemaVersion,
    "Published sample ChapterFile version disagrees with the schema.",
  );
  assert(
    sample.$schema === schema.$id,
    "Published sample does not point at the canonical schema.",
  );

  const packageMetadata = JSON.parse(
    await readFile(path.join(repositoryRoot, "docs", "package.json"), "utf8"),
  );
  const versionedReleaseRoute = `/releases/v${packageMetadata.version}/manifest.json`;
  assert(
    observedAssets.has(versionedReleaseRoute),
    `Release route is missing for package version ${packageMetadata.version}.`,
  );
  const release = JSON.parse(
    new TextDecoder().decode(observedAssets.get(versionedReleaseRoute)),
  );
  assert(
    Buffer.compare(
      observedAssets.get("/releases/current.json"),
      observedAssets.get(versionedReleaseRoute),
    ) === 0,
    "/releases/current.json and the versioned manifest must be byte-identical aliases",
  );
  const { expectedAssetUrl, expectedTag } = assertReleaseMetadata(
    release,
    packageMetadata.version,
    schemaVersion,
  );

  assert(
    routes.delivery.htmlHandling === "drop-trailing-slash",
    "Canonical route style must keep /docs slash-free.",
  );
  assert(
    routes.delivery.notFoundHandling === "404-page",
    "Machine routes require strict 404-page delivery.",
  );

  const siteSource = await readFile(
    path.join(repositoryRoot, "docs", "src", "content", "site.ts"),
    "utf8",
  );
  const routerFiles = [
    "App.tsx",
    "components/shell.tsx",
    "lib/dom-safety.ts",
    "pages/docs-page.tsx",
    "pages/download-page.tsx",
    "pages/home-page.tsx",
    "pages/release-page.tsx",
    "router.tsx",
  ];
  const routerSources = new Map(
    await Promise.all(
      routerFiles.map(async (file) => [
        file,
        await readFile(path.join(repositoryRoot, "docs", "src", file), "utf8"),
      ]),
    ),
  );
  const sourceText = [siteSource, ...routerSources.values()].join("\n");
  const onboardingSource = await readFile(
    path.join(repositoryRoot, "docs", "src", "components", "agent-onboarding.tsx"),
    "utf8",
  );
  const domSafetyFile = "lib/dom-safety.ts";
  const routerSource = routerSources.get("router.tsx");
  const domSafetySource = routerSources.get(domSafetyFile);
  assert(
    !sourceText.includes("HashLink") && !sourceText.includes("useHash"),
    "Hash-only router APIs remain in site source.",
  );
  assert(
    !sourceText.includes('to="#/'),
    "Canonical site links must not emit hash routes.",
  );
  const expectedLegacyRoutes = {
    "build-from-source": "/docs/getting-started",
    architecture: "/docs",
    "coding-style": "/docs",
    "test-strategy": "/docs/manifests",
    "release-workflows": "/releases",
    "agent-knowledge-base": "/docs/safety",
  };
  assert(
    JSON.stringify(routes.legacyDocsRoutes) ===
      JSON.stringify(expectedLegacyRoutes),
    "Retired documentation route mappings drifted.",
  );
  for (const safeguard of [
    'window.location.hash.startsWith("#/")',
    "routeContract.legacyDocsRoutes",
    "event.defaultPrevented",
    "event.button !== 0",
    "event.metaKey",
    "event.ctrlKey",
    "event.shiftKey",
    "event.altKey",
    "target !== undefined",
    "pushHistoryEntry(to)",
  ]) {
    assert(
      routerSource.includes(safeguard),
      `Router navigation safeguard drifted: ${safeguard}`,
    );
  }
  for (const focusSafeguard of [
    'querySelector<HTMLElement>("[data-route-focus]")',
    "focusWithoutScroll(target)",
    "element.focus({ preventScroll: true })",
    "applyRouteMetadata(title, canonicalPath, siteUrl)",
  ]) {
    assert(
      sourceText.includes(focusSafeguard),
      `Route focus/search safeguard drifted: ${focusSafeguard}`,
    );
  }
  // Safari throws for unknown scroll enum values and for documents that mutate
  // history too often. Every such call must stay behind a guarded helper,
  // because an uncaught throw inside an effect unmounts the site entirely.
  for (const resilienceSafeguard of [
    "window.history.pushState",
    "window.history.replaceState",
    'behavior: "instant" as ScrollBehavior',
  ]) {
    assert(
      domSafetySource.includes(resilienceSafeguard),
      `Browser compatibility guard drifted: ${resilienceSafeguard}`,
    );
  }
  for (const [file, source] of routerSources) {
    if (file === domSafetyFile) continue;
    for (const rawCall of [
      "window.history.pushState",
      "window.history.replaceState",
      ".scrollIntoView(",
      "window.scrollTo(",
      ".focus({",
      "document.title",
    ]) {
      assert(
        !source.includes(rawCall),
        `${file} calls ${rawCall} outside lib/dom-safety.ts`,
      );
    }
  }
  for (const forbiddenDataSink of [
    "fetch(",
    "localStorage",
    "sessionStorage",
    "sendBeacon",
    "XMLHttpRequest",
    "URLSearchParams",
    "window.history",
  ]) {
    assert(
      !onboardingSource.includes(forbiddenDataSink),
      `Agent onboarding must not put prompt or media data in ${forbiddenDataSink}.`,
    );
  }

  const expectedSiteConstants = [
    'export const siteUrl = "https://vidchopper.app";',
    `export const releaseVersion = "${expectedTag}";`,
    `  "${expectedAssetUrl}";`,
    "export const docsUrl = `${siteUrl}/docs`;",
    "export const chapterFileSchemaUrl = `${siteUrl}/schemas/chapter-config/v1/schema.json`;",
    "export const chapterFileSampleUrl = `${siteUrl}/samples/chapter-config/v1/chapter-config.json`;",
    "export const agentSkillUrl = `${siteUrl}/agents/vidchopper/SKILL.md`;",
    `export const releaseMetadataUrl = \`\${siteUrl}/releases/v${packageMetadata.version}/manifest.json\`;`,
  ];
  for (const expected of expectedSiteConstants) {
    assert(
      siteSource.includes(expected),
      `Site release/link constant drifted: ${expected}`,
    );
  }

  const hardCodedLinks = [
    ...sourceText.matchAll(/<SiteLink[^>]*\bto="([^"]+)"/g),
  ].map((match) => match[1]);
  for (const link of hardCodedLinks) {
    const pathname = new URL(link, routes.canonicalOrigin).pathname;
    assert(
      routes.htmlRoutes.includes(pathname),
      `Internal link ${link} is missing from the HTML route contract`,
    );
  }

  const declaredDocsEntries = [
    ...siteSource.matchAll(
      /path: "(\/docs\/[a-z0-9-]+)",\s+title: "([^"]+)"/g,
    ),
  ].map((match) => ({ path: match[1], title: match[2] }));
  const declaredDocsPaths = declaredDocsEntries.map((entry) => entry.path);
  const contractDocsPaths = routes.htmlRoutes.filter((route) =>
    route.startsWith("/docs/"),
  );
  assert(
    JSON.stringify([...declaredDocsPaths].sort()) ===
      JSON.stringify([...contractDocsPaths].sort()),
    "Docs content paths and physical HTML routes disagree.",
  );
  for (const entry of declaredDocsEntries) {
    assert(
      routes.htmlTitles[entry.path] === `${entry.title} | VidChopper Docs`,
      `${entry.path}: route title disagrees with docs content`,
    );
  }

  const cliArguments = await readFile(
    path.join(repositoryRoot, "src", "cli", "cli_arguments.cpp"),
    "utf8",
  );
  const expectedUsageLines = [
    "VidChopperCLI.exe <input-video> <chapters.json|chapters.yaml> [options]",
    "VidChopperCLI.exe <input-video> --embedded [options]",
    "VidChopperCLI.exe chop <input-video> <chapters.json|chapters.yaml> [options]",
    "VidChopperCLI.exe live list|open|show|edit|undo|select|output|export|cancel|frames",
    "VidChopperCLI.exe agent status|register|unregister|manifest",
  ];
  const usageExpression = cliArguments.match(
    /auto cli_usage\(\) -> std::string \{\s*return ([\s\S]*?);\s*\}/,
  )?.[1];
  assert(usageExpression, "Could not parse cli_usage().");
  const usageText = [...usageExpression.matchAll(/"((?:\\.|[^"\\])*)"/g)]
    .map((match) => JSON.parse(`"${match[1]}"`))
    .join("");
  const usageLines = usageText.split("\n").map((line) => line.trim());
  const releasedUsageLines = usageLines.filter((line) =>
    line.startsWith("VidChopperCLI.exe "),
  );
  assert(
    JSON.stringify(releasedUsageLines) === JSON.stringify(expectedUsageLines),
    "Released CLI invocation forms drifted from the documented contract.",
  );
  assert(
    cliArguments.includes(
      'constexpr auto command_chop = std::string_view {"chop"};',
    ),
    "Released chop subcommand drifted.",
  );

  const liveContract = {
    commands: usageLines
      .find((line) => line.startsWith("VidChopperCLI.exe live "))
      .slice("VidChopperCLI.exe live ".length)
      .split("|"),
    source: await readFile(
      path.join(repositoryRoot, "src", "cli", "live_cli.cpp"),
      "utf8",
    ),
  };

  const flagArity = new Map();
  for (const line of usageLines) {
    const match = line.match(
      /^(?:-h,\s+)?(--[a-z0-9-]+)(?:\s+(<[^>]+>))?\s+/,
    );
    if (match) flagArity.set(match[1], match[2] ? 1 : 0);
  }
  // The options safe mode rejects by name (unsafe_flags) are not part of the usage text; every other flag is.
  const rejectedFlags = new Set(
    [
      ...(
        cliArguments.match(/unsafe_flags = std::array<std::string_view, \d+> \{([\s\S]*?)\};/)?.[1] ?? ""
      ).matchAll(/"(--[a-z0-9-]+)"/g),
    ].map((match) => match[1]),
  );
  const currentFlags = new Set(
    [...cliArguments.matchAll(/"(--[a-z0-9-]+)"/g)]
      .map((match) => match[1])
      .filter((flag) => !rejectedFlags.has(flag)),
  );
  assert(rejectedFlags.size > 0, "Could not parse the safe-mode rejected options.");
  assert(
    JSON.stringify([...currentFlags].sort()) ===
      JSON.stringify([...flagArity.keys()].sort()),
    `CLI usage text drifted from the flags in cli_arguments.cpp.`,
  );

  // The application release version and the agent-skill version are separate
  // streams. The skill set of a version is published once and then never
  // changes; earlier versions stay on their immutable routes.
  const skillVersion = "2.0.0";
  const skillProductVersion = "2.0.0";
  const skillContractVersion = 3;
  const skillNames = ["vidchopper", "vidchopper-cli", "vidchopper-mcp"];
  const packageName = "vidchopper-skills";
  const skillIndexRoute = "/.well-known/agent-skills/index.json";
  const skillRoutes = (name) => ({
    stable: `/agents/${name}/SKILL.md`,
    stableManifest: `/agents/${name}/manifest.json`,
    versioned: `/agents/${name}/v${skillVersion}/SKILL.md`,
    versionedManifest: `/agents/${name}/v${skillVersion}/manifest.json`,
    archive: `/agents/${name}/v${skillVersion}/${name}.zip`,
  });
  const packageManifestRoute = `/agents/${packageName}/manifest.json`;
  const versionedPackageManifestRoute = `/agents/${packageName}/v${skillVersion}/manifest.json`;
  const packageArchiveRoute = `/agents/${packageName}/v${skillVersion}/${packageName}.zip`;
  const expectedSkillRoutes = [
    ...skillNames.flatMap((name) => Object.values(skillRoutes(name))),
    packageManifestRoute,
    versionedPackageManifestRoute,
    packageArchiveRoute,
    skillIndexRoute,
  ];
  for (const route of expectedSkillRoutes) {
    assert(observedAssets.has(route), `Agent skill route is missing: ${route}`);
  }

  const mcpToolSources = [];
  for (const entry of await readdir(path.join(repositoryRoot, "src", "mcp"))) {
    if (/tool.*\.cpp$/.test(entry)) {
      mcpToolSources.push(
        await readFile(path.join(repositoryRoot, "src", "mcp", entry), "utf8"),
      );
    }
  }
  const mcpTools = mcpToolSources
    .flatMap((source) =>
      [...source.matchAll(/\.name = "([a-z_]+)",\s*\.description/g)].map(
        (match) => match[1],
      ),
    )
    .sort();
  assert(mcpTools.length === 20, "The MCP server must expose 20 tools.");
  const acceptedFlags = [...currentFlags].sort();

  const skillManifests = new Map();
  const decoder = new TextDecoder();
  for (const name of skillNames) {
    const routesOfSkill = skillRoutes(name);
    assert(
      Buffer.compare(
        observedAssets.get(routesOfSkill.stable),
        observedAssets.get(routesOfSkill.versioned),
      ) === 0,
      `${name}: stable and versioned skill bytes must be identical.`,
    );
    assert(
      Buffer.compare(
        observedAssets.get(routesOfSkill.stableManifest),
        observedAssets.get(routesOfSkill.versionedManifest),
      ) === 0,
      `${name}: stable and versioned manifests must be byte-identical aliases.`,
    );
    const skillBytes = observedAssets.get(routesOfSkill.versioned);
    const archiveBytes = observedAssets.get(routesOfSkill.archive);
    const manifest = JSON.parse(
      decoder.decode(observedAssets.get(routesOfSkill.versionedManifest)),
    );
    skillManifests.set(name, manifest);
    assert(
      manifest.skillName === name &&
        manifest.skillContractVersion === skillContractVersion &&
        manifest.skillVersion === skillVersion &&
        manifest.productVersion === skillProductVersion,
      `${name}: skill compatibility tuple drifted.`,
    );
    if (name === "vidchopper-cli") {
      assert(manifest.cliVersion === skillProductVersion, "CLI skill compatibility drifted.");
    }
    if (name === "vidchopper-mcp") {
      assert(manifest.mcpVersion === skillProductVersion, "MCP skill compatibility drifted.");
    }
    if (name !== "vidchopper") {
      assert(
        manifest.chapterFileSchemaVersion === schemaVersion &&
          manifest.exportManifestSchemaVersion === 1,
        `${name}: ChapterFile or export manifest schema version drifted.`,
      );
      assert(
        manifest.chapterFileSchemaSha256 ===
          sha256(observedAssets.get(versionedSchemaRoute)),
        `${name}: manifest ChapterFile schema digest drifted.`,
      );
    }
    assert(
      manifest.skillSha256 === sha256(skillBytes),
      `${name}: manifest SKILL.md digest drifted.`,
    );
    assert(
      manifest.skillArchiveSha256 === sha256(archiveBytes),
      `${name}: manifest archive digest drifted.`,
    );
    assert(
      manifest.repositoryPath === `.agents/skills/${name}/SKILL.md` &&
        /^[a-f0-9]{40}$/.test(manifest.sourceCommit),
      `${name}: skill source identity drifted.`,
    );
    assert(
      manifest.stableUrl ===
        new URL(routesOfSkill.stable, routes.canonicalOrigin).href &&
        manifest.versionedUrl ===
          new URL(routesOfSkill.versioned, routes.canonicalOrigin).href &&
        manifest.archiveUrl ===
          new URL(routesOfSkill.archive, routes.canonicalOrigin).href,
      `${name}: skill manifest URLs drifted.`,
    );
    const { stdout: sourceSkillBytes } = await execFileAsync(
      "git",
      [
        "-C",
        repositoryRoot,
        "show",
        `${manifest.sourceCommit}:${manifest.repositoryPath}`,
      ],
      { encoding: "buffer", maxBuffer: 2 * 1024 * 1024, windowsHide: true },
    );
    assert(
      Buffer.compare(skillBytes, sourceSkillBytes) === 0,
      `${name}: sourceCommit does not resolve to the published SKILL.md bytes.`,
    );
    const skillText = decoder.decode(skillBytes);
    assert(
      skillText.includes(`name: ${name}\n`) &&
        skillText.includes(
          `vidchopper.skill-contract-version: "${skillContractVersion}"`,
        ),
      `${name}: published skill frontmatter drifted.`,
    );
  }
  assert(
    JSON.stringify(skillManifests.get("vidchopper-cli").cliFlags) ===
      JSON.stringify(acceptedFlags),
    "vidchopper-cli manifest flags drifted from the released CLI.",
  );
  assert(
    JSON.stringify(skillManifests.get("vidchopper-mcp").tools) ===
      JSON.stringify(mcpTools),
    "vidchopper-mcp manifest tools drifted from the MCP server.",
  );
  const cliSkillText = decoder.decode(
    observedAssets.get(skillRoutes("vidchopper-cli").versioned),
  );
  assert(
    cliSkillText.includes("--non-destructive"),
    "The CLI skill must run exports with --non-destructive.",
  );

  assert(
    Buffer.compare(
      observedAssets.get(packageManifestRoute),
      observedAssets.get(versionedPackageManifestRoute),
    ) === 0,
    "Stable and versioned package manifests must be byte-identical aliases.",
  );
  const packageManifest = JSON.parse(
    decoder.decode(observedAssets.get(versionedPackageManifestRoute)),
  );
  assert(
    packageManifest.packageName === packageName &&
      packageManifest.skillContractVersion === skillContractVersion &&
      packageManifest.skillVersion === skillVersion &&
      packageManifest.productVersion === skillProductVersion &&
      packageManifest.packageArchiveSha256 ===
        sha256(observedAssets.get(packageArchiveRoute)) &&
      packageManifest.archiveUrl ===
        new URL(packageArchiveRoute, routes.canonicalOrigin).href,
    "Agent skill package manifest drifted.",
  );
  assert(
    JSON.stringify(packageManifest.skills.map((entry) => entry.name)) ===
      JSON.stringify(skillNames),
    "Agent skill package inventory drifted.",
  );
  for (const entry of packageManifest.skills) {
    const routesOfSkill = skillRoutes(entry.name);
    assert(
      entry.skillSha256 === sha256(observedAssets.get(routesOfSkill.versioned)) &&
        entry.skillArchiveSha256 ===
          sha256(observedAssets.get(routesOfSkill.archive)) &&
        entry.manifestSha256 ===
          sha256(observedAssets.get(routesOfSkill.versionedManifest)),
      `${entry.name}: package manifest digests drifted.`,
    );
  }

  const skillIndex = JSON.parse(
    decoder.decode(observedAssets.get(skillIndexRoute)),
  );
  assert(
    skillIndex.$schema ===
      "https://schemas.agentskills.io/discovery/0.2.0/schema.json" &&
      JSON.stringify(skillIndex.skills?.map((entry) => entry.name)) ===
        JSON.stringify(skillNames),
    "Agent skill discovery index drifted.",
  );
  for (const entry of skillIndex.skills) {
    assert(
      entry.type === "archive" &&
        entry.url === skillRoutes(entry.name).archive &&
        entry.digest ===
          `sha256:${skillManifests.get(entry.name).skillArchiveSha256}`,
      `Agent skill discovery index drifted for ${entry.name}.`,
    );
  }

  // Version 1.2.0 of the CLI skill stays immutable and never learns the
  // safe-mode flags. Its route digests are checked with every other
  // immutable asset above.
  const legacySkillManifest = JSON.parse(
    decoder.decode(observedAssets.get("/agents/vidchopper-cli/v1.2.0/manifest.json")),
  );
  assert(
    legacySkillManifest.skillContractVersion === 1 &&
      legacySkillManifest.cliVersion === "1.2.0",
    "The 1.2.0 agent skill tuple drifted.",
  );
  for (const flag of ["--non-destructive", "--output-directory", "--execution-id", "--json"]) {
    assert(
      !legacySkillManifest.cliFlags.includes(flag),
      `The 1.2.0 agent skill must not list ${flag}.`,
    );
  }

  const commandBlocks = [...siteSource.matchAll(/command: `([^`]*)`/gs)].map(
    (match) => match[1],
  );
  const cliLines = commandBlocks
    .flatMap((command) => command.split(/\r?\n/))
    .filter((line) => line.includes("VidChopperCLI.exe"));
  const documentedForms = new Set(
    cliLines.map((line) => validateCliCommand(line, flagArity, liveContract)),
  );
  for (const expectedForm of [
    "version",
    "direct-config",
    "direct-embedded",
    "chop-config",
    "live",
  ]) {
    assert(
      documentedForms.has(expectedForm),
      `Docs are missing the ${expectedForm} CLI invocation form.`,
    );
  }

  const tokenizedLines = cliLines.map(tokenizePowerShell);
  const hasDryRunExportPair = tokenizedLines.some((tokens) => {
    const dryRunIndex = tokens.indexOf("--dry-run");
    if (dryRunIndex === -1 || !tokens.includes("chop")) return false;
    const exportTokens = tokens.toSpliced(dryRunIndex, 1);
    return tokenizedLines.some(
      (candidate) =>
        candidate.length === exportTokens.length &&
        candidate.every((token, index) => token === exportTokens[index]),
    );
  });
  assert(
    hasDryRunExportPair,
    "Docs must show a chop dry-run and the identical approved export command.",
  );

  for (const deferred of routes.deferredAssets) {
    const { body } = await fetchRoute(
      deferred.route,
      404,
      "text/html; charset=utf-8",
    );
    assertHtmlDeclaresUtf8(body, deferred.route);
  }
  for (const route of routes.notFoundProbes) {
    const { body } = await fetchRoute(route, 404, "text/html; charset=utf-8");
    assertHtmlDeclaresUtf8(body, route);
  }

  const rootHtml = await readFile(
    path.join(distDirectory, "index.html"),
    "utf8",
  );
  assert(
    rootHtml.includes("<noscript>"),
    "Built root HTML is missing the no-JavaScript fallback.",
  );
  assert(
    rootHtml.indexOf("<noscript>") < rootHtml.indexOf('<div id="root"></div>'),
    "The no-JavaScript fallback must render before the empty React root.",
  );
  for (const fallbackContract of [
    "https://vidchopper.app/agents/vidchopper/SKILL.md",
    "discover my local VidChopper installation",
    "connect the appropriate interface",
  ]) {
    assert(
      rootHtml.includes(fallbackContract),
      `No-JavaScript agent prompt drifted: ${fallbackContract}`,
    );
  }
  // A client-rendered site shows nothing at all when its bundle never runs, so
  // every document ships an inline guard that reveals static starting points.
  assert(
    rootHtml.indexOf('<div id="root"></div>') <
      rootHtml.indexOf('<div id="boot-fallback" hidden>'),
    "The bootstrap fallback must follow the React root.",
  );
  for (const bootContract of [
    "window.__vidchopperBoot",
    "window.addEventListener(",
    "setTimeout(",
    "boot-fallback-reload",
  ]) {
    assert(
      rootHtml.includes(bootContract),
      `Bootstrap load guard drifted: ${bootContract}`,
    );
  }
  const mainSource = await readFile(
    path.join(repositoryRoot, "docs", "src", "main.tsx"),
    "utf8",
  );
  for (const mountContract of [
    "<AppErrorBoundary>",
    "markBootReady()",
    "markBootFailed(",
  ]) {
    assert(
      mainSource.includes(mountContract),
      `Application mount guard drifted: ${mountContract}`,
    );
  }

  const servedRootHtml = remoteMode ? observedHtml.get("/") : rootHtml;
  assert(servedRootHtml !== undefined, "Root HTML was not observed.");
  const assetReferences = [
    ...servedRootHtml.matchAll(/(?:href|src)="([^"]*\/assets\/[^"]+)"/g),
  ].map((match) => match[1]);
  assert(
    assetReferences.length > 0,
    "Built root HTML does not reference a hashed asset.",
  );
  const expectedAssetOrigin = new URL(origin).origin;
  const expectedAssetPrefix = "/assets/";
  for (const reference of assetReferences) {
    const assetUrl = new URL(reference, origin);
    assert(
      assetUrl.origin === expectedAssetOrigin &&
        assetUrl.username === "" &&
        assetUrl.password === "",
      `Built asset reference escaped the validation origin: ${reference}`,
    );
    assert(
      assetUrl.pathname.startsWith(expectedAssetPrefix) &&
        assetUrl.search === "" &&
        assetUrl.hash === "",
      `Built asset reference escaped ${expectedAssetPrefix}: ${reference}`,
    );
    const response = await fetch(assetUrl, {
      redirect: "manual",
    });
    assert(
      response.status === 200,
      `Built asset ${reference} returned ${response.status}`,
    );
    const assetRoute = assetUrl.pathname;
    assert(
      assetRoute.startsWith("/assets/"),
      `Built asset ${reference} could not be mapped to the candidate artifact`,
    );
    const [publishedAsset, candidateAsset] = await Promise.all([
      response.arrayBuffer().then((bytes) => new Uint8Array(bytes)),
      readFile(assetPath(distDirectory, assetRoute)).then(
        (bytes) => new Uint8Array(bytes),
      ),
    ]);
    assert(
      Buffer.compare(publishedAsset, candidateAsset) === 0,
      `Built asset ${reference} differs from the candidate artifact`,
    );
  }

  if (remoteMode) {
    await verifyCanonicalRedirect("/docs/", "/docs");
    await verifyCanonicalRedirect("/docs.html", "/docs");
    await verifyCanonicalRedirect("/docs/index.html", "/docs");
    await verifyCanonicalRedirect("/index.html", "/");
  }

  console.log(
    `Validated ${remoteMode ? `remote origin ${origin}` : "built artifact"}: ` +
      `${routes.htmlRoutes.length} HTML routes, ${routes.assets.length} static assets, ` +
      `${routes.deferredAssets.length + routes.notFoundProbes.length} strict 404 routes, ` +
      "GET/HEAD, source bytes, immutable digests, MIME, cache, metadata, links, and CLI examples.",
  );
} finally {
  if (server !== null) {
    await new Promise((resolve, reject) => {
      server.close((error) => (error ? reject(error) : resolve()));
      server.closeAllConnections();
    });
  }
}
