# ADR 0014: Scene and Prefab Documents, Overrides by Diff, and Format Versioning

- **Status:** Accepted
- **Date:** 2026-11-14
- **Decision IDs:** D-12, D-13
- **Milestones:** M4-04 (consumed by M4-05, M4-06)

## Context

Levels and prefabs are edited by people (in `geeditor` and by hand), reviewed in
diffs, merged in version control, and loaded by the runtime. That needs:

1. A text format whose bytes are a pure function of the content, or "save, reload,
   save" produces noisy diffs and the M4 exit gate (bit-identical round trip) is
   meaningless.
2. Nested prefabs whose instances can change values without copying the prefab, so
   that editing the prefab still reaches every instance.
3. A way to change component layouts later without breaking saved levels.
4. A runtime that never parses this text (D-12).

## Decision

1. **One reflection registry** (`scene/reflection.h`) describes every component's
   properties, types, ranges and asset-reference types. JSON serialization, the
   binary component stream, the editor inspector and the prefab diff all read it,
   so they cannot disagree about what a component contains.
2. **Canonical JSON documents** (`ge.level` / `ge.prefab`, `format_version` 2):
   - Entities are addressed by stable integer ids. Paths (`IdPath`, written
     `"3/7/12"`) address entities inside prefab instances.
   - Members are written in a fixed order. Floats and doubles use the shortest
     lexeme that round-trips (`std::to_chars`). Unit quaternions are stored exactly
     as given, never renormalized. NaN and infinities are explicit strings.
   - The parser is strict: duplicate keys, trailing commas, control characters and
     excessive depth are errors, not warnings.
3. **Prefab instances store a diff, never a copy.** An instance names its prefab by
   GUID and records only property overrides, added and removed components, and
   removed entities. Capture diffs the live entities against the *pristine*
   prefab, so an edit that restores the prefab's value removes the override, and
   output stays canonical. Overrides apply inner to outer, so the outermost
   instance wins. Cycles, missing prefabs and over-deep nesting are reported, not
   silently flattened.
4. **Versioning at two levels.** The document has `format_version`. Each component
   object carries `$version` and has explicit upgrade steps (`upgradeComponentJson`),
   which also run on overrides. Legacy v1 declarative `.scene` files upgrade to v2
   on load. Tests pin each upgrade path with authentic fixtures
   (`tests/fixtures/legacy_v1`).
5. **The runtime loads cooked entity tables.** `gecook` flattens a document,
   expanding every prefab, into a parents-first entity table in `.gelevel` /
   `.geprefab` (GECK envelope, schema-versioned). The cooked binary component
   stream skips unknown properties and rejects trailing bytes. A component version
   mismatch at load time is an error asking for a recook; it is never guessed at.
   Artifact keys are salted with the component-registry signature, so changing a
   component's layout recooks every document that uses it.

## Consequences

- "Save, open, save" yields identical bytes. This is asserted by
  `m4-05 exit gate` (an editor-built level with nested prefab overrides), by the
  `geeditor_script_*` CTests through the real binary, and by a 2,000-entity
  determinism case.
- Editing a prefab updates every instance that does not override the edited
  property, with no migration step.
- A component layout change needs a version bump and an upgrade step. Skipping the
  bump is caught by the registry signature, because the cooked data changes key.
- Overrides cannot express reparenting an entity *inside* an instance. The editor
  refuses that edit instead of writing something it cannot reload.
