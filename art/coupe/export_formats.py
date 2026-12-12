"""Builds the editable deliverables from the coupe GLBs: a .blend organised in collections,
plus FBX and OBJ, with UV maps (tooling, not part of the game).
Usage: ~/tools/s3d/bin/python art/coupe/export_formats.py <dir with glbs> <out dir>
"""
import math
import sys

import bpy

src, out = sys.argv[1], sys.argv[2]
FRONT_AXLE, REAR_AXLE, HALF_TRACK, R = 1.200, -1.400, 0.74, 0.305

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.unit_settings.system = "METRIC"

COLLECTIONS = ["01_BODY", "02_FRONT_BUMPER", "03_REAR_BUMPER", "04_WINDOWS", "05_LIGHTS", "06_WHEELS",
               "07_INTERIOR", "08_UNDERCARRIAGE", "09_EXHAUST", "10_MATERIALS"]
coll = {}
for name in COLLECTIONS:
    c = bpy.data.collections.new(name)
    scene.collection.children.link(c)
    coll[name] = c

RULES = [  # (name prefix, collection) - first match wins
    ("glass_", "04_WINDOWS"), ("trim_pillar", "04_WINDOWS"), ("trim_belt_seal", "04_WINDOWS"),
    ("headlight", "05_LIGHTS"), ("taillight", "05_LIGHTS"), ("trim_reverse", "05_LIGHTS"), ("trim_lid_well", "05_LIGHTS"),
    ("trim_nose_slit", "02_FRONT_BUMPER"), ("trim_grille", "02_FRONT_BUMPER"), ("trim_intake", "02_FRONT_BUMPER"),
    ("trim_slat", "02_FRONT_BUMPER"), ("plate_front", "02_FRONT_BUMPER"),
    ("trim_rear_valance", "03_REAR_BUMPER"), ("trim_bumper_gap", "03_REAR_BUMPER"), ("plate_rear", "03_REAR_BUMPER"),
    ("trim_tail", "03_REAR_BUMPER"),
    ("chrome_exhaust", "09_EXHAUST"), ("trim_exhaust", "09_EXHAUST"), ("trim_muffler", "09_EXHAUST"),
    ("trim_floor", "08_UNDERCARRIAGE"), ("trim_tunnel", "08_UNDERCARRIAGE"), ("trim_subframe", "08_UNDERCARRIAGE"),
    ("trim_arm", "08_UNDERCARRIAGE"), ("trim_driveshaft", "08_UNDERCARRIAGE"), ("trim_diff", "08_UNDERCARRIAGE"),
    ("trim_propshaft", "08_UNDERCARRIAGE"),
]


def move_to(obj, cname):
    for c in list(obj.users_collection):
        c.objects.unlink(obj)
    coll[cname].objects.link(obj)


def import_glb(path):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=path)
    return [o for o in bpy.data.objects if o not in before]


def place(objs, default):
    for o in objs:
        name = o.name.lower()
        target = default
        for prefix, cname in RULES:
            if name.startswith(prefix):
                target = cname
                break
        move_to(o, target)


body = import_glb(src + "/coupe_body.glb")
place(body, "01_BODY")
interior = import_glb(src + "/coupe_interior.glb")
place(interior, "07_INTERIOR")

# Four wheels, each its own editable hierarchy.
wheel = import_glb(src + "/coupe_wheel.glb")
roots = [o for o in wheel if o.parent is None]
corners = {"FR": (FRONT_AXLE, HALF_TRACK), "FL": (FRONT_AXLE, -HALF_TRACK), "RR": (REAR_AXLE, HALF_TRACK), "RL": (REAR_AXLE, -HALF_TRACK)}
first = True
for tag, (y, x) in corners.items():
    for root in roots:
        if first:
            obj, kids = root, list(root.children_recursive)
        else:
            obj = root.copy()
            kids = []
            for ch in root.children_recursive:
                c = ch.copy()
                c.parent = obj
                kids.append(c)
        for o in [obj] + kids:
            if not first:
                coll["06_WHEELS"].objects.link(o)
            else:
                move_to(o, "06_WHEELS")
            o.name = "wheel_%s_%s" % (tag, o.name.split(".")[0])
        obj.location = (x, y, R)
        obj.rotation_euler = (0, 0, 0 if x > 0 else math.pi)
    first = False

# UV maps: one smart projection per mesh (single-user meshes first).
meshes = [o for o in bpy.data.objects if o.type == "MESH"]
for o in meshes:
    if o.data.users > 1:
        o.data = o.data.copy()
for o in meshes:
    bpy.ops.object.select_all(action="DESELECT")
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.smart_project(angle_limit=math.radians(66), island_margin=0.01)
    bpy.ops.object.mode_set(mode="OBJECT")

# Material library: one swatch per material, so every material is kept and easy to edit.
x = 0.0
for m in sorted(bpy.data.materials, key=lambda m: m.name):
    bpy.ops.mesh.primitive_uv_sphere_add(radius=0.05, location=(x, 3.2, 0.05), segments=16, ring_count=8)
    sw = bpy.context.object
    sw.name = "swatch_" + m.name[:40]
    sw.data.materials.append(m)
    move_to(sw, "10_MATERIALS")
    x += 0.12
coll["10_MATERIALS"].hide_render = True

bpy.ops.object.select_all(action="DESELECT")
stem = out + "/coupe"
bpy.ops.wm.save_as_mainfile(filepath=stem + ".blend", compress=True)
# Exports without the swatches.
for o in coll["10_MATERIALS"].objects:
    o.hide_set(True)
    o.hide_select = True
for o in bpy.data.objects:
    o.select_set(o.name not in coll["10_MATERIALS"].objects)
bpy.ops.export_scene.fbx(filepath=stem + ".fbx", use_selection=True, apply_scale_options="FBX_SCALE_ALL",
                         axis_forward="-Z", axis_up="Y", path_mode="COPY", embed_textures=False)
bpy.ops.wm.obj_export(filepath=stem + ".obj", export_selected_objects=True, export_materials=True,
                      export_uv=True, export_normals=True, forward_axis="NEGATIVE_Z", up_axis="Y")
tris = sum(len(o.data.loop_triangles) if o.data.calc_loop_triangles() is None else 0 for o in meshes)
print("objects", len(meshes), "triangles", tris)
print("saved", stem + ".blend / .fbx / .obj")
