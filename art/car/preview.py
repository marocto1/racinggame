"""Renders preview images of the car GLBs with Blender Cycles (tooling, not part of the game).
Usage: ~/tools/s3d/bin/python art/car/preview.py <dir with glbs> <out.png> [samples] [width]
"""
import math
import sys

import bpy

src, out = sys.argv[1], sys.argv[2]
samples = int(sys.argv[3]) if len(sys.argv) > 3 else 24
width = int(sys.argv[4]) if len(sys.argv) > 4 else 900

FRONT_AXLE, REAR_AXLE, HALF_TRACK, R = 1.160, -1.315, 0.74, 0.31

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene


def import_glb(path):
    before = set(bpy.data.objects)
    bpy.ops.import_scene.gltf(filepath=path)
    return [o for o in bpy.data.objects if o not in before]


body = import_glb(src + "/car_body.glb")
wheel = import_glb(src + "/car_wheel.glb")
wheel_roots = [o for o in wheel if o.parent is None]
# Place four wheels (wheel model: axle along X, outer face +X).
for i, (y, x) in enumerate([(FRONT_AXLE, HALF_TRACK), (FRONT_AXLE, -HALF_TRACK), (REAR_AXLE, HALF_TRACK), (REAR_AXLE, -HALF_TRACK)]):
    for root in wheel_roots:
        obj = root if i == 0 else root.copy()
        if i:
            scene.collection.objects.link(obj)
            for ch in root.children_recursive:
                c = ch.copy()
                scene.collection.objects.link(c)
                c.parent = obj
        obj.location = (x, y, R)
        obj.rotation_euler = (0, 0, 0 if x > 0 else math.pi)

# Ground, light, world.
bpy.ops.mesh.primitive_plane_add(size=60, location=(0, 0, 0))
ground = bpy.context.object
mat = bpy.data.materials.new("ground")
mat.use_nodes = True
mat.node_tree.nodes["Principled BSDF"].inputs["Base Color"].default_value = (0.08, 0.08, 0.085, 1)
mat.node_tree.nodes["Principled BSDF"].inputs["Roughness"].default_value = 0.8
ground.data.materials.append(mat)
sun = bpy.data.objects.new("sun", bpy.data.lights.new("sun", "SUN"))
sun.data.energy = 3.5
sun.data.angle = math.radians(6)
sun.rotation_euler = (math.radians(50), 0, math.radians(140))
scene.collection.objects.link(sun)
world = bpy.data.worlds.new("w")
world.use_nodes = True
bg = world.node_tree.nodes["Background"]
sky = world.node_tree.nodes.new("ShaderNodeTexSky")
world.node_tree.links.new(sky.outputs["Color"], bg.inputs["Color"])
bg.inputs["Strength"].default_value = 0.35
scene.world = world

scene.render.engine = "CYCLES"
scene.cycles.samples = samples
scene.cycles.use_denoising = True
scene.render.resolution_x = width
scene.render.resolution_y = int(width * 0.5625)
scene.view_settings.view_transform = "AgX"

cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam"))
cam.data.lens = 50
scene.collection.objects.link(cam)
scene.camera = cam


def look(loc, target=(0, -0.1, 0.55)):
    cam.location = loc
    d = [target[i] - loc[i] for i in range(3)]
    yaw = math.atan2(d[1], d[0]) - math.pi / 2
    pitch = math.atan2(d[2], math.hypot(d[0], d[1]))
    cam.rotation_euler = (math.pi / 2 + pitch, 0, yaw)


views = {"front34": (4.6, 5.2, 1.6), "rear34": (-4.4, -5.6, 1.7), "side": (7.5, 0.2, 1.0)}
names = sys.argv[5].split(",") if len(sys.argv) > 5 else list(views)
from PIL import Image  # noqa: E402  (pillow is available in the tool env)

imgs = []
for n in names:
    look(views[n])
    scene.render.filepath = f"/tmp/preview_{n}.png"
    bpy.ops.render.render(write_still=True)
    imgs.append(Image.open(scene.render.filepath))
sheet = Image.new("RGB", (imgs[0].width, imgs[0].height * len(imgs)))
for i, im in enumerate(imgs):
    sheet.paste(im, (0, i * im.height))
sheet.save(out)
print("saved", out)
