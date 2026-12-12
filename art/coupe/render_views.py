"""Renders the coupe GLBs from the 8 checking views (tooling, not part of the game).
Usage: ~/tools/s3d/bin/python art/coupe/render_views.py <dir with glbs> <out.png> [samples] [width] [views]
views: comma list of front,rear,left,right,top,bottom,front34,rear34 (default: all)
"""
import math
import sys

import bpy
from mathutils import Vector

src, out = sys.argv[1], sys.argv[2]
samples = int(sys.argv[3]) if len(sys.argv) > 3 else 16
width = int(sys.argv[4]) if len(sys.argv) > 4 else 640
ALL = ["front34", "left", "front", "rear", "rear34", "right", "top", "bottom"]
names = sys.argv[5].split(",") if len(sys.argv) > 5 else ALL

FRONT_AXLE, REAR_AXLE, HALF_TRACK, R = 1.200, -1.400, 0.74, 0.305

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene


def import_glb(path):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=path)
    return [o for o in bpy.data.objects if o not in before]


body = import_glb(src + "/coupe_body.glb")
wheel = import_glb(src + "/coupe_wheel.glb")
roots = [o for o in wheel if o.parent is None]
for i, (y, x) in enumerate([(FRONT_AXLE, HALF_TRACK), (FRONT_AXLE, -HALF_TRACK), (REAR_AXLE, HALF_TRACK), (REAR_AXLE, -HALF_TRACK)]):
    for root in roots:
        obj = root if i == 0 else root.copy()
        if i:
            scene.collection.objects.link(obj)
            for ch in root.children_recursive:
                c = ch.copy()
                scene.collection.objects.link(c)
                c.parent = obj
        obj.location = (x, y, R)
        obj.rotation_euler = (0, 0, 0 if x > 0 else math.pi)

# Studio: grey backdrop like the reference sheet, soft key light + fill.
world = bpy.data.worlds.new("w")
world.use_nodes = True
world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.11, 0.11, 0.12, 1)
world.node_tree.nodes["Background"].inputs["Strength"].default_value = 1.0
scene.world = world
for name, rot, energy, size in (("key", (50, 0, 140), 3.2, 20), ("fill", (60, 0, -60), 1.2, 40), ("rim", (70, 0, 20), 0.8, 30)):
    l = bpy.data.objects.new(name, bpy.data.lights.new(name, "SUN"))
    l.data.energy = energy
    l.data.angle = math.radians(size)
    l.rotation_euler = tuple(math.radians(a) for a in rot)
    scene.collection.objects.link(l)
bpy.ops.mesh.primitive_plane_add(size=80, location=(0, 0, 0))
ground = bpy.context.object
gm = bpy.data.materials.new("ground")
gm.use_nodes = True
gm.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.13, 0.13, 0.14, 1)
gm.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.9
ground.data.materials.append(gm)

scene.render.engine = "CYCLES"
scene.cycles.samples = samples
scene.cycles.use_denoising = True
scene.render.resolution_x = width
scene.render.resolution_y = int(width * 0.5)
scene.view_settings.view_transform = "Standard"
scene.view_settings.look = "None"

cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam"))
scene.collection.objects.link(cam)
scene.camera = cam


def aim(loc, target):
    cam.location = loc
    d = Vector(target) - Vector(loc)
    cam.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()


def ortho(loc, target, scale, rot=None):
    cam.data.type = "ORTHO"
    cam.data.ortho_scale = scale
    cam.location = loc
    if rot is not None:  # top / bottom: explicit, nose to the left
        cam.rotation_euler = rot
    else:
        d = Vector(target) - Vector(loc)
        cam.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()


def persp(loc, target, lens=55):
    cam.data.type = "PERSP"
    cam.data.lens = lens
    aim(loc, target)


VIEWS = {
    "front34": lambda: persp((4.2, 5.4, 1.45), (0, -0.05, 0.55), 50),
    "rear34": lambda: persp((-4.4, -5.6, 1.6), (0, 0.0, 0.55), 50),
    "left": lambda: ortho((-8, -0.07, 0.62), (0, -0.07, 0.62), 4.9),
    "right": lambda: ortho((8, -0.07, 0.62), (0, -0.07, 0.62), 4.9),
    "front": lambda: ortho((0, 8, 0.64), (0, 0, 0.64), 2.5),
    "rear": lambda: ortho((0, -8, 0.64), (0, 0, 0.64), 2.5),
    "top": lambda: ortho((0, -0.07, 9), None, 4.9, rot=(0, 0, -math.pi / 2)),
    "bottom": lambda: ortho((0, -0.07, -9), None, 4.9, rot=(math.pi, 0, math.pi / 2)),
}

from PIL import Image  # noqa: E402

imgs = []
for n in names:
    ground.hide_render = n == "bottom"
    VIEWS[n]()
    scene.render.filepath = f"/tmp/coupe_view_{n}.png"
    bpy.ops.render.render(write_still=True)
    imgs.append(Image.open(scene.render.filepath).convert("RGB"))
cols = 2 if len(imgs) > 1 else 1
rows = (len(imgs) + cols - 1) // cols
w, h = imgs[0].size
sheet = Image.new("RGB", (w * cols, h * rows), (40, 40, 44))
for i, im in enumerate(imgs):
    sheet.paste(im, ((i % cols) * w, (i // cols) * h))
sheet.save(out)
print("saved", out)
