"""Headless GameEngine level export (M4-06).

Exports the current (or given) .blend as a GLB with the ge_* custom properties,
for build machines and CI:

    blender -b level.blend -P tools/blender/export_level.py -- --output levels/arena.glb
    python3 tools/blender/export_level.py --blend level.blend --output levels/arena.glb   # bpy module

Then cook it: gecook --source <assets> --output <cache>
"""
import argparse
import os
import sys

import bpy

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ge_level_tools  # noqa: E402


def main(argv):
    if "--" in argv:
        argv = argv[argv.index("--") + 1:]
    else:
        argv = argv[1:]
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--blend", help="open this .blend first (bpy-module mode)")
    ap.add_argument("--output", required=True, help="output .glb path")
    ap.add_argument("--selected-only", action="store_true")
    args = ap.parse_args(argv)
    if args.blend:
        bpy.ops.wm.open_mainfile(filepath=args.blend)
    if not hasattr(bpy.types.Object, "ge_level"):
        ge_level_tools.register()
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    ge_level_tools.export_level(os.path.abspath(args.output), args.selected_only)
    print(f"[export_level] wrote {args.output}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
