# ADR 0015: `geeditor` Architecture

- **Status:** Accepted
- **Date:** 2026-11-14
- **Decision IDs:** D-07 (Dear ImGui), D-12
- **Milestones:** M4-05

## Context

The editor has to be trustworthy enough to build shipping levels: every edit
undoable, saves canonical (ADR 0014), and play-testing unable to corrupt the
document. It also has to be testable in CI, where hosted runners have no GPU and
often no display.

## Decision

1. **Model/UI split.**
   - `geeditor_core` holds everything that decides behaviour: the document, the
     selection, the undo/redo stack, picking, gizmo math, the editor camera, the
     asset browser model, the source watcher, play-in-editor and the script console.
     It has no UI dependency, and the CPU suite tests it directly.
   - `geeditor_ui` (`tools/geeditor/app/editor_ui.*`) is a thin Dear ImGui
     (docking branch, `v1.93.0-docking`) shell over it. Every panel action calls an
     `EditorContext` method.
2. **Entities are addressed by document path (`IdPath`), never by ECS handle.**
   Undo and redo rebuild the scene from document snapshots, so ECS handles do not
   survive them. Paths do.
3. **Commands.**
   - Structural edits (create, delete, duplicate, reparent, add/remove component,
     make prefab) are `SnapshotCommand`s that store the canonical document text
     before and after. Undo is then exact by construction.
   - Property edits are `SetPropertyCommand`s. Consecutive edits that share a merge
     key (one inspector drag, one gizmo drag) collapse into a single undo step.
   - The stack has a memory budget and a state id, which drives dirty tracking.
4. **Play-in-editor uses a separate world.** Play snapshots the edit document into
   its own ECS and scene. Stop discards that world. The edit scene is never touched
   while playing.
5. **Edit, cook, see.**
   - The editor runs the cooker in-process into `<project>/.gecache`, and its
     viewport loads only cooked data, through the same `AssetSystem` as the game
     (D-12).
   - A `SourceWatcher` polls the project by size and mtime every 0.1 s. A change
     triggers an incremental cook and `AssetSystem::pollHotReload()`.
   - A material's control block holds the handles of the textures it references.
     That keeps those textures watched for hot reload while anything on screen uses
     them.
6. **Picking is CPU-side.** It ray-casts the cooked LOD0 geometry the renderer
   draws, read from the cook cache. Lights, cameras and spawn points are picked
   through an icon sphere. A transient model node resolves to the entity that owns
   it.
7. **Automation is a first-class input.** The script console (`--script`) issues
   the same `EditorContext` calls as the panels, one line per frame in the windowed
   editor. `--headless` runs it with no window, which is the shape CI uses.

## Consequences

- The M4 exit gates are tested through the editor itself, not around it.
  - Real-GL tests drive `EditorUi` with synthetic ImGui input: docked layout, click
    picking, a gizmo drag recorded as one undo step, and Ctrl+Z.
  - A texture edit on disk reaches the editor viewport in about 0.06 s.
  - `geeditor_script_windowed` and `geeditor_script_headless` build, save and
    re-save a level through the real binary, and the files must be byte-identical.
- The viewport image sits under an `InvisibleButton` that owns the mouse while a
  button is held. A drag therefore never becomes a window move or undock.
- Reparenting an entity inside a prefab instance is refused, because overrides
  cannot represent it (ADR 0014).
