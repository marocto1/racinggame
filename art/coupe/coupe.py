"""Drift Project, second car: a white late-80s coupe with a wedge nose,
built with sand3d from the reference sheet supplied by the user.

Blender axes: +Y forward, +Z up, +X right; millimetres; ground at z = 0;
y = 0 is the centre of mass (front axle at +1200, rear at -1400).
Part names start with a role the engine maps to its materials:
paint_ glass_ trim_ chrome_ headlight_ taillight_ plate_ tyre_ rim_ disc_.

Run:  ~/tools/s3d/bin/python art/coupe/coupe.py <out_dir>
Writes coupe_body.glb and coupe_wheel.glb (+ .trace.json).
"""
import math
import sys

import sand3d as s3d

FRONT_AXLE, REAR_AXLE = 1200, -1400
TRACK, WHEEL_D, WHEEL_W, RIM_D = 1480, 610, 205, 410
NOSE_Y, TAIL_Y = 2100, -2240
ARCH_D = 672
PAINT = "#ece9e3"          # pearl white
BLACK = "#0c0c0e"


# ------------------------------------------------------------------ profiles
def interp(keys, y):
    """Monotone cubic (Fritsch-Carlson) interpolation through (y, value) keys sorted by y."""
    xs, vs = [k[0] for k in keys], [k[1] for k in keys]
    if y <= xs[0]:
        return vs[0]
    if y >= xs[-1]:
        return vs[-1]
    n = len(xs)
    d = [(vs[i + 1] - vs[i]) / (xs[i + 1] - xs[i]) for i in range(n - 1)]
    m = [d[0]] + [0.0 if d[i - 1] * d[i] <= 0 else (d[i - 1] + d[i]) / 2 for i in range(1, n - 1)] + [d[-1]]
    for i in range(n - 1):
        if d[i] == 0:
            m[i] = m[i + 1] = 0
        else:
            a, b = m[i] / d[i], m[i + 1] / d[i]
            s = a * a + b * b
            if s > 9:
                t = 3 / math.sqrt(s)
                m[i], m[i + 1] = t * a * d[i], t * b * d[i]
    for i in range(n - 1):
        if y <= xs[i + 1]:
            h = xs[i + 1] - xs[i]
            t = (y - xs[i]) / h
            h00, h10 = 2 * t ** 3 - 3 * t ** 2 + 1, t ** 3 - 2 * t ** 2 + t
            h01, h11 = -2 * t ** 3 + 3 * t ** 2, t ** 3 - t ** 2
            return h00 * vs[i] + h10 * h * m[i] + h01 * vs[i + 1] + h11 * h * m[i + 1]
    return vs[-1]


def sample(keys, y0, y1, step=30, grow=0.0, fine_from=1940, fine=8):
    """Samples every `step`, and every `fine` mm toward the nose (the bumper shelf and lamp slit)."""
    ys, y = [], y0
    while y < y1:
        ys.append(y)
        y += fine if y >= fine_from else step
    ys.append(y1)
    return [(y, interp(keys, y) + grow) for y in ys]


# Lower body (below the belt line), read off the reference side and top views.
WIDTH = [(TAIL_Y, 1560), (-2205, 1645), (-2120, 1690), (-1950, 1700), (1550, 1700), (1820, 1690),
         (1980, 1664), (2060, 1612), (NOSE_Y, 1540)]
DECK = [(TAIL_Y, 790), (-2222, 848), (-2180, 876), (-2050, 890), (-1750, 892), (-1400, 884), (-700, 864),
        (0, 858), (400, 860), (640, 864), (940, 846), (1250, 806), (1560, 750), (1772, 694), (1890, 640),
        (1990, 588), (2002, 566), (2014, 528), (2026, 520), (2080, 518), (2094, 512), (NOSE_Y, 500)]
FLOOR = [(TAIL_Y, 330), (-2210, 262), (-2150, 232), (-1980, 205), (-1800, 186), (1750, 180), (2000, 170),
         (2080, 172), (NOSE_Y, 182)]
BODY_N = 8.0


def grown(keys, grow, sign):
    pts = sample(keys, TAIL_Y, NOSE_Y, grow=sign * grow)
    # Grow the ends too, so lights and plates on the flat end faces sit proud of them.
    y0, y1 = TAIL_Y - grow, NOSE_Y + grow
    mid = [p for p in pts[1:-1] if y0 + 2 < p[0] < y1 - 2]
    return [(y0, pts[0][1])] + mid + [(y1, pts[-1][1])]


def body_solid(name, grow=0.0, facets=60):
    with s3d.facets(facets, smooth=True):
        return s3d.body(name, plan=grown(WIDTH, grow, 2), top=grown(DECK, grow, 1), bottom=grown(FLOOR, grow, -1), n=BODY_N)


def paint(ob):
    s3d.material(ob, "painted_metal", color=PAINT, roughness=0.18, metallic=0.25)
    return ob


def plastic(ob, color=BLACK, rough=0.55):
    s3d.material(ob, "plastic", color=color, roughness=rough)
    return ob


def slab(name, x0, x1, y0, y1, z0, z1):
    return s3d.at(s3d.box(name, x1 - x0, y1 - y0, z1 - z0), x=(x0 + x1) / 2, y=(y0 + y1) / 2, z=z0)


def skin_patch(name, x0, x1, y0, y1, z0, z1, grow=4.0, mirror=True):
    """A piece of the body surface grown outward by `grow`: lights, mouldings and plates that follow the curves.
    With mirror, one patch per side (x0..x1 given for the right side)."""
    sides = (-1, 1) if mirror else (0,)
    out = []
    for s in sides:
        tag = "" if s == 0 else ("_l" if s < 0 else "_r")
        a, b = (x0, x1) if s >= 0 else (-x1, -x0)
        p = s3d.intersect(body_solid(name + tag, grow, facets=48), slab("patch_box", a, b, y0, y1, z0, z1))
        out.append(p)
    return out


def arch_cutters():
    with s3d.facets(72, smooth=True):
        return [s3d.at(s3d.cylinder("arch", ARCH_D, 2200), ry=90, x=-1100, y=y, z=WHEEL_D / 2) for y in (FRONT_AXLE, REAR_AXLE)]


def line_cutter(points, w=3.0, depth=55, rise=80):
    """A thin slab along a polyline on the body top/side, `w` wide: a panel shut line."""
    pts = []
    for (x, y, z, nx, ny) in points:   # (x, y, z on the surface, in-plane direction normal to the line)
        for k in (-w / 2, w / 2):
            for dz in (-depth, rise):
                pts.append((x + nx * k, y + ny * k, z + dz))
    return s3d.hull("shutline", pts)


# ------------------------------------------------------------------ car
def coupe_body():
    lower, lids = lower_body()
    cabin, glass, cabin_trim = greenhouse()
    lights = s3d.group("lights", *lids, *front_lights(), *rear_lights(), *side_markers())
    trim = s3d.group("trim", *mouldings(), *front_bumper_trim(), *rear_bumper_trim(), *mirrors(), *door_handles(), *cabin_trim)
    extras = s3d.group("extras", rear_wing(), *plates(), *underbody(), *exhaust())
    return s3d.assembly("coupe_body", lower, cabin, glass, lights, trim, extras)


def lower_body():
    shell = body_solid("paint_body")
    for c in arch_cutters():
        shell = s3d.cut(shell, c)
    # Open the cabin floor, so the cockpit camera sees the interior.
    cavity = s3d.at(s3d.extrude("cavity", s3d.rect(1250, 2060, r=160), 900), y=-500, z=380)
    shell = s3d.cut(shell, cavity)
    # Headlight lids at the front corners (closed pop-ups): patches of the bonnet with a gap around them.
    lids = []
    for side in (-1, 1):
        tag = "l" if side < 0 else "r"
        lid = s3d.intersect(s3d.copy(shell), lid_block("paint_lid_" + tag, side, 0))
        paint(lid)
        lids.append(lid)
        shell = s3d.cut(shell, lid_block("lid_pocket", side, 7))
        well = s3d.intersect(body_solid("trim_lid_well_" + tag, -6, 40), lid_block("well_box", side, 9))
        plastic(well, "#040405", 0.7)
        lids.append(well)
    # Shut lines: bonnet sides and rear edge, boot lid, doors.
    cuts = []
    for side in (-1, 1):
        xs = side * 700
        cuts.append(line_cutter([(xs, y, interp(DECK, y), 1, 0) for y in (650, 1000, 1350, 1700, 1730)]))
        xt = side * 690
        cuts.append(line_cutter([(xt, y, interp(DECK, y), 1, 0) for y in (-1660, -1900, -2100, -2190)]))
        for y in (585, -712):  # door front and rear edges, down the side
            xside = side * 852
            cuts.append(s3d.at(s3d.box("shutline", 60, 3, 620), x=xside, y=y, z=250))
        cuts.append(s3d.at(s3d.box("shutline", 60, 1297, 3), x=side * 852, y=(585 - 712) / 2, z=250))
    cuts.append(line_cutter([(x, 655, interp(DECK, 655), 0, 1) for x in (-700, 0, 700)]))
    cuts.append(line_cutter([(x, -1660, interp(DECK, -1660), 0, 1) for x in (-690, 0, 690)]))
    for c in cuts:
        shell = s3d.cut(shell, c)
    paint(shell)
    return shell, lids


def lid_block(name, side, pad):
    """Footprint of a headlight lid (plan), from below the bonnet up through it."""
    x0, x1, y0, y1 = 405 - pad, 752 + pad, 1735 - pad, 1998 + pad
    a, b = (x0, x1) if side > 0 else (-x1, -x0)
    return slab(name, a, b, y0, y1, 520, 1000)


# ------------------------------------------------------------------ greenhouse
CAB_N = 8.0
BELT_Z, ROOF_Z, ROOF_R = 850.0, 1262.0, 45.0
OPEN_Z0, OPEN_Z1 = 864.0, 1214.0


def y_front(z):  # windshield line
    return 612 - (z - 862) * 1.455


def y_rear(z):   # rear window line
    return -1570 + (z - 905) * 1.737


def cab_width(z):
    return 1390 - (z - BELT_Z) * 0.70


def station_dims(z, grow=0.0):
    """Plan box of the greenhouse at height z: (centre y, half width a, half length b)."""
    yf, yr, w = y_front(z) + grow, y_rear(z) - grow, cab_width(z) + 2 * grow
    top = ROOF_Z + grow
    if z > top - ROOF_R:  # rounded roof edge
        t = min(1.0, (z - (top - ROOF_R)) / ROOF_R)
        inset = ROOF_R * (1 - math.sqrt(max(0.0, 1 - t * t)))
        yf, yr, w = yf - inset, yr + inset, w - 2 * inset
    return (yf + yr) / 2, w / 2, (yf - yr) / 2


def cab_loft(name, grow=0.0, z0=835.0):
    top = ROOF_Z + grow
    zs = [z0 + (top - ROOF_R - z0) * i / 10 for i in range(11)]
    zs += [top - ROOF_R + ROOF_R * math.sin(math.pi / 2 * i / 8) for i in range(1, 9)]
    secs = []
    for z in zs:
        yc, a, b = station_dims(z, grow)
        secs.append(s3d.station(z, 2 * a, 2 * b, y=yc, n=CAB_N))
    with s3d.facets(72, smooth=True):
        return s3d.loft(name, *secs)


def cab_hollow(name, grow, t):
    outer = cab_loft(name, grow)
    inner = cab_loft(name + "_in", grow - t, z0=700)
    return s3d.cut(outer, inner)


def corner(z, theta, sx, sy, grow=0.0):
    """Point on the greenhouse outline at height z, superellipse angle theta (deg) in the
    (sx, sy) quadrant; returns point, in-plane outward normal and tangent."""
    yc, a, b = station_dims(z, grow)
    th = math.radians(theta)
    c, s = math.cos(th), math.sin(th)
    px, py = a * c ** (2 / CAB_N), b * s ** (2 / CAB_N)
    nx, ny = (px / a) ** (CAB_N - 1) / a, (py / b) ** (CAB_N - 1) / b
    ln = math.hypot(nx, ny)
    nx, ny = nx / ln, ny / ln
    return (sx * px, yc + sy * py), (sx * nx, sy * ny), (-sx * ny * sy * sx, sy * nx * sx * sx)


A_THETA, C_THETA, PILLAR_HALF = 62.0, 50.0, 26.0
B_Y0, B_Y1 = -703.0, -655.0


def pillar_edge(z, theta, sx, sy, k):
    """Edge points (inner, outer) of a corner pillar: k = -1 one side of the pillar, +1 the other."""
    (px, py), (nx, ny), _ = corner(z, theta, sx, sy)
    # tangent along the outline, pointing away from the side face toward the end face
    tx, ty = -ny, nx
    if (tx * sx) > 0:  # make the tangent point toward the car's centre line in x
        tx, ty = -tx, -ty
    ex, ey = px + tx * PILLAR_HALF * k, py + ty * PILLAR_HALF * k
    return [(ex - nx * 140, ey - ny * 140), (ex + nx * 140, ey + ny * 140)]


def hull_from(name, rings):
    pts = []
    for z, xy in rings:
        pts += [(x, y, z) for x, y in xy]
    return s3d.hull(name, pts)


def corner_pillar(name, theta, sx, sy):
    rings = []
    for z in (BELT_Z - 4, OPEN_Z1 + 6):
        rings.append((z, pillar_edge(z, theta, sx, sy, -1) + pillar_edge(z, theta, sx, sy, 1)))
    return hull_from(name, rings)


def b_pillar(name, sx):
    rings = []
    for z in (BELT_Z - 4, OPEN_Z1 + 6):
        _, a, _ = station_dims(z)
        rings.append((z, [(sx * a * 0.45, B_Y0), (sx * (a + 120), B_Y0), (sx * a * 0.45, B_Y1), (sx * (a + 120), B_Y1)]))
    return hull_from(name, rings)


def openings():
    """Window openings as convex volumes: windshield, side windows, quarter windows, rear window."""
    out = []
    z0, z1 = OPEN_Z0, OPEN_Z1
    # Windshield: in front of both A pillars (their end-face edges, k=+1).
    rings = []
    for z in (z0, z1):
        pts = []
        for sx in (-1, 1):
            e = pillar_edge(z, A_THETA, sx, 1, 1)
            pts += e + [(x, y + 700) for x, y in e]
        rings.append((z, pts))
    out.append(("windshield", hull_from("open_windshield", rings)))
    rings = []
    for z in (z0, z1):
        pts = []
        for sx in (-1, 1):
            e = pillar_edge(z, C_THETA, sx, -1, 1)
            pts += e + [(x, y - 700) for x, y in e]
        rings.append((z, pts))
    out.append(("rear", hull_from("open_rear", rings)))
    for sx in (-1, 1):
        tag = "l" if sx < 0 else "r"
        rings = []
        for z in (z0, z1):
            _, a, _ = station_dims(z)
            e = pillar_edge(z, A_THETA, sx, 1, -1)
            rings.append((z, e + [(sx * a * 0.45, B_Y1), (sx * (a + 140), B_Y1)]))
        out.append(("side_" + tag, hull_from("open_side", rings)))
        rings = []
        for z in (z0, z1):
            _, a, _ = station_dims(z)
            e = pillar_edge(z, C_THETA, sx, -1, -1)
            rings.append((z, e + [(sx * a * 0.45, B_Y0), (sx * (a + 140), B_Y0)]))
        out.append(("quarter_" + tag, hull_from("open_quarter", rings)))
    return out


def greenhouse():
    holes = openings()
    cabin = cab_hollow("paint_cabin", 0.0, 16)
    for _, h in holes:
        cabin = s3d.cut(cabin, s3d.copy(h))
    paint(cabin)
    panes = []
    for name, h in holes:
        pane = s3d.intersect(cab_hollow("glass_" + name, 1.5, 5), h)
        s3d.material(pane, "glass", color="#1a2027", roughness=0.03)
        panes.append(pane)
    trims = []
    # Blacked-out B and C pillars, and the black window seal along the belt.
    for sx in (-1, 1):
        tag = "l" if sx < 0 else "r"
        for name, tool in (("a", corner_pillar("ap", A_THETA, sx, 1)), ("b", b_pillar("bp", sx)),
                           ("c", corner_pillar("cp", C_THETA, sx, -1))):
            t = s3d.intersect(cab_hollow("trim_pillar_%s_%s" % (name, tag), 2.5, 5), tool)
            plastic(t, "#0a0a0c", 0.35)
            trims.append(t)
    # Headliner: grey cloth on the inside of the roof (seen from the cockpit).
    liner = s3d.intersect(cab_hollow("trim_headliner", -15.5, 5), slab("liner_box", -1000, 1000, -2200, 1000, OPEN_Z1 - 30, 1400))
    plastic(liner, "#6e6a64", 0.95)
    trims.append(liner)
    seal = s3d.intersect(cab_hollow("trim_belt_seal", 2.5, 8), slab("seal_box", -1000, 1000, -2200, 1000, BELT_Z - 6, OPEN_Z0 + 1))
    plastic(seal, "#0a0a0c", 0.5)
    trims.append(seal)
    return cabin, s3d.group("windows", *panes), trims


# ------------------------------------------------------------------ lights and trim
def front_lights():
    out = []
    # Dark lamp slit across the nose, under the lids.
    for p in skin_patch("trim_nose_slit", 0, 790, 1985, 2060, 526, 574, grow=3, mirror=True):
        plastic(p, "#060607", 0.15)
        out.append(p)
    # Driving lamps (they light up) and amber indicators in the bumper.
    for p in skin_patch("headlight", 552, 650, 1900, 2200, 372, 432, grow=5):
        s3d.material(p, "glossy_plastic", color="#e8eef2", roughness=0.05)
        out.append(p)
    for p in skin_patch("taillight_indicator_front", 655, 830, 1800, 2200, 372, 432, grow=5):
        s3d.material(p, "glossy_plastic", color="#f08a2a", roughness=0.08)
        out.append(p)
    return out


def rear_lights():
    out = []
    y1 = TAIL_Y + 170
    for p in skin_patch("taillight_indicator_rear", 752, 900, TAIL_Y - 50, y1, 578, 768, grow=4):
        s3d.material(p, "glossy_plastic", color="#e2781e", roughness=0.08)
        out.append(p)
    for p in skin_patch("taillight", 360, 752, TAIL_Y - 50, y1, 642, 768, grow=4):
        s3d.material(p, "plastic", color="#c4161f", roughness=0.25)
        out.append(p)
    for p in skin_patch("taillight_lower", 515, 752, TAIL_Y - 50, y1, 578, 642, grow=4):
        s3d.material(p, "plastic", color="#c4161f", roughness=0.25)
        out.append(p)
    for p in skin_patch("trim_reverse", 360, 515, TAIL_Y - 50, y1, 578, 642, grow=4):
        s3d.material(p, "glossy_plastic", color="#d9dde0", roughness=0.06)
        out.append(p)
    for p in skin_patch("trim_tail_panel", -360, 360, TAIL_Y - 50, y1, 578, 768, grow=4, mirror=False):
        s3d.material(p, "glossy_plastic", color="#141416", roughness=0.12)
        out.append(p)
    # Thin dividers between the lamp rows.
    for p in skin_patch("trim_tail_divider", -900, 900, TAIL_Y - 50, y1, 638, 646, grow=5, mirror=False):
        plastic(p, "#1a1a1c", 0.4)
        out.append(p)
    return out


def side_markers():
    out = []
    for side in (-1, 1):
        x0 = 700 if side > 0 else -1000
        x1 = 1000 if side > 0 else -700
        p = s3d.intersect(body_solid("taillight_indicator_side_" + ("l" if side < 0 else "r"), 5, 48),
                          slab("marker_box", x0, x1, 690, 770, 488, 514))
        s3d.material(p, "glossy_plastic", color="#f08a2a", roughness=0.08)
        out.append(p)
    return out


def mouldings():
    """The black rubbing strip all the way round, and the dark lower valances."""
    band = s3d.intersect(body_solid("trim_moulding", 6, 64), slab("band_box", -1000, 1000, -2400, 2300, 430, 470))
    band = s3d.cut(band, body_solid("band_inner", -12, 48))
    for c in arch_cutters():
        band = s3d.cut(band, c)
    plastic(band, "#101012", 0.45)
    out = [band]
    rear = s3d.intersect(body_solid("trim_rear_valance", 3, 48), slab("val_box", -900, 900, TAIL_Y - 60, TAIL_Y + 260, 160, 228))
    out.append(plastic(rear))
    return out


def front_bumper_trim():
    out = []
    for name, x0, x1, z0, z1, mirror in (("trim_grille_upper", 0, 548, 376, 428, False),
                                          ("trim_intake_outer", 565, 800, 212, 292, True),
                                          ("trim_intake_centre", 0, 470, 215, 292, False)):
        for p in skin_patch(name, x0 if mirror else -x1, x1, 1900, 2200, z0, z1, grow=3, mirror=mirror):
            out.append(plastic(p, "#08080a", 0.6))
    # Slats across the intakes.
    for z in (238, 266):
        for p in skin_patch("trim_slat", -460, 460, 1900, 2200, z, z + 6, grow=6, mirror=False):
            out.append(plastic(p, "#2a2a2e", 0.5))
    return out


def rear_bumper_trim():
    out = []
    for p in skin_patch("trim_bumper_gap", -900, 900, TAIL_Y - 60, TAIL_Y + 200, 548, 554, grow=1, mirror=False):
        out.append(plastic(p, "#141416", 0.6))
    return out


def plates():
    out = []
    for p in skin_patch("plate_front", -180, 180, 1900, 2200, 252, 422, grow=8, mirror=False):
        out.append(plastic(p, "#e3e0d6", 0.5))
    for p in skin_patch("plate_rear", -165, 165, TAIL_Y - 60, TAIL_Y + 120, 252, 418, grow=7, mirror=False):
        out.append(plastic(p, "#e3e0d6", 0.5))
    return out


def mirrors():
    out = []
    for side in (-1, 1):
        with s3d.facets(28, smooth=True):
            head = s3d.body("trim_mirror", plan=[(-60, 70), (0, 165), (60, 140)], top=[(-60, 40), (0, 52), (60, 44)],
                            bottom=[(-60, -40), (0, -50), (60, -42)], n=3.0)
            head = s3d.at(head, x=side * 782, y=300, z=912)
            base = s3d.hull("trim_mirror_base", [(side * 670, 360, 850), (side * 670, 225, 850), (side * 700, 225, 850),
                                                  (side * 700, 360, 850), (side * 690, 330, 900), (side * 690, 255, 900),
                                                  (side * 735, 330, 905), (side * 735, 255, 905)])
        plastic(head, "#0d0d0f", 0.4)
        plastic(base, "#0d0d0f", 0.5)
        glass = s3d.at(s3d.box("glass_mirror", 140, 4, 74), x=side * 782, y=238, z=875)
        s3d.material(glass, "glass", color="#3a4148", roughness=0.02)
        out += [head, base, glass]
    return out


def door_handles():
    out = []
    for side in (-1, 1):
        x0, x1 = (780, 1000) if side > 0 else (-1000, -780)
        well = s3d.intersect(body_solid("trim_handle_" + ("l" if side < 0 else "r"), 2.5, 48),
                             slab("handle_box", x0, x1, -628, -472, 690, 744))
        plastic(well, "#141416", 0.4)
        bar = s3d.intersect(body_solid("chrome_handle", 6, 48), slab("bar_box", x0, x1, -612, -488, 712, 724))
        s3d.material(bar, "chrome")
        out += [well, bar]
    return out


def rear_wing(span=1430, chord=380, thick=42, lift=84):
    y = -1905
    base = interp(DECK, y)
    with s3d.facets(32, smooth=True):
        blade = s3d.body("paint_wing", plan=[(-span / 2, chord * 0.75), (-span / 2 + 70, chord), (span / 2 - 70, chord),
                                             (span / 2, chord * 0.75)], top=thick / 2, bottom=-thick / 2, n=2.6)
    blade = s3d.at(blade, rz=90)
    blade = s3d.transform(blade, rx=-9)
    blade = s3d.transform(blade, y=y, z=base + lift)
    parts = [paint(blade)]
    for side in (-1, 1):
        # End supports that sweep down onto the boot lid.
        sup = s3d.hull("paint_wing_support", [
            (side * 690, y - 150, base + lift + 10), (side * 715, y - 150, base + lift + 10),
            (side * 690, y + 160, base + lift - 15), (side * 715, y + 160, base + lift - 15),
            (side * 690, y - 120, base - 10), (side * 712, y - 120, base - 10),
            (side * 690, y + 60, base - 10), (side * 712, y + 60, base - 10)])
        parts.append(paint(sup))
    return s3d.group("rear_wing", *parts)


def exhaust():
    x, z = -560, 205
    with s3d.facets(32, smooth=True):
        tip = s3d.at(s3d.tube("chrome_exhaust_tip", 92, 80, 200), rx=90, x=x, y=TAIL_Y + 150, z=z)
        inner = s3d.at(s3d.cylinder("trim_exhaust_inner", 82, 8), rx=90, x=x, y=TAIL_Y + 60, z=z)
        pipe = s3d.wire("trim_exhaust_pipe", [(x, TAIL_Y + 140, z), (x, -1900, z), (-420, -1700, 175), (-160, -1500, 160),
                                               (-160, 300, 160), (-160, 1300, 175)], 60, fillet=120)
        muffler = s3d.at(s3d.extrude("trim_muffler", s3d.rect(360, 520, r=80), 160), x=-330, y=-1880, z=150)
    s3d.material(tip, "chrome")
    plastic(inner, "#050505", 0.8)
    s3d.material(pipe, "brushed_steel", color="#4a4744", roughness=0.6, metallic=1.0)
    s3d.material(muffler, "brushed_steel", color="#55524e", roughness=0.55, metallic=1.0)
    return [tip, inner, pipe, muffler]


def underbody():
    out = []
    floor = s3d.at(s3d.extrude("trim_floor", s3d.rect(1460, 3700, r=220), 16), y=-120, z=176)
    out.append(plastic(floor, "#0a0a0a", 0.9))
    tunnel = s3d.at(s3d.extrude("trim_tunnel", s3d.rect(260, 2300, r=90), 120), y=-100, z=150)
    out.append(plastic(tunnel, "#121212", 0.8))
    # Front subframe and control arms, rear axle with diff and arms.
    for y, w in ((FRONT_AXLE, 1050), (REAR_AXLE, 980)):
        cross = s3d.at(s3d.box("trim_subframe", w, 110, 80), y=y + (90 if y > 0 else -60), z=170)
        out.append(plastic(cross, "#1c1c1e", 0.7))
        for side in (-1, 1):
            arm = s3d.hull("trim_arm", [(side * 380, y - 150, 190), (side * 380, y + 150, 190), (side * 640, y, 230),
                                        (side * 380, y - 150, 215), (side * 380, y + 150, 215), (side * 640, y, 255)])
            out.append(plastic(arm, "#202022", 0.6))
            with s3d.facets(24, smooth=True):
                shaft = s3d.at(s3d.cylinder("trim_driveshaft", 50, 520), ry=90, x=side * 120 if side > 0 else -640,
                               y=y, z=WHEEL_D / 2)
            if y < 0:
                out.append(plastic(shaft, "#2a2a2c", 0.5))
    diff = s3d.at(s3d.extrude("trim_diff", s3d.rect(300, 260, r=60), 220), y=REAR_AXLE, z=190)
    out.append(plastic(diff, "#262628", 0.6))
    with s3d.facets(24, smooth=True):
        prop = s3d.at(s3d.cylinder("trim_propshaft", 70, 2200), rx=-90, y=REAR_AXLE + 130, z=230)
    out.append(plastic(prop, "#2a2a2c", 0.5))
    return out


# ------------------------------------------------------------------ interior
def coupe_interior():
    """Cabin interior for the editable model (.blend / FBX / OBJ). The game draws its own
    interior, so this goes in a separate file. Right-hand drive."""
    parts = []
    with s3d.facets(32, smooth=True):
        dash = s3d.body("trim_dash", plan=[(150, 1380), (330, 1440), (520, 1300)], top=[(150, 900), (330, 945), (520, 905)],
                        bottom=[(150, 700), (330, 640), (520, 700)], n=3.5)
        parts.append(plastic(dash, "#1d1d20", 0.7))
        hood = s3d.at(s3d.extrude("trim_gauge_hood", s3d.rect(440, 200, r=60), 70), x=370, y=230, z=925)
        parts.append(plastic(hood, "#18181a", 0.7))
        console = s3d.body("trim_console", plan=[(-700, 200), (0, 230), (330, 260)], top=[(-700, 520), (0, 560), (330, 760)],
                           bottom=380, n=4)
        parts.append(plastic(console, "#202023", 0.7))
        for sx in (-1, 1):
            base = s3d.body("trim_seat_base", plan=[(-820, 460), (-600, 500), (-360, 470)], top=[(-820, 520), (-600, 500), (-360, 545)],
                            bottom=400, n=3)
            back = s3d.body("trim_seat_back", plan=[(0, 480), (300, 500), (620, 400)], top=60, bottom=-60, n=3)
            back = s3d.at(back, rx=72, x=0, y=0, z=0)
            back = s3d.transform(back, x=sx * 370, y=-870, z=500)
            parts += [plastic(s3d.at(base, x=sx * 370), "#2a2526", 0.85), plastic(back, "#2a2526", 0.85)]
        bench = s3d.body("trim_rear_bench", plan=[(-1420, 1150), (-1250, 1200), (-1080, 1150)], top=[(-1420, 560), (-1250, 540), (-1080, 560)],
                         bottom=420, n=3)
        parts.append(plastic(bench, "#2a2526", 0.85))
        wheel = s3d.at(s3d.torus("trim_steering_wheel", 360, 30), rx=-62, x=370, y=-60, z=930)
        hub = s3d.at(s3d.cylinder("trim_steering_hub", 90, 50), rx=-62, x=370, y=-40, z=920)
        col = s3d.wire("trim_steering_column", [(370, 0, 905), (370, 300, 800)], 50)
        parts += [plastic(wheel, "#151517", 0.6), plastic(hub, "#151517", 0.6), plastic(col, "#151517", 0.6)]
        lever = s3d.wire("trim_gear_lever", [(0, 60, 560), (0, 40, 680)], 18)
        knob = s3d.at(s3d.sphere("trim_gear_knob", 46), y=40, z=670)
        parts += [plastic(lever, "#151517", 0.5), plastic(knob, "#151517", 0.5)]
    carpet = s3d.at(s3d.extrude("trim_carpet", s3d.rect(1240, 2000, r=150), 12), y=-500, z=380)
    parts.append(plastic(carpet, "#141416", 0.95))
    return s3d.assembly("coupe_interior", *parts)


# ------------------------------------------------------------------ wheel
def coupe_wheel():
    return s3d.assembly("coupe_wheel", tyre_part(), rim_part(), brake())


def tyre_part(d=WHEEL_D, w=WHEEL_W, rim_d=RIM_D):
    r, ri, hw = d / 2, rim_d / 2 - 4, w / 2
    profile = s3d.poly([(ri, -hw + 12), (r - 34, -hw), (r - 8, -hw + 16), (r, -hw + 44), (r, hw - 44), (r - 8, hw - 16),
                        (r - 34, hw), (ri, hw - 12)], fillet=10)
    with s3d.facets(56, smooth=True):
        t = s3d.revolve("tyre", profile)
        for z in (-48, 0, 48):
            t = s3d.cut(t, s3d.at(s3d.torus("groove", d + 2, 11), z=z))
    t = s3d.at(t, ry=90)
    s3d.material(t, "rubber", color="#141414", roughness=0.92)
    return t


def rim_part(d=RIM_D, w=190, holes=5):
    """Flat 5-hole dish wheel: a barrel, a slightly dished face with five rounded trapezoid windows."""
    r, hw = d / 2, w / 2
    barrel = s3d.poly([(r - 16, -hw), (r + 6, -hw), (r + 6, -hw + 14), (r - 9, -hw + 22), (r - 9, hw - 22),
                       (r + 6, hw - 14), (r + 6, hw), (r - 16, hw)])
    face_z = hw - 26
    with s3d.facets(72, smooth=True):
        rim = s3d.revolve("rim_barrel", barrel)
        dish = s3d.revolve("rim_face", s3d.poly([(0, face_z - 22), (r - 12, face_z - 8), (r - 12, face_z + 6),
                                                 (0, face_z - 6)]))
        for k in range(holes):
            win = s3d.extrude("hole", s3d.poly([(-28, 70), (28, 70), (62, r - 34), (-62, r - 34)], fillet=16), 80)
            win = s3d.transform(s3d.at(win, z=face_z - 50), rz=k * 360 / holes + 36)
            dish = s3d.cut(dish, win)
        rim = s3d.join(rim, dish)
        nuts = s3d.at(s3d.cylinder("chrome_nut", 20, 16), on=s3d.ring(holes, 54), z=face_z - 4)
        cap = s3d.at(s3d.dome("rim_cap", 74, 16), z=face_z - 2)
    rim = s3d.at(rim, ry=90)
    s3d.material(rim, "aluminium", color="#c9cbcf", roughness=0.3, metallic=1.0)
    rest = []
    for p in list(nuts):
        q = s3d.transform(p, ry=90)
        s3d.material(q, "chrome")
        rest.append(q)
    cap = s3d.transform(cap, ry=90)
    s3d.material(cap, "aluminium", color="#8d9095", roughness=0.35, metallic=1.0)
    rest.append(cap)
    return s3d.group("rim", rim, *rest)


def brake(d=280):
    with s3d.facets(56, smooth=True):
        disc = s3d.tube("disc_rotor", d, 140, 24)
    disc = s3d.at(disc, ry=90, x=-34)
    s3d.material(disc, "brushed_steel", color="#5b5d60", roughness=0.4, metallic=1.0)
    with s3d.facets(16, smooth=True):
        cal = s3d.at(s3d.extrude("trim_caliper", s3d.rect(70, 150, r=20), 110), ry=90, x=-80, y=-90, z=125)
    plastic(cal, "#2b2c30", 0.45)
    return s3d.group("brake", disc, cal)


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "."
    s3d.export(coupe_body(), out + "/coupe_body.glb", trace=True)
    s3d.empty_scene()
    s3d.export(coupe_wheel(), out + "/coupe_wheel.glb", trace=True)
    s3d.empty_scene()
    s3d.export(coupe_interior(), out + "/coupe_interior.glb", trace=True)
