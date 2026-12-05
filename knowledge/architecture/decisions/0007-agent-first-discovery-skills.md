# ADR 0007: Conversational acquisition and three-skill routing

## Status

Accepted

## Context

Existing CLI skill is versioned, hosted and packaged; GUI setup alone would impose unnecessary
manual work.

## Alternatives Considered

GUI-only installer, manual configuration instructions, MCP-only skill, umbrella and two specialized
skills.

## Decision

Bundle and host `vidchopper`, `vidchopper-cli`, `vidchopper-mcp`, plus installable multi-skill
package. Router discovers local interfaces, prefers CLI for simple one-shot work and MCP for
structured/asynchronous work, honors explicit requests. Client detection/registration available to
agent and GUI; explicit setup request authorizes supported scoped registration subject to host
permissions. Inherit CLI preferences but never unsafe overrides. No redundant safe-export
confirmation. Implementation is pending.

## Consequences

Share discovery/registration logic, verify actual client compatibility, retain offline exact-version
copies, guard against config clobbering and unknown host mutation. Website copyable prompt points to
umbrella skill. No claim of universal hot reload or remote local access.

## Migration Impact

Amend the current CLI skill design and version contracts; old 1.2.0 skill remains immutable, new
compatible release uses safe CLI behavior. Extend release staging, discovery, docs, tests and
checksums.
