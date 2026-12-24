"""Blender -> glTF -> gecook round trip (M4-06).

Builds a level in Blender through the GameEngine add-on, exports it with the
add-on's exporter, cooks it with gecook, and checks the cooked model through
`gecook --describe`. Runs with Blender's Python or the `bpy` module:

    blender -b --factory-startup -P tests/blender/blender_level_roundtrip.py -- \
        --gecook build/dev-debug/tools/gecook/gecook --work /tmp/ge_blender
    python3 tests/blender/blender_level_roundtrip.py --gecook ... --work ...   # bpy module
"""
import argparse
import json
import math
import os
import shutil
import subprocess
import sys

import bpy

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(REPO, "tools", "blender"))
import ge_level_tools  # noqa: E402

CRATE_PREFAB = """{
  "format": "ge.prefab", "format_version": 2, "name": "Crate",
  "entities": [{"id": 1, "parent": [], "components": {
    "Name": {"$version": 1, "value": "Crate"},
    "Transform": {"$version": 1, "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]}}}]
}
"""

failures = []


def check(cond, what):
    print(("  ok   " if cond else "  FAIL ") + what)
    if not cond:
        failures.append(what)


def build_level():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    ge_level_tools.register()
    scene = bpy.context.scene

    bpy.ops.mesh.primitive_plane_add(size=20.0, location=(0.0, 0.0, 0.0))
    floor = bpy.context.active_object
    floor.name = "Floor"
    floor.ge_level.collider = "mesh"
    floor.ge_level.nav = "walkable"
    floor.ge_level.nav_area = 3

    bpy.ops.mesh.primitive_cube_add(size=1.0, location=(-3.0, -1.0, 0.5))
    crate = bpy.context.active_object
    crate.name = "CrateSpawner"
    crate.ge_level.collider = "box"
    crate.ge_level.collider_layer = 2
    crate.ge_level.prefab = "../prefabs/crate.prefab"
    crate.ge_level.components = json.dumps(
        {"TriggerVolume": {"halfExtents": [1, 2, 3], "tag": "pickup"}})

    bpy.ops.mesh.primitive_cube_add(size=2.0, location=(6.0, 0.0, 1.0))
    proxy = bpy.context.active_object
    proxy.name = "CollisionProxy"
    proxy.ge_level.collider = "convex"
    proxy.ge_level.is_static = False
    proxy.ge_level.hidden = True

    bpy.ops.mesh.primitive_plane_add(size=2.0, location=(20.0, 0.0, 0.0))
    ramp = bpy.context.active_object
    ramp.name = "SteepRamp"
    ramp.rotation_euler = (math.radians(70.0), 0.0, 0.0)
    ramp.ge_level.nav = "walkable"

    # Through the add-on's operator, as an artist would.
    scene.cursor.location = (4.0, 2.0, 0.0)
    bpy.ops.ge.add_spawn_point(team=1, tag="blue")

    # A hand-typed property, no panel involved: must survive export untouched.
    bpy.ops.object.empty_add(location=(0.0, 0.0, 3.0))
    marker = bpy.context.active_object
    marker.name = "HandTyped"
    marker["ge_components"] = '{"Rotator": {"degreesPerSecond": 30}}'

    light_data = bpy.data.lights.new("Lamp", type="POINT")
    light = bpy.data.objects.new("Lamp", light_data)
    scene.collection.objects.link(light)
    light.location = (0.0, 0.0, 4.0)


def main(argv):
    argv = argv[argv.index("--") + 1:] if "--" in argv else argv[1:]
    ap = argparse.ArgumentParser()
    ap.add_argument("--gecook", required=True)
    ap.add_argument("--work", required=True)
    args = ap.parse_args(argv)

    src = os.path.join(args.work, "src")
    cache = os.path.join(args.work, "cache")
    shutil.rmtree(args.work, ignore_errors=True)
    os.makedirs(os.path.join(src, "levels"))
    os.makedirs(os.path.join(src, "prefabs"))
    with open(os.path.join(src, "prefabs", "crate.prefab"), "w") as f:
        f.write(CRATE_PREFAB)

    print(f"Blender {bpy.app.version_string}")
    build_level()
    glb = os.path.join(src, "levels", "blender_arena.glb")
    ge_level_tools.export_level(glb)
    check(os.path.getsize(glb) > 0, "add-on exported a GLB")

    cooked = subprocess.run([args.gecook, "--source", src, "--output", cache],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    print(cooked.stdout)
    check(cooked.returncode == 0, "gecook cooked the Blender export")
    if cooked.returncode != 0:
        return 1
    desc = subprocess.run([args.gecook, "--output", cache, "--describe", "levels/blender_arena.glb"],
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    check(desc.returncode == 0, "gecook --describe")
    model = json.loads(desc.stdout)
    nodes = {n["name"]: n for n in model["nodes"]}
    shapes = model["collision_shapes"]
    print(json.dumps({k: model[k] for k in ("schema_version", "lights", "meshes", "nav")}, indent=1))

    check(model["schema_version"] == 2, "cooked scene schema 2")
    check(set(nodes) >= {"Floor", "CrateSpawner", "CollisionProxy", "SteepRamp",
                         "SpawnPoint_1", "HandTyped", "Lamp"}, "every Blender object is a node")
    fl = nodes["Floor"]
    check(fl["collision_shape"] >= 0 and shapes[fl["collision_shape"]]["kind"] == "TriangleMesh"
          and shapes[fl["collision_shape"]]["triangles"] == 2, "Floor: triangle-mesh collider")
    check(fl["nav_area"] == "walkable" and fl["nav_area_id"] == 3, "Floor: walkable area 3")
    cr = nodes["CrateSpawner"]
    box = shapes[cr["collision_shape"]]
    check(box["kind"] == "Box" and box["layer"] == 2 and
          all(abs(h - 0.5) < 1e-4 for h in box["half_extents"]), "CrateSpawner: fitted box, layer 2")
    check("prefab" in cr, "CrateSpawner: ge_prefab resolved to a GUID")
    check(cr["components"].get("TriggerVolume", {}).get("tag") == "pickup",
          "CrateSpawner: TriggerVolume component")
    px = nodes["CollisionProxy"]
    hull = shapes[px["collision_shape"]]
    check(px["editor_only"] and hull["kind"] == "ConvexHull" and hull["points"] == 8 and
          not hull["static"], "CollisionProxy: hidden dynamic convex hull (8 welded points)")
    sp = nodes["SpawnPoint_1"]
    check(sp["components"].get("SpawnPoint") == {"team": 1, "tag": "blue"},
          "SpawnPoint_1: SpawnPoint{team 1, blue} via add-on operator")
    # Blender Z-up (4, 2, 0) -> glTF Y-up (4, 0, -2).
    t = sp["translation"]
    check(abs(t[0] - 4) < 1e-5 and abs(t[1]) < 1e-5 and abs(t[2] + 2) < 1e-5,
          "SpawnPoint_1: Y-up conversion")
    check(nodes["HandTyped"]["components"].get("Rotator", {}).get("degreesPerSecond") == 30,
          "HandTyped: hand-typed ge_components exported untouched")
    nav = model["nav"]
    check(nav["triangles"] == 4 and nav["walkable_triangles"] == 2,
          "nav input: floor walkable, 70-degree ramp rejected")
    check(model["lights"] == 1 and nodes["Lamp"]["light"] == 0, "point light via KHR_lights_punctual")

    print(f"{len(failures)} failure(s)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
