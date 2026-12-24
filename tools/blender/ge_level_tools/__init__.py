# tools/blender/ge_level_tools/__init__.py
# GameEngine level-authoring add-on for Blender (M4-06).
#
# Blender is the level geometry tool; gecook turns the exported glTF into
# engine data. This add-on gives artists a typed panel for the engine's custom
# properties and an exporter with the settings gecook expects. Everything it
# writes is a plain object custom property named `ge_*`, which Blender's glTF
# exporter emits as node `extras` when "Custom Properties" is enabled, so the
# same properties can also be typed by hand without the add-on.
#
# Property contract (read by gecook, docs/LEVEL_AUTHORING.md):
#   ge_components        JSON object: {"SpawnPoint": {"team": 1}, ...}
#   ge_collider          box | sphere | capsule | convex | mesh | none
#   ge_collider_layer    int (collision layer)
#   ge_collider_trigger  bool
#   ge_static            bool (default true)
#   ge_nav               walkable | obstacle | ignore
#   ge_nav_area          int 0..63 (walkable area id)
#   ge_prefab            prefab asset path (relative to the exported file) or GUID
#   ge_hidden            bool: authoring helper (collision proxy), not rendered
bl_info = {
    "name": "GameEngine Level Tools",
    "author": "GameEngine contributors",
    "version": (1, 0, 0),
    "blender": (4, 2, 0),
    "location": "Properties > Object > GameEngine, File > Export > GameEngine Level (.glb)",
    "description": "Author ge_* custom properties and export levels for gecook (M4-06)",
    "category": "Import-Export",
}

import json

import bpy
from bpy.props import BoolProperty, EnumProperty, IntProperty, PointerProperty, StringProperty
from bpy_extras.io_utils import ExportHelper

COLLIDER_ITEMS = [
    ("none", "None", "No collider"),
    ("box", "Box", "Box fitted to the object's mesh bounds"),
    ("sphere", "Sphere", "Sphere fitted to the mesh"),
    ("capsule", "Capsule", "Upright capsule fitted to the mesh"),
    ("convex", "Convex Hull", "Convex hull of the mesh vertices"),
    ("mesh", "Triangle Mesh", "Exact triangles (static geometry)"),
]
NAV_ITEMS = [
    ("ignore", "Ignore", "Not part of the navigation mesh"),
    ("walkable", "Walkable", "Agents may walk on this surface"),
    ("obstacle", "Obstacle", "Blocks navigation"),
]
GE_KEYS = (
    "ge_components",
    "ge_collider",
    "ge_collider_layer",
    "ge_collider_trigger",
    "ge_static",
    "ge_nav",
    "ge_nav_area",
    "ge_prefab",
    "ge_hidden",
)


def _set_or_clear(obj, key, value, default):
    if value == default:
        if key in obj.keys():
            del obj[key]
    else:
        obj[key] = value


def validate_object(obj):
    """Returns a list of human-readable problems with the object's ge_* data."""
    problems = []
    p = obj.ge_level
    if not p.managed:
        return problems  # hand-typed properties are validated by gecook
    if p.components.strip():
        try:
            data = json.loads(p.components)
        except ValueError as exc:
            problems.append(f"{obj.name}: components are not valid JSON ({exc})")
        else:
            if not isinstance(data, dict) or not all(isinstance(v, dict) for v in data.values()):
                problems.append(f"{obj.name}: components must be an object of "
                                "ComponentName -> {property: value}")
    if p.collider in ("convex", "mesh", "box", "sphere", "capsule") and obj.type != "MESH":
        if p.collider in ("convex", "mesh"):
            problems.append(f"{obj.name}: a {p.collider} collider needs a mesh object")
    if p.nav != "ignore" and obj.type != "MESH":
        problems.append(f"{obj.name}: navigation surfaces must be mesh objects")
    return problems


def sync_object(obj):
    """Mirrors the typed panel values into flat ge_* custom properties.

    Only objects edited through the panel are mirrored, so ge_* properties an
    artist typed by hand on other objects are left untouched.
    """
    p = obj.ge_level
    if not p.managed:
        return
    text = p.components.strip()
    if text:
        # Store canonical compact JSON; invalid JSON is stored as typed so gecook
        # reports it with the node name instead of silently dropping it.
        try:
            text = json.dumps(json.loads(text), separators=(",", ":"), sort_keys=True)
        except ValueError:
            pass
    _set_or_clear(obj, "ge_components", text, "")
    _set_or_clear(obj, "ge_collider", p.collider, "none")
    _set_or_clear(obj, "ge_collider_layer", p.collider_layer if p.collider != "none" else 0, 0)
    _set_or_clear(obj, "ge_collider_trigger", bool(p.collider_trigger), False)
    _set_or_clear(obj, "ge_static", bool(p.is_static), True)
    _set_or_clear(obj, "ge_nav", p.nav, "ignore")
    _set_or_clear(obj, "ge_nav_area", p.nav_area if p.nav == "walkable" else 0, 0)
    _set_or_clear(obj, "ge_prefab", p.prefab.strip(), "")
    _set_or_clear(obj, "ge_hidden", bool(p.hidden), False)


def _on_update(self, context):
    obj = self.id_data
    if isinstance(obj, bpy.types.Object):
        self.managed = True
        sync_object(obj)


class GE_ObjectProperties(bpy.types.PropertyGroup):
    managed: BoolProperty(name="Managed", default=False, options={"HIDDEN"})
    collider: EnumProperty(name="Collider", items=COLLIDER_ITEMS, default="none",
                           update=_on_update)
    collider_layer: IntProperty(name="Layer", min=0, max=31, default=0, update=_on_update)
    collider_trigger: BoolProperty(name="Trigger", default=False, update=_on_update)
    is_static: BoolProperty(name="Static", default=True, update=_on_update)
    nav: EnumProperty(name="Navigation", items=NAV_ITEMS, default="ignore", update=_on_update)
    nav_area: IntProperty(name="Area", min=0, max=63, default=0, update=_on_update)
    prefab: StringProperty(name="Prefab",
                           description="Prefab spawned at this object: asset path relative to "
                                       "the exported file, or a GUID",
                           default="", update=_on_update)
    hidden: BoolProperty(name="Authoring helper",
                         description="Exported for collision/navigation only; not rendered",
                         default=False, update=_on_update)
    components: StringProperty(name="Components",
                               description='JSON, e.g. {"SpawnPoint": {"team": 1}}',
                               default="", update=_on_update)


class GE_PT_object_properties(bpy.types.Panel):
    bl_label = "GameEngine"
    bl_space_type = "PROPERTIES"
    bl_region_type = "WINDOW"
    bl_context = "object"

    def draw(self, context):
        layout = self.layout
        obj = context.object
        p = obj.ge_level
        col = layout.column()
        col.prop(p, "collider")
        if p.collider != "none":
            row = col.row()
            row.prop(p, "collider_layer")
            row.prop(p, "collider_trigger")
            row.prop(p, "is_static")
        col.prop(p, "nav")
        if p.nav == "walkable":
            col.prop(p, "nav_area")
        col.prop(p, "prefab")
        col.prop(p, "hidden")
        col.prop(p, "components")
        for problem in validate_object(obj):
            col.label(text=problem, icon="ERROR")


class GE_OT_add_spawn_point(bpy.types.Operator):
    bl_idname = "ge.add_spawn_point"
    bl_label = "Add GameEngine Spawn Point"
    bl_options = {"REGISTER", "UNDO"}

    team: IntProperty(name="Team", default=0)
    tag: StringProperty(name="Tag", default="")

    def execute(self, context):
        empty = bpy.data.objects.new(f"SpawnPoint_{self.team}", None)
        empty.empty_display_type = "SINGLE_ARROW"
        context.collection.objects.link(empty)
        empty.location = context.scene.cursor.location
        empty.ge_level.components = json.dumps({"SpawnPoint": {"team": self.team,
                                                               "tag": self.tag}})
        return {"FINISHED"}


def export_level(filepath, use_selection=False):
    """Validates, syncs and exports the scene as GLB with the settings gecook expects."""
    problems = []
    for obj in bpy.data.objects:
        problems.extend(validate_object(obj))
    if problems:
        raise ValueError("\n".join(problems))
    for obj in bpy.data.objects:
        sync_object(obj)
    bpy.ops.export_scene.gltf(
        filepath=filepath,
        export_format="GLB",
        export_extras=True,       # custom properties -> node extras (the ge_* contract)
        export_lights=True,       # KHR_lights_punctual
        export_yup=True,          # engine is Y-up
        export_apply=True,        # bake modifiers into the exported mesh
        use_selection=use_selection,
    )
    return filepath


class GE_OT_export_level(bpy.types.Operator, ExportHelper):
    bl_idname = "ge.export_level"
    bl_label = "Export GameEngine Level"
    filename_ext = ".glb"
    filter_glob: StringProperty(default="*.glb", options={"HIDDEN"})
    use_selection: BoolProperty(name="Selected only", default=False)

    def execute(self, context):
        try:
            export_level(self.filepath, self.use_selection)
        except ValueError as exc:
            self.report({"ERROR"}, str(exc))
            return {"CANCELLED"}
        self.report({"INFO"}, f"Exported {self.filepath}")
        return {"FINISHED"}


def _menu_export(self, context):
    self.layout.operator(GE_OT_export_level.bl_idname, text="GameEngine Level (.glb)")


_CLASSES = (GE_ObjectProperties, GE_PT_object_properties, GE_OT_add_spawn_point,
            GE_OT_export_level)


def register():
    for cls in _CLASSES:
        bpy.utils.register_class(cls)
    bpy.types.Object.ge_level = PointerProperty(type=GE_ObjectProperties)
    bpy.types.TOPBAR_MT_file_export.append(_menu_export)


def unregister():
    bpy.types.TOPBAR_MT_file_export.remove(_menu_export)
    del bpy.types.Object.ge_level
    for cls in reversed(_CLASSES):
        bpy.utils.unregister_class(cls)
