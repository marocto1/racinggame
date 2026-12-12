"""Turns the Tripo model of the Kaze R (white_sports_car_3d_model.glb, ~4.9M triangles,
1 m long, nose toward -Y) into game models: real size, nose toward +Y, centre of mass at
the origin, parts named by role, three levels of detail. The texture is kept separately
(models/kazer_tex.jpg) and read by the engine at the size the graphics setting asks for.

Usage: ~/tools/s3d/bin/python art/kaze_r/process.py <source.glb> <out dir>
Writes kazer_body_{high,medium,low}.glb and kazer_wheel_{high,medium,low}.glb.
"""
import math
import sys

import bpy
import bmesh  # noqa: E402  (needs bpy first)
from mathutils import Matrix, Vector

src, out = sys.argv[1], sys.argv[2]
SCALE = 4.4                 # 1.0 m model -> 4.40 m car
FRONT_AXLE = 1.16           # front axle ahead of the centre of mass, m
WHEEL_PART = 6              # rear-left wheel in the source; after the turn it sits on the right
WHEELS = {4, 5, 6, 7}
TAIL = {10, 21, 23, 32}     # rear lamp panel, wrap-around corner lamps, reverse lens
HEAD = {28, 31}             # clear lamps and indicators in the front bumper
# Triangle budgets (body parts share them by size; small parts keep at least MIN_TRIS).
LODS = {"high": (300000, 24000, 0.0), "medium": (120000, 10000, 0.3), "low": (50000, 4000, 0.45)}
ONLY = sys.argv[3].split(",") if len(sys.argv) > 3 else list(LODS)
MIN_TRIS = 400

bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=src)
parts = {int(o.name.split("_")[-1]): o for o in bpy.data.objects if o.type == "MESH"}

# Bake the turn (180 deg about Z) and the scale into the meshes, then weld the UV-seam
# splits so the decimator sees one surface and keeps the seams as UV borders.
turn = Matrix.Rotation(math.pi, 4, "Z") @ Matrix.Scale(SCALE, 4)
for i, o in parts.items():
    o.data.transform(turn @ o.matrix_world)
    o.parent = None
    o.matrix_world = Matrix.Identity(4)
    bm = bmesh.new()
    bm.from_mesh(o.data)
    bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-6)
    bm.to_mesh(o.data)
    bm.free()
for o in [o for o in bpy.data.objects if o.type != "MESH"]:
    bpy.data.objects.remove(o)


def bbox(o):
    xs = [v.co for v in o.data.vertices]
    return Vector([min(v[k] for v in xs) for k in range(3)]), Vector([max(v[k] for v in xs) for k in range(3)])


centres = {}
for i in WHEELS:
    lo, hi = bbox(parts[i])
    centres[i] = (lo + hi) / 2
front_y = max(c.y for c in centres.values())
rear_y = min(c.y for c in centres.values())
shift = Vector((0, FRONT_AXLE - (front_y + rear_y) / 2 - (front_y - rear_y) / 2, 0))
for o in parts.values():
    o.data.transform(Matrix.Translation(shift))
lo, hi = bbox(parts[WHEEL_PART])
radius = (hi.z - lo.z) / 2
track = 2 * abs((lo.x + hi.x) / 2)
print("axles: front %.3f rear %.3f  track %.3f  wheel radius %.3f width %.3f" %
      (FRONT_AXLE, -(rear_y + shift.y), track, radius, hi.x - lo.x))
body_lo = Vector((1e9,) * 3)
body_hi = -body_lo
for i, o in parts.items():
    if i in WHEELS:
        continue
    a, b = bbox(o)
    body_lo = Vector(map(min, body_lo, a))
    body_hi = Vector(map(max, body_hi, b))
print("body size %.3f x %.3f x %.3f" % tuple(body_hi - body_lo), "ground", round(body_lo.z, 3))

# The wheel model: centred on its axle (axis along X, outer face +X).
wheel = parts[WHEEL_PART]
wc = (lo + hi) / 2
wheel.data.transform(Matrix.Translation(-wc))

for i, o in parts.items():
    role = "tex_taillight" if i in TAIL else "tex_headlight" if i in HEAD else "tex_wheel" if i in WHEELS else "tex_body"
    o.name = "%s_%02d" % (role, i)
    o.data.name = o.name
    for poly in o.data.polygons:
        poly.use_smooth = True
    o.data.set_sharp_from_angle(angle=math.radians(38))
for i in WHEELS - {WHEEL_PART}:
    bpy.data.objects.remove(parts[i])

body_parts = [o for i, o in parts.items() if i not in WHEELS]
body_tris = sum(sum(len(p.vertices) - 2 for p in o.data.polygons) for o in body_parts)


def tri_count(o):
    return sum(len(p.vertices) - 2 for p in o.data.polygons)


def apply_mod(c, m):
    bpy.context.view_layer.objects.active = c
    bpy.ops.object.modifier_apply(modifier=m.name)


def decimated(objs, ratio_of, smooth=0.0):
    """Copies decimated to a ratio. For the lighter levels the scanned-in noise of the
    surface is smoothed a little first, and normals are weighted by face area after, so
    the large panels keep clean reflections."""
    res = []
    for o in objs:
        c = o.copy()
        c.data = o.data.copy()
        bpy.context.scene.collection.objects.link(c)
        r = ratio_of(o)
        if smooth > 0 and r < 0.5:
            m = c.modifiers.new("smooth", "SMOOTH")
            m.factor = smooth
            m.iterations = 3
            apply_mod(c, m)
        if r < 0.999:
            m = c.modifiers.new("dec", "DECIMATE")
            m.decimate_type = "COLLAPSE"
            m.ratio = r
            m.use_collapse_triangulate = True
            apply_mod(c, m)
        if smooth > 0:
            m = c.modifiers.new("wn", "WEIGHTED_NORMAL")
            m.keep_sharp = True
            m.weight = 50
            apply_mod(c, m)
        c.name = o.name
        res.append(c)
    return res


def export(objs, path):
    bpy.ops.object.select_all(action="DESELECT")
    for o in objs:
        o.select_set(True)
    bpy.ops.export_scene.gltf(filepath=path, export_format="GLB", use_selection=True, export_image_format="NONE",
                              export_texcoords=True, export_normals=True, export_apply=True, export_yup=True)
    n = sum(tri_count(o) for o in objs)
    for o in objs:
        bpy.data.objects.remove(o)
    return n


for lod, (body_budget, wheel_budget, smooth) in LODS.items():
    if lod not in ONLY:
        continue
    ratio = body_budget / body_tris
    objs = decimated(body_parts, lambda o: min(1.0, max(ratio, MIN_TRIS / max(1, tri_count(o)))), smooth)
    nb = export(objs, "%s/kazer_body_%s.glb" % (out, lod))
    objs = decimated([wheel], lambda o: wheel_budget / tri_count(o), smooth * 0.5)
    nw = export(objs, "%s/kazer_wheel_%s.glb" % (out, lod))
    print("%s: body %d tris, wheel %d tris" % (lod, nb, nw))
