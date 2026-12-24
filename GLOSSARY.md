# VidChopper Glossary

This glossary is the canonical vocabulary for VidChopper product and architecture discussions. The
definitions describe the domain independently of any user interface, command-line syntax, library,
storage layout, or code structure.

## Source

One input video.

## Chapter

An ordered intent containing a name, start, and end. A Chapter describes a requested portion of a
Source, not an output artifact.

## RenderedSegment

The produced media artifact for a Chapter. The word "clip" is reserved for user-facing copy; domain
documentation and architecture discussions use RenderedSegment.

## ChapterFile

A JSON or YAML serialization of Chapters and optional overrides.

## ChapterSource

The specification of Chapters for a Source: a ChapterFile, explicitly selected embedded chapters, or
inline Chapters supplied with the request.

## Job

One Source plus its resolved ChapterSource and plan, effective settings, planned paths, and
RenderedSegments.

## Batch

Multiple Jobs.

## ExportPlan

A resolved, validated description of one or more Jobs, including their intended output paths and
effective settings, before execution.

## ExportRun

One execution request for an ExportPlan containing one or more Jobs, tracked by an opaque run
identifier. An ExportRun is distinct from a Job: a Job describes one Source's work, and an ExportRun
is the act of executing a plan.

## OutputCollision

A planned destination that is already occupied, aliases a protected input, is duplicated within a
plan, or is reserved by another execution.

## Reservation

An exclusive claim to a destination while an ExportRun is preparing or executing.

## Manifest

A machine-readable record of a Job or Batch's execution, intended and actual paths, outcomes, and
verification evidence.

## Non-destructive execution

An execution policy that permits reading existing data and creating new artifacts but never replacing
or deleting preexisting user data.

## Window

An open VidChopper editor with at most one Source. It owns the Chapters it shows.

## Revision

An opaque name for one state of a Window's Chapters. Every change makes a new one, undo and redo included.

## EditBatch

One or more operations on a Window's Chapters that all apply or none do. It names the Revision it is based on and is one
step of the undo history.

## EditConflict

The refusal of an EditBatch because a Chapter it touches changed after the Revision it is based on.

## Architecture Decisions

Durable rationale for the system boundaries and support promise lives in the
[architecture decision record index](knowledge/architecture/decisions/README.md).
