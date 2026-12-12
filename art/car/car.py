"""Drift Project car: an original late-80s Japanese coupe, built with sand3d.

Blender axes: +Y forward, +Z up, +X right; millimetres; ground at z = 0;
y = 0 is the centre of mass (front axle at +1160, rear at -1315).
Part names start with a role the engine maps to its materials:
paint_ glass_ trim_ chrome_ headlight_ taillight_ plate_ tyre_ rim_ disc_.

Run:  ~/tools/s3d/bin/python art/car/car.py <out_dir>
Writes car_body.glb and car_wheel.glb.
"""
import math
import sys

import sand3d as s3d

FRONT_AXLE, REAR_AXLE = 1160, -1315
TRACK, WHEEL_D, WHEEL_W = 1480, 620, 215
NOSE_Y, TAIL_Y = 2120, -2300
PAINT = "#5a3e8c"


def car_body():
    lower, popups = lower_body()
    cabin = cabin_shell()
    glass = windows()
    lights = s3d.group("lights", *popups, *headlights(lower), *taillights(), *arch_lips())
    trim = s3d.group("trim", front_bumper_trim(), *side_skirts(), rear_diffuser(), *mirrors(), *door_handles())
    extras = s3d.group("extras", rear_wing(), *exhaust(), *plates(), underbody())
    return s3d.assembly("car_body", lower, cabin, glass, lights, trim, extras)


# ------------------------------------------------------------------ profiles
def lerp_keys(keys, y):
    """Piecewise smooth (cosine) interpolation of (y, value) keys sorted by y."""
    if y <= keys[0][0]:
        return keys[0][1]
    for (y0, v0), (y1, v1) in zip(keys, keys[1:]):
        if y <= y1:
            t = (y - y0) / (y1 - y0)
            t = 0.5 - 0.5 * math.cos(math.pi * t)
            return v0 + (v1 - v0) * t
    return keys[-1][1]


def sample(keys, y0, y1, step=40):
    n = max(2, int((y1 - y0) / step))
    return [(y0 + (y1 - y0) * i / n, lerp_keys(keys, y0 + (y1 - y0) * i / n)) for i in range(n + 1)]


WIDTH = [(TAIL_Y, 1540), (-2250, 1620), (-2100, 1680), (-1800, 1700), (0, 1700), (1500, 1696), (1900, 1672), (2060, 1612), (NOSE_Y, 1520)]
DECK = [(TAIL_Y, 860), (-2250, 935), (-2100, 962), (-1550, 950), (-800, 905), (0, 890), (640, 862), (1000, 812), (1500, 768), (1880, 712), (2050, 660), (NOSE_Y, 600)]
FLOOR = [(TAIL_Y, 340), (-2230, 260), (-2080, 205), (1880, 200), (2050, 240), (NOSE_Y, 300)]


def lower_body(arch_d=730):
    with s3d.facets(56, smooth=True):
        shell = s3d.body("paint_body", plan=sample(WIDTH, TAIL_Y, NOSE_Y), top=sample(DECK, TAIL_Y, NOSE_Y),
                         bottom=sample(FLOOR, TAIL_Y, NOSE_Y), n=6.5)
    # Wheel arches, one cylinder across the car per axle.
    with s3d.facets(64, smooth=True):
        for y in (FRONT_AXLE, REAR_AXLE):
            arch = s3d.at(s3d.cylinder("arch", arch_d, 2000), ry=90, x=-1000, y=y, z=WHEEL_D / 2)
            shell = s3d.cut(shell, arch)
    # Cabin opening, so the cockpit camera sees an interior instead of a solid block.
    cavity = s3d.at(s3d.extrude("cavity", s3d.rect(1260, 1900, r=120), 700), y=-420, z=380)
    shell = s3d.cut(shell, cavity)
    # Pop-up headlight lids: patches of the bonnet surface itself, so they sit flush,
    # with a dark gap around them.
    popups = []
    for side in (-1, 1):
        tag = "l" if side < 0 else "r"
        lid = s3d.intersect(s3d.copy(shell), headlight_block("paint_popup_" + tag, side, 450, 210, 260, -40))
        s3d.material(lid, "painted_metal", color=PAINT, roughness=0.25, metallic=0.3)
        popups.append(lid)
        shell = s3d.cut(shell, headlight_block("pocket", side, 450 + 16, 210 + 16, 260, -40))
    # Door and bonnet shut lines.
    for y in (640, -640):
        for side in (-1, 1):
            line = s3d.at(s3d.box("shutline", 120, 3, 560), x=side * 900, y=y, z=330)
            shell = s3d.cut(shell, line)
    s3d.material(shell, "painted_metal", color=PAINT, roughness=0.25, metallic=0.3)
    return shell, popups


CABIN_W = [(-1560, 1430), (-1300, 1360), (-900, 1250), (-150, 1250), (300, 1360), (660, 1440)]
CABIN_TOP = [(-1560, 958), (-1300, 1110), (-900, 1262), (-150, 1282), (300, 1080), (660, 878)]


def cabin_body(name, grow=0.0, floor=845):
    with s3d.facets(48, smooth=True):
        c = s3d.body(name, plan=[(y, w + 2 * grow) for y, w in sample(CABIN_W, -1560, 660, 30)],
                     top=[(y, z + grow) for y, z in sample(CABIN_TOP, -1560, 660, 30)], bottom=600 - grow, n=5.0)
    return s3d.split(c, s3d.Frame((0, 0, floor)), keep="above")


def hollow(name, grow, t):
    """A skin `t` thick just outside the cabin surface, open at the bottom."""
    outer = cabin_body(name, grow=grow)
    inner = cabin_body(name + "_in", grow=grow - t, floor=700)
    return s3d.cut(outer, inner)


# Window openings: (name, centre x, centre y, z0, width x, length y, height z)
OPENINGS = [
    ("windshield", 0, 290, 900, 1150, 640, 500),
    ("rear", 0, -1240, 990, 1140, 560, 400),
    ("side_front_l", -700, 80, 905, 500, 900, 330),
    ("side_front_r", 700, 80, 905, 500, 900, 330),
    ("side_rear_l", -700, -930, 905, 500, 820, 330),
    ("side_rear_r", 700, -930, 905, 500, 820, 330),
]


def opening_box(name, x, y, z0, w, l, h, pad=0):
    return s3d.at(s3d.extrude(name, s3d.rect(w + pad, l + pad, r=60), h + pad), x=x, y=y, z=z0 - pad / 2)


def cabin_shell(t=18):
    cabin = hollow("paint_cabin", 0.0, t)
    for o in OPENINGS:
        cabin = s3d.cut(cabin, opening_box("cut_" + o[0], *o[1:]))
    s3d.material(cabin, "painted_metal", color=PAINT, roughness=0.25, metallic=0.3)
    return cabin


def windows():
    panes = []
    for o in OPENINGS:
        skin = hollow("glass_" + o[0], 1.5, 5)
        pane = s3d.intersect(skin, opening_box("glass_box", *o[1:]))
        s3d.material(pane, "glass", color="#1c2228", roughness=0.04)
        frame = hollow("trim_frame_" + o[0], 0.8, 6)
        frame = s3d.intersect(frame, opening_box("frame_box", *o[1:], pad=40))
        frame = s3d.cut(frame, opening_box("frame_hole", *o[1:]))
        s3d.material(frame, "plastic", color="#101012", roughness=0.5)
        panes += [pane, frame]
    return s3d.group("windows", *panes)


# ------------------------------------------------------------------ lights
def headlight_block(name, side, w, d, h, top_drop):
    """A block of footprint w x d whose top sits `top_drop` below the bonnet surface, tilted with it."""
    y, tilt = 1960, 20
    z_top = lerp_keys(DECK, y) + 4 - top_drop
    with s3d.facets(24, smooth=True):
        b = s3d.extrude(name, s3d.rect(w, d, r=36), h)
    # Tilting about the base moves the top forward; place the base so the top lands at (y, z_top).
    a = math.radians(tilt)
    return s3d.at(b, x=side * 540, y=y - h * math.sin(a), z=z_top - h * math.cos(a), rx=-tilt)


def front_face_y(shell, x, z):
    hits = s3d.snap(shell, [(x, NOSE_Y + 400, z)], direction="-Y")
    return hits[0].origin[1] if hits else NOSE_Y - 40


def headlights(shell):
    """Lamps in the front bumper (the beams), dark pockets under the pop-up lids, indicators."""
    out = []
    for side in (-1, 1):
        tag = "l" if side < 0 else "r"
        well = headlight_block("trim_popup_well_" + tag, side, 450 + 14, 210 + 14, 240, 22)
        s3d.material(well, "plastic", color="#050506", roughness=0.6)
        with s3d.facets(20, smooth=True):
            # rx=-90 extrudes toward +Y: the front face of each lamp sits just proud of the bumper.
            fy = min(front_face_y(shell, side * 340, 455), front_face_y(shell, side * 600, 455))
            lamp = s3d.at(s3d.extrude("headlight_" + tag, s3d.rect(330, 74, r=26), 140), rx=-90,
                          x=side * 470, y=fy - 130, z=455)
            ring = s3d.at(s3d.extrude("chrome_lamp_ring_" + tag, s3d.rect(352, 92, r=32), 140), rx=-90,
                          x=side * 470, y=fy - 135, z=455)
            iy = front_face_y(shell, side * 700, 455)
            ind = s3d.at(s3d.extrude("taillight_indicator_" + tag, s3d.rect(150, 74, r=22), 140), rx=-90,
                         x=side * 700, y=iy - 132, z=455)
        s3d.material(lamp, "glossy_plastic", color="#eef3f6", roughness=0.05)
        s3d.material(ring, "chrome")
        s3d.material(ind, "glossy_plastic", color="#f5a65b", roughness=0.1)
        out += [well, lamp, ring, ind]
    return out


def arch_lips(arch_d=730, lip=26, depth=70):
    """Slightly flared wheel-arch edges."""
    out = []
    with s3d.facets(64, smooth=True):
        for y in (FRONT_AXLE, REAR_AXLE):
            for side in (-1, 1):
                ring = s3d.tube("paint_arch_lip", arch_d + 2 * lip, arch_d - 6, depth)
                ring = s3d.at(ring, ry=90, x=side * (845 - depth / 2) - depth / 2, y=y, z=WHEEL_D / 2)
                top = s3d.at(s3d.box("arch_keep", 300, 1200, 600), x=side * 840, y=y, z=WHEEL_D / 2 - 110)
                ring = s3d.intersect(ring, top)
                s3d.material(ring, "painted_metal", color=PAINT, roughness=0.25, metallic=0.3)
                out.append(ring)
    return out


def taillights(w=560, h=120):
    out = []
    for side in (-1, 1):
        with s3d.facets(20, smooth=True):
            lamp = s3d.at(s3d.extrude("taillight_" + ("l" if side < 0 else "r"), s3d.rect(w, h, r=24), 80), rx=90,
                          x=side * 470, y=TAIL_Y + 60, z=760)
        s3d.material(lamp, "glossy_plastic", color="#b0121a", roughness=0.1)
        out.append(lamp)
    with s3d.facets(20, smooth=True):
        garnish = s3d.at(s3d.extrude("trim_tail_garnish", s3d.rect(380, 100, r=20), 70), rx=90, y=TAIL_Y + 50, z=760)
    s3d.material(garnish, "glossy_plastic", color="#2a0a0c", roughness=0.1)
    out.append(garnish)
    return out


# ------------------------------------------------------------------ trim
def front_bumper_trim():
    with s3d.facets(24, smooth=True):
        intake = s3d.at(s3d.extrude("trim_intake", s3d.rect(900, 140, r=50), 60), rx=90, y=NOSE_Y - 10, z=290)
        lip = s3d.at(s3d.extrude("trim_lip", s3d.rect(1560, 260, r=110), 35), y=NOSE_Y - 110, z=185)
    s3d.material(intake, "plastic", color="#08080a", roughness=0.7)
    s3d.material(lip, "plastic", color="#0d0d0f", roughness=0.6)
    return s3d.group("front_trim", intake, lip)


def side_skirts():
    out = []
    for side in (-1, 1):
        with s3d.facets(16, smooth=True):
            s = s3d.at(s3d.extrude("trim_skirt", s3d.rect(70, 1500, r=30), 90), x=side * 820, y=-80, z=185)
        s3d.material(s, "plastic", color="#111113", roughness=0.6)
        out.append(s)
    return out


def rear_diffuser():
    with s3d.facets(16, smooth=True):
        d = s3d.at(s3d.extrude("trim_diffuser", s3d.rect(1400, 200, r=60), 120), y=TAIL_Y + 80, z=200)
    s3d.material(d, "plastic", color="#0b0b0d", roughness=0.6)
    return d


def mirrors():
    out = []
    for side in (-1, 1):
        with s3d.facets(24, smooth=True):
            head = s3d.body("paint_mirror", plan=[(-70, 60), (0, 130), (70, 110)], top=[(-70, 60), (0, 75), (70, 60)],
                            bottom=[(-70, -50), (0, -60), (70, -45)], n=2.6)
            head = s3d.at(head, rz=90, x=side * 905, y=545, z=930)
            stalk = s3d.at(s3d.box("trim_mirror_stalk", 110, 50, 30), x=side * 838, y=545, z=872)
        s3d.material(head, "painted_metal", color=PAINT, roughness=0.25, metallic=0.3)
        s3d.material(stalk, "plastic", color="#0d0d0f")
        out += [head, stalk]
    return out


def door_handles():
    out = []
    for side in (-1, 1):
        h = s3d.at(s3d.extrude("chrome_handle", s3d.rect(14, 150, r=6), 26), x=side * 850, y=-560, z=780)
        s3d.material(h, "chrome")
        out.append(h)
    return out


def rear_wing(span=1460, chord=270, thick=48, lift=150):
    y = -2060
    base = lerp_keys(DECK, y)
    with s3d.facets(32, smooth=True):
        blade = s3d.body("paint_wing", plan=[(-span / 2, chord * 0.8), (-span / 2 + 60, chord), (span / 2 - 60, chord), (span / 2, chord * 0.8)],
                         top=thick / 2, bottom=-thick / 2, n=2.4)
    blade = s3d.at(blade, rz=90, rx=-6, y=y, z=base + lift)
    s3d.material(blade, "painted_metal", color=PAINT, roughness=0.25, metallic=0.3)
    parts = [blade]
    for side in (-1, 1):
        stand = s3d.at(s3d.extrude("trim_wing_stand", s3d.rect(22, 120, r=8), lift + 30), x=side * 470, y=y, z=base - 30)
        plate = s3d.at(s3d.extrude("trim_wing_endplate", s3d.rect(10, chord + 30, r=4), 90), x=side * (span / 2 + 5),
                       y=y, z=base + lift - 35)
        s3d.material(stand, "plastic", color="#0d0d0f")
        s3d.material(plate, "plastic", color="#0d0d0f")
        parts += [stand, plate]
    return s3d.group("rear_wing", *parts)


def exhaust():
    with s3d.facets(32, smooth=True):
        pipe = s3d.at(s3d.tube("chrome_exhaust", 95, 80, 220), rx=90, x=560, y=TAIL_Y + 140, z=265)
        inner = s3d.at(s3d.cylinder("trim_exhaust_inner", 82, 10), rx=90, x=560, y=TAIL_Y + 60, z=265)
    s3d.material(pipe, "chrome")
    s3d.material(inner, "plastic", color="#050505")
    return [pipe, inner]


def plates():
    out = []
    for name, y, z, w, h, rx in (("plate_front", NOSE_Y + 2, 330, 520, 110, 90), ("plate_rear", TAIL_Y + 5, 560, 330, 165, 90)):
        p = s3d.at(s3d.extrude(name, s3d.rect(w, h, r=8), 8), rx=rx, y=y, z=z)
        s3d.material(p, "plastic", color="#e6e2cf", roughness=0.5)
        out.append(p)
    return out


def underbody():
    u = s3d.at(s3d.extrude("trim_floor", s3d.rect(1500, 3900, r=200), 20), y=-90, z=195)
    s3d.material(u, "plastic", color="#060606", roughness=0.9)
    return u


# ------------------------------------------------------------------ wheel
def car_wheel():
    tyre = tyre_part()
    rim = rim_part()
    disc = brake_disc()
    return s3d.assembly("car_wheel", tyre, rim, disc)


def tyre_part(d=WHEEL_D, w=WHEEL_W, rim_d=432):
    r, ri, hw = d / 2, rim_d / 2 - 5, w / 2
    profile = s3d.poly([(ri, -hw + 12), (r - 30, -hw), (r - 6, -hw + 18), (r, -hw + 45), (r, hw - 45), (r - 6, hw - 18),
                        (r - 30, hw), (ri, hw - 12)], fillet=10)
    with s3d.facets(48, smooth=True):
        t = s3d.revolve("tyre", profile)
        for z in (-50, 0, 50):  # tread grooves
            groove = s3d.at(s3d.torus("groove", d + 2, 12), z=z)
            t = s3d.cut(t, groove)
    t = s3d.at(t, ry=90)
    s3d.material(t, "rubber", color="#141414", roughness=0.92)
    return t


def rim_part(d=432, w=200, spokes=6):
    r, hw = d / 2, w / 2
    barrel = s3d.poly([(r - 18, -hw), (r + 6, -hw), (r + 6, -hw + 14), (r - 10, -hw + 22), (r - 10, hw - 22),
                       (r + 6, hw - 14), (r + 6, hw), (r - 18, hw)])
    with s3d.facets(64, smooth=True):
        rim = s3d.revolve("rim_barrel", barrel)
        face_z = hw - 30
        hub = s3d.at(s3d.cylinder("rim_hub", 170, 40), z=face_z - 20)
        spoke_list = []
        for k in range(spokes):
            a = k * 360 / spokes
            for off in (-7, 7):
                sp = s3d.at(s3d.extrude("rim_spoke", s3d.rect(r - 70, 26, r=10), 28), x=(r - 70) / 2 + 60,
                            z=face_z - 14)
                sp = s3d.transform(sp, rz=a + off)
                spoke_list.append(sp)
        rim = s3d.join(rim, hub, *spoke_list)
        nuts = s3d.at(s3d.cylinder("chrome_nut", 22, 18), on=s3d.ring(5, 48), z=face_z + 18)
        cap = s3d.at(s3d.dome("chrome_cap", 70, 18), z=face_z + 20)
    rim = s3d.at(rim, ry=90)
    s3d.material(rim, "aluminium", color="#d6d8dc", roughness=0.25, metallic=1.0)
    trims = []
    for p in list(nuts) + [cap]:
        q = s3d.transform(p, ry=90)
        s3d.material(q, "chrome")
        trims.append(q)
    return s3d.group("rim", rim, *trims)


def brake_disc(d=300):
    with s3d.facets(48, smooth=True):
        disc = s3d.tube("disc_rotor", d, 150, 26)
    disc = s3d.at(disc, ry=90, x=-30)
    s3d.material(disc, "brushed_steel", color="#5b5d60", roughness=0.4, metallic=1.0)
    return disc


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "."
    s3d.export(car_body(), out + "/car_body.glb", trace=True)
    s3d.empty_scene()
    s3d.export(car_wheel(), out + "/car_wheel.glb", trace=True)
