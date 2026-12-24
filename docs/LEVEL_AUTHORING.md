# Level authoring (M4-06)

Blender is the geometry tool; `gecook` turns what it exports into engine data.
This page is the contract between the two, and matches what the cooker actually
reads and what `tests/m4_level_authoring_tests.cpp` asserts.

## The pipeline

```
Blender scene
  └─ GameEngine add-on (tools/blender/ge_level_tools)   optional: types the ge_* properties
      └─ export_level.py → .glb                          custom properties become node extras
          └─ gecook --source <project>/src --output <cache>
              └─ .gescene (versioned binary) + collider and nav geometry
                  └─ geeditor / AssetSystem
```

Blender is never required at build or run time. The add-on is convenience: every
property it writes is a plain object custom property, so hand-typed values work
identically. `tests/blender/blender_level_roundtrip.py` builds a level in
Blender, exports it, cooks it, and inspects the result.

Headless export:

```bash
blender -b level.blend -P tools/blender/export_level.py -- --output levels/arena.glb
python3 tools/blender/export_level.py --blend level.blend --output levels/arena.glb   # bpy module
```

## Property contract

Set these on any object. In Blender's glTF exporter, enable **Custom Properties**
so they land in the node's `extras` object.

| Property | Type | Meaning |
| --- | --- | --- |
| `ge_components` | JSON object string | Engine components to add: `{"SpawnPoint": {"team": 1}}` |
| `ge_collider` | enum | `box`, `sphere`, `capsule`, `convex`, `mesh`, or `none` |
| `ge_collider_layer` | int | Collision layer for the baked collider |
| `ge_collider_trigger` | bool | Collider is a trigger volume, not solid |
| `ge_static` | bool | Static geometry (default `true`) |
| `ge_nav` | enum | `walkable`, `obstacle`, or `ignore` |
| `ge_nav_area` | int 0–63 | Walkable area id |
| `ge_prefab` | string | Prefab asset path (relative to the export) or GUID; the node becomes a prefab instance |
| `ge_hidden` | bool | Authoring helper such as a collision proxy: cooked but not rendered |

Unknown or malformed values fail the cook with the offending node name rather
than being ignored, so a typo never silently ships.

## What the cook produces

- **Components** — `ge_components` is validated against the component registry
  and written into the cooked scene, so an editor-open level has the same
  components the artist authored.
- **Collision** — `ge_collider` becomes a baked shape. Primitives are fitted to
  the object bounds; `convex` and `mesh` weld the triangulated soup first. The
  output is consumed by the physics step at M5.
- **Navigation input** — `ge_nav` and `ge_nav_area` mark triangles walkable,
  obstacle, or ignored. Triangles steeper than the walkable limit are marked
  unwalkable so the runtime bake at M7 does not have to rediscover them.
- **Placement** — a node with `ge_prefab` becomes an instance; its world
  transform is preserved in double precision (`D-13`).

## Editor placement

`geeditor` does the same thing interactively: drag an asset from the Asset
Browser into the viewport, or use the script console.

```text
place levels/arena.gltf at=10,0,5
instantiate prefabs/turret.prefab at=2,0,0
make_prefab $last prefabs/covered_turret.prefab
```

`place` on a model creates an entity with `Model`; on a prefab it creates an
instance. `make_prefab` replaces the selected subtree with an instance and keeps
the original file, so undo restores the subtree without deleting the new asset.

## Bake hooks

Collision and nav baking are pluggable (`tools/gecook/include/gecook/bake_hooks.h`).
Replacing a hook recooks the affected assets and records the provenance, which is
what makes an M5 physics change trigger a correct rebake without a full clean.

## Verifying

```bash
ctest --test-dir build -L cpu -R engine_tests
```

The `m4-06` cases cover the collision and nav hooks, the `ge_*` → component
contract against a real glTF file, cook failure on invalid properties, hook
replacement provenance, and a level cook that bakes colliders and nav entities.

The add-on itself is tested inside Blender. `tests/blender/blender_level_roundtrip.py`
builds a level in Blender, exports it with the add-on's operator, cooks it with
`gecook --describe`, and checks every `ge_*` property arrived (16 checks). Point
CMake at a Python with the `bpy` module, or at a Blender executable, and run the
`blender` label:

```bash
python3.13 -m venv .venv-bpy && .venv-bpy/bin/pip install bpy==5.3.0
cmake --preset dev-debug -DGE_BLENDER_PYTHON=$PWD/.venv-bpy/bin/python
# or: -DGE_BLENDER_EXECUTABLE=/path/to/blender
ctest --preset dev-debug -L blender
```

CI's `blender` job runs exactly this with `bpy==5.3.0`.
