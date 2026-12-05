# ADR 0005: Non-destructive agent capability boundary

## Status

Accepted

## Context

The ordinary CLI forces Overwrite mode before it reads its settings file, and existing overwrite
modes can replace media; current manifest writer truncates a temporary name and removes/replaces
targets. Agent autonomy must not depend on repeated confirmation or settings hygiene alone.

## Alternatives Considered

Ask before each export; use Skip mode; trust agents to supply safe settings; enforce create-only
policy in shared services.

## Decision

MCP always uses non-destructive execution; safe CLI mode uses identical policy. Preserve existing
human GUI/ordinary CLI behavior. Existing files are never overwritten/deleted by agent capability.
Structured collision errors; agent may choose new destination if not fixed by user. Unique manifests
per Job; typed per-call settings cannot weaken safety. No additional VidChopper approval for
requested safe operations. Implementation is pending.

## Consequences

Need exclusive creation, private staging, no-replace publication, path alias checks, reservation and
race tests, including manifests and settings. Never use existing Ask callback or `-y` in safe mode.
Host permission and installation authorization are separate.

## Migration Impact

Extend engine/service policy and manifest writer without silently changing legacy behavior. Update
all skills, manifest consumers and tests; preserve previous artifact contents.
