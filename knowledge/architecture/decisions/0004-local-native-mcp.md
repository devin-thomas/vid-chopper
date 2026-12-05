# ADR 0004: Native local MCP as a third adapter

## Status

Accepted

## Context

ADR 0001 shares a Qt-free engine across GUI and CLI. Agents need structured local control without
shell-output scraping or the GUI.

## Alternatives Considered

CLI wrapper in Node/Python, MCP flag inside CLI, live GUI-owned server, native standalone stdio
adapter.

## Decision

Native C++20 standalone `VidChopperMCP` with stdio transport; one engine; no sideways dependencies.
Headless first, live GUI collaboration deferred. Bundle on supported desktop targets. Reuse pinned
JSON dependency; select protocol implementation through a bounded compatibility review.
Implementation is pending.

## Consequences

No network port, account, hosted processing or language runtime. Extract reusable
parsing/resolution/settings logic from CLI without breaking CLI/GUI contracts. Test MCP negotiation
and structured operations through real clients. Keep process runner platform code isolated.

## Migration Impact

Add `src/mcp`, native composition target and package artifacts; preserve ADR 0001 intent and
existing executable contracts. Earlier records are not rewritten.
