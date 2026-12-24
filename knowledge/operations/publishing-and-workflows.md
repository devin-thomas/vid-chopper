# Publishing And Workflows

The detailed local-to-release evidence contract is the
[verification and release engineering guide](../../docs/verification-and-release-engineering.md).

## Current Published State

- Branch: `main`
- Current stable tag: `v2.0.0`
- Release URL: `https://github.com/devin-thomas/vid-chopper/releases/tag/v2.0.0`
- Release assets: six packages for Windows, macOS and Linux, each with a `.sha256` file
- Sizes, hashes and source commit: `packaging/releases/2.0.0.json`
- Release target commit: `520103b4374674c09a5f91a334c47c4272187f60`
- Published at: `2026-12-24T22:44:46Z`
- Checks that ran: `docs/2.0.0-release-evidence.md`
- Canonical docs URL: `https://vidchopper.app/docs`

## CI Workflow

File: `.github/workflows/ci.yml`

It runs on every pull request and every push to `main`. `changes` reads the changed paths and skips the jobs that the
change can't affect.

Jobs:

- `lint`
  - Ubuntu 24.04
  - pinned `clang-format` and `clang-tidy`
  - formatting check over `src` and `tests`
  - core-only `clang-tidy`
- `core-tests`
  - Windows
  - installs `ffmpeg`
  - configures/builds `core-release`
  - runs `fast` and `slow` tests
- `gui-build`
  - Windows
  - installs Qt 6.9
  - configures/builds `windows-gui-release`
- `unix-core-tests` and `unix-gui-build`
  - macOS 15, macOS 26 and Ubuntu 24.04
  - the same core tests and app build as on Windows
- `agent-skill-check`
  - Ubuntu 24.04 and Windows
  - compares the agent skill artifacts with their source
- `docs-check`
  - Ubuntu 24.04
  - tests, type checks and builds the site

## Releases

No workflow builds or publishes a release. The packages are built and checked on local machines, and the
[candidate, publication and remote acceptance checklists](../../docs/verification-and-release-engineering.md#candidate-publication-and-remote-verification)
give the order.

## Cloudflare Pages Workflow

File: `.github/workflows/cloudflare.yml`

The docs build targets the root-hosted site and validates physical HTML routes, byte-identical
machine assets, `GET`/`HEAD`, content types, cache policy, and strict machine-route 404s. HTML
routes are flat `route.html` files so Cloudflare Pages serves them without a trailing slash, and the
root `404.html` keeps Pages from falling back to the SPA shell, which would turn missing machine
resources into false HTML successes.

Every push to `main` that touches site inputs publishes `vidchopper.app` automatically; it can also
be dispatched manually on `main`. Using the `cloudflare-environment` GitHub environment, it installs
the pinned dependencies, checks the Pages credentials, validates deterministic skill artifacts, runs
frontend tests, builds and audits the canonical static artifact, uploads it with
`wrangler pages deploy`, and runs the cache-busted remote validator.

Credentials, manual deploys, previews, routing, and rollback are documented in
`knowledge/operations/cloudflare-production.md`. The former GitHub Pages mirror is retired.

## Local Validation Reality

Reliable local path:

```powershell
cmake --preset core-release
cmake --build --preset core-release
ctest --test-dir build/core-release -C Release -L fast --output-on-failure
```

GUI path:

```powershell
cmake --preset windows-gui-release
cmake --build --preset windows-gui-release
```

Site path:

```powershell
cd docs
npm ci
npm run build
npm run preview -- --host 127.0.0.1 --port 4173
```

The same contract checks any Cloudflare Pages preview or the production origin:

```powershell
node scripts/validate-routes.mjs --origin https://my-change.vidchopper.pages.dev
```

Remote mode verifies the deployed origin's `GET`/`HEAD`, raw bytes, MIME/cache headers, redirects,
strict `404` behavior, immutable digests, metadata, links, and released CLI examples. It is live
acceptance evidence; the local artifact server is not.

The GUI build still depends on a locally installed Qt 6 SDK. If local Qt is absent, the remote `gui-build`
job is the source of truth for the full desktop build.
