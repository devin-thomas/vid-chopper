# ADR 0006: Process-scoped asynchronous ExportRuns

## Status

Accepted

## Context

Local encoding may last hours; agents need immediate handles, status, cancellation and
discoverability without a separate service.

## Alternatives Considered

Blocking calls, single run, persistent independent worker, process-local configurable worker pool.

## Decision

Process-local asynchronous runs, default concurrency two configurable, per-run
progress/cancel/results and list operation. Session history only. Shutdown cancels and reaps
children; no detached worker or restart recovery. Implementation is pending.

## Consequences

In-memory queue and registry, synchronized snapshots and native process-lifecycle controls. Use
separate ExportRun ID from existing per-Source Job semantics. Preserve completed media and report
partial work. Cross-instance output safety depends on exclusive publication, not merely registry
locks.

## Migration Impact

Add a reusable or MCP-owned scheduler without Qt or network dependencies. Existing GUI/CLI need not
use it.
