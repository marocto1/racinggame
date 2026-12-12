"""Renders the Kaze R game models (or the Tripo source) with the texture, to compare
detail levels (tooling). Usage:
  ~/tools/s3d/bin/python art/kaze_r/render_lod.py <body.glb|source.glb> <wheel.glb|-> <texture.jpg> <out prefix> [samples] [views]
With '-' for the wheel, the first file is the Tripo source (1 m, nose -Y).
"""
import math
import sys

import bpy
from mathutils import Matrix, Vector

body, wheel, texpath, prefix = sys.argv[1:5]
samples = int(sys.argv[5]) if len(sys.argv) > 5 else 24
views = sys.argv[6].split(",") if len(sys.argv) > 6 else ["front34", "rear34", "side"]
FRONT, REAR, HALF_TRACK, R = 1.16, -1.356, 0.7395, 0.287

bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
img = bpy.data.images.load(texpath)
mat = bpy.data.materials.new("kazer")
mat.use_nodes = True
nt = mat.node_tree
bsdf = nt.nodes["Principled BSDF"]
tex = nt.nodes.new("ShaderNodeTexImage")
tex.image = img
nt.links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
bsdf.inputs["Roughness"].default_value = 0.42
bsdf.inputs["Coat Weight"].default_value = 0.4


def imp(path):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=path)
    return [o for o in bpy.data.objects if o not in before]


objs = imp(body)
for o in objs:
    if o.type == "MESH":
        o.data.materials.clear()
        o.data.materials.append(mat)
if wheel == "-":  # Tripo source: turn and scale like process.py does
    root = bpy.data.objects.new("root", None)
    sc.collection.objects.link(root)
    for o in objs:
        if o.parent is None:
            o.parent = root
    root.matrix_world = Matrix.Translation((0, 1.16 - 1.2101, 0)) @ Matrix.Rotation(math.pi, 4, "Z") @ Matrix.Scale(4.4, 4)
else:
    w = imp(wheel)
    for o in w:
        if o.type == "MESH":
            o.data.materials.clear()
            o.data.materials.append(mat)
    roots = [o for o in w if o.parent is None]
    for i, (y, x) in enumerate([(FRONT, HALF_TRACK), (FRONT, -HALF_TRACK), (REAR, HALF_TRACK), (REAR, -HALF_TRACK)]):
        for r in roots:
            obj = r if i == 0 else r.copy()
            if i:
                sc.collection.objects.link(obj)
            obj.location = (x, y, R)
            obj.rotation_euler = (0, 0, 0 if x > 0 else math.pi)

world = bpy.data.worlds.new("w")
world.use_nodes = True
world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.12, 0.12, 0.13, 1)
sc.world = world
for name, rot, energy, size in (("key", (50, 0, 140), 3.0, 20), ("fill", (60, 0, -60), 1.1, 40), ("rim", (70, 0, 20), 0.8, 30)):
    l = bpy.data.objects.new(name, bpy.data.lights.new(name, "SUN"))
    l.data.energy = energy
    l.data.angle = math.radians(size)
    l.rotation_euler = tuple(math.radians(a) for a in rot)
    sc.collection.objects.link(l)
bpy.ops.mesh.primitive_plane_add(size=60)
g = bpy.context.object
gm = bpy.data.materials.new("g")
gm.use_nodes = True
gm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.13, 0.13, 0.14, 1)
g.data.materials.append(gm)
sc.render.engine = "CYCLES"
sc.cycles.samples = samples
sc.cycles.use_denoising = True
sc.render.resolution_x, sc.render.resolution_y = 900, 506
sc.view_settings.view_transform = "Standard"
cam = bpy.data.objects.new("c", bpy.data.cameras.new("c"))
sc.collection.objects.link(cam)
sc.camera = cam
V = {"front34": ((3.3, 4.3, 1.25), (0, 0.4, 0.5), 50), "rear34": ((-3.4, -4.6, 1.4), (0, -0.3, 0.55), 50),
     "side": ((-7.5, -0.1, 0.65), (0, -0.1, 0.62), 50), "nose": ((1.2, 3.8, 0.75), (0, 1.9, 0.45), 60),
     "tail": ((-1.0, -3.9, 0.95), (0, -2.0, 0.65), 60), "wheel": ((2.2, 1.5, 0.45), (0.74, 1.16, 0.3), 70)}
for v in views:
    loc, tgt, lens = V[v]
    cam.location = loc
    cam.rotation_euler = (Vector(tgt) - Vector(loc)).to_track_quat("-Z", "Y").to_euler()
    cam.data.lens = lens
    sc.render.filepath = "%s_%s.png" % (prefix, v)
    bpy.ops.render.render(write_still=True)
print("done")
