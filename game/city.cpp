// Night city track: a grid of streets with blocks of buildings, shop fronts,
// neon signs, billboards, street lamps, traffic lights and an elevated
// section of the race route. Everything is generated from a fixed seed.
//
// Layout: streets run along x = i*P and z = j*P. The race route follows the
// streets with rounded corners; on the row z = 6P it climbs onto an elevated
// deck that passes over three cross streets and comes back down.
#include <algorithm>
#include <map>

#include "textures.h"
#include "track.h"

namespace {

struct Bins {
    std::map<int, MeshData> bins;
    MeshData& operator[](int mat) {
        MeshData& m = bins[mat];
        if (m.sub.empty()) m.material(mat);
        return m;
    }
    void flushInto(MeshData& out) {
        for (auto& kv : bins) {
            kv.second.finish();
            out.append(kv.second, identity());
        }
        bins.clear();
    }
};

const float P = 110.0f;      // grid spacing
const float HW = 8.0f;       // street half width (curb line)
const float SW = 4.5f;       // pavement width
const float CURB = 0.15f;    // curb height
const float CHAMF = 5.0f;    // rounded block corners
const float R_TURN = 22.0f;  // route corner radius
const int IX0 = -1, IX1 = 8, JZ0 = -2, JZ1 = 7;  // street lines


void collideQuad(CollisionWorld& w, Vec3 a, Vec3 b, Vec3 c, Vec3 d, int surface) {
    w.addTriangle(a, b, c, surface);
    w.addTriangle(a, c, d, surface);
}

// Quad with explicit texture coordinates per corner; winding fixed from n.
void quadUV(MeshData& m, Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, Vec3 n, Vec2 t0, Vec2 t1, Vec2 t2, Vec2 t3) {
    uint32_t a = m.vertex(p0, n, t0.x, t0.y), b = m.vertex(p1, n, t1.x, t1.y), c = m.vertex(p2, n, t2.x, t2.y),
             d = m.vertex(p3, n, t3.x, t3.y);
    if (dot(cross(p1 - p0, p2 - p0), n) >= 0) { m.tri(a, b, c); m.tri(a, c, d); }
    else { m.tri(a, c, b); m.tri(a, d, c); }
}

// Elevation of the race route's deck (only on the row z = 6P).
float deckY(float x, float z) {
    if (std::fabs(z - 6 * P) > 12 || x < 2 * P || x > 6 * P) return 0;
    return 8.0f * smoothstepf(2 * P + 24, 2 * P + 74, x) * (1.0f - smoothstepf(5 * P + 36, 5 * P + 86, x));
}
bool underDeck(int i, int j) { return j == 6 && i >= 2 && i < 6; }  // street segment (i,j)->(i+1,j)

// Viewer's right when looking at a face with outward normal n.
Vec3 faceRight(Vec3 n) { return cross(Vec3{0, 1, 0}, -n); }

// Random shop sign (cell 13 is the start banner and is kept for the gantry).
int randSign(Rng& r) {
    int k = (int)(r.f() * 15);
    return k >= 13 ? k + 1 : k;
}

struct Ctx {
    const TrackMaterials& M;
    CollisionWorld& W;
    Bins& bins;
    Rng& rng;
    std::vector<TrackLamp>& lamps;
};

// ------------------------------------------------------------------ signs
// Flat sign on a facade: centre c (on the wall), outward normal n.
void flatSign(Ctx& C, Vec3 c, Vec3 n, float w, float h, int idx, bool light) {
    Vec3 r = faceRight(n), up{0, 1, 0};
    MeshData& back = C.bins[C.M.darkMetal];
    back.setColor(1, 1, 1, 1);
    Vec3 o = c + n * 0.15f;
    // box behind the face
    back.quad(c + n * 0.02f - r * (w * 0.5f) - up * (h * 0.5f), o - r * (w * 0.5f) - up * (h * 0.5f), o - r * (w * 0.5f) + up * (h * 0.5f),
              c + n * 0.02f - r * (w * 0.5f) + up * (h * 0.5f), -r);
    back.quad(c + n * 0.02f + r * (w * 0.5f) - up * (h * 0.5f), o + r * (w * 0.5f) - up * (h * 0.5f), o + r * (w * 0.5f) + up * (h * 0.5f),
              c + n * 0.02f + r * (w * 0.5f) + up * (h * 0.5f), r);
    back.quad(c + n * 0.02f - r * (w * 0.5f) + up * (h * 0.5f), o - r * (w * 0.5f) + up * (h * 0.5f), o + r * (w * 0.5f) + up * (h * 0.5f),
              c + n * 0.02f + r * (w * 0.5f) + up * (h * 0.5f), up);
    MeshData& s = C.bins[C.M.sign];
    s.setColor(1, 1, 1, 1);
    int col = idx % 2, row = (idx / 2) % 8;
    float u0 = col * 0.5f, u1 = u0 + 0.5f, vt = row / 8.0f, vb = (row + 1) / 8.0f;
    quadUV(s, o - r * (w * 0.5f) - up * (h * 0.5f), o - r * (w * 0.5f) + up * (h * 0.5f), o + r * (w * 0.5f) + up * (h * 0.5f),
           o + r * (w * 0.5f) - up * (h * 0.5f), n, {u0, vb}, {u0, vt}, {u1, vt}, {u1, vb});
    if (light) {
        TrackLamp l;
        l.pos = o + n * 1.6f;
        l.dir = n;
        l.color = signColor(idx) * 2.6f;
        l.range = 11;
        l.cosOuter = -2;
        C.lamps.push_back(l);
    }
}

// Vertical blade sign sticking out of a facade, text running top to bottom.
void bladeSign(Ctx& C, Vec3 base, Vec3 n, float h, int idx) {
    Vec3 r = faceRight(n), up{0, 1, 0};
    const float w = 1.3f, depth = 0.3f;
    Vec3 c = base + n * (0.35f + w * 0.5f);  // centre of the blade at its bottom
    MeshData& f = C.bins[C.M.darkMetal];
    f.setColor(1, 1, 1, 1);
    f.box(c + up * (h * 0.5f), Vec3{std::fabs(n.x) * w + std::fabs(r.x) * depth, h, std::fabs(n.z) * w + std::fabs(r.z) * depth});
    f.box(base + n * 0.2f + up * (h - 0.3f), Vec3{std::fabs(n.x) * 0.4f + 0.1f, 0.15f, std::fabs(n.z) * 0.4f + 0.1f}, false);
    MeshData& s = C.bins[C.M.sign];
    s.setColor(1, 1, 1, 1);
    int col = idx % 2, row = (idx / 2) % 8;
    float u0 = col * 0.5f, u1 = u0 + 0.5f, vt = row / 8.0f, vb = (row + 1) / 8.0f;
    for (int side = -1; side <= 1; side += 2) {
        Vec3 fn = r * (float)side;
        Vec3 fc = c + fn * (depth * 0.5f + 0.01f);
        Vec3 fr = faceRight(fn);  // viewer's right on this face
        Vec3 tl = fc - fr * (w * 0.5f) + up * (h - 0.1f), tr = fc + fr * (w * 0.5f) + up * (h - 0.1f);
        Vec3 bl = fc - fr * (w * 0.5f) + up * 0.1f, br = fc + fr * (w * 0.5f) + up * 0.1f;
        // rotated text: top of the letters faces right
        quadUV(s, bl, tl, tr, br, fn, {u1, vb}, {u0, vb}, {u0, vt}, {u1, vt});
    }
    TrackLamp l;
    l.pos = c + up * (h * 0.5f) + n * 1.0f;
    l.dir = n;
    l.color = signColor(idx) * 3.2f;
    l.range = 13;
    l.cosOuter = -2;
    C.lamps.push_back(l);
}

// ------------------------------------------------------------------ buildings
struct Lot {
    float x0, z0, x1, z1;
    bool street[4];  // -z, +x, +z, -x faces open to a street
};

// One facade: wall from a to b (ground points), heights y0..y1.
void facadeWall(MeshData& m, Vec3 a, Vec3 b, Vec3 n, float y0, float y1, float uOff, float vOff, float tileW, float tileH) {
    float len = length(Vec3{b.x - a.x, 0, b.z - a.z});
    Vec3 r = faceRight(n);
    // order a->b along the viewer's right so the texture is not mirrored
    if (dot(b - a, r) < 0) std::swap(a, b);
    Vec3 p0{a.x, y0, a.z}, p1{a.x, y1, a.z}, p2{b.x, y1, b.z}, p3{b.x, y0, b.z};
    float u0 = uOff, u1 = uOff + len / tileW;
    float vb = vOff, vt = vOff - (y1 - y0) / tileH;
    m.quad(p0, p1, p2, p3, n, {u0, vb}, {u1, vt});
}

void building(Ctx& C, const Lot& L, float y0, float H, int style, Vec3 tint, bool shops, bool topTier) {
    const TrackMaterials& M = C.M;
    int fmat = style == 0 ? M.facade0 : style == 1 ? M.facade1 : style == 2 ? M.facade2 : M.facade3;
    MeshData& fac = C.bins[fmat];
    fac.setColor(tint.x, tint.y, tint.z, 1);
    float uOff = (float)(int)(C.rng.f() * 8) / 8.0f, vOff = (float)(int)(C.rng.f() * 8) / 8.0f;
    Vec3 corners[4] = {{L.x0, 0, L.z0}, {L.x1, 0, L.z0}, {L.x1, 0, L.z1}, {L.x0, 0, L.z1}};
    Vec3 normals[4] = {{0, 0, -1}, {1, 0, 0}, {0, 0, 1}, {-1, 0, 0}};
    for (int f = 0; f < 4; f++) {
        Vec3 a = corners[f], b = corners[(f + 1) % 4], n = normals[f];
        bool shop = shops && L.street[f] && !topTier && H > 8;
        float fy0 = shop ? y0 + 4.5f : y0;
        facadeWall(fac, a, b, n, fy0, H, uOff + f * 0.375f, vOff, 16.0f, 24.5f);
        if (shop) {
            MeshData& st = C.bins[M.storefront];
            st.setColor(1, 1, 1, 1);
            facadeWall(st, a + n * 0.01f, b + n * 0.01f, n, y0, y0 + 4.5f, C.rng.f(), 0, 16.0f, 4.5f);
            // awning/ledge over the shops
            MeshData& d = C.bins[M.darkMetal];
            d.setColor(1, 1, 1, 1);
            Vec3 r = faceRight(n);
            float len = std::fabs(dot(b - a, r));
            Vec3 mid = (a + b) * 0.5f + n * 0.4f + Vec3{0, y0 + 4.55f, 0};
            d.box(mid, {std::fabs(r.x) * len + std::fabs(n.x) * 0.8f, 0.12f, std::fabs(r.z) * len + std::fabs(n.z) * 0.8f}, true);
            // signs over the shop fronts
            float along = 0;
            while (along + 6 < len) {
                float w = 3.5f + C.rng.f() * 3.0f;
                if (C.rng.f() < 0.6f) {
                    Vec3 sc = (dot(b - a, r) > 0 ? a : b) + r * (along + w * 0.5f + 1.0f) + Vec3{0, y0 + 5.4f, 0};
                    flatSign(C, sc, n, w, w * 0.25f, randSign(C.rng), C.rng.f() < 0.35f);
                }
                along += w + 2.0f + C.rng.f() * 6.0f;
            }
            if (H > 16 && len > 14 && C.rng.f() < 0.35f) {
                Vec3 bc = (dot(b - a, r) > 0 ? a : b) + r * (2.0f + C.rng.f() * (len - 4.0f)) + Vec3{0, y0 + 6.5f, 0};
                bladeSign(C, bc, n, std::min(7.0f, H - 9.0f), randSign(C.rng));
            }
        }
    }
    // roof
    MeshData& roof = C.bins[M.roof];
    roof.setColor(1, 1, 1, 1);
    roof.quad({L.x0, H, L.z0}, {L.x0, H, L.z1}, {L.x1, H, L.z1}, {L.x1, H, L.z0}, {0, 1, 0}, {L.x0 / 8, L.z0 / 8}, {L.x1 / 8, L.z1 / 8});
    MeshData& par = C.bins[M.concrete];
    par.setColor(tint.x * 0.5f, tint.y * 0.5f, tint.z * 0.5f, 1);
    float cx = (L.x0 + L.x1) * 0.5f, cz = (L.z0 + L.z1) * 0.5f, sx = L.x1 - L.x0, sz = L.z1 - L.z0;
    par.box({cx, H + 0.5f, L.z0 + 0.15f}, {sx, 1.0f, 0.3f}, false);
    par.box({cx, H + 0.5f, L.z1 - 0.15f}, {sx, 1.0f, 0.3f}, false);
    par.box({L.x0 + 0.15f, H + 0.5f, cz}, {0.3f, 1.0f, sz - 0.6f}, false);
    par.box({L.x1 - 0.15f, H + 0.5f, cz}, {0.3f, 1.0f, sz - 0.6f}, false);
}

void rooftop(Ctx& C, const Lot& L, float H, bool tall) {
    const TrackMaterials& M = C.M;
    float sx = L.x1 - L.x0, sz = L.z1 - L.z0;
    MeshData& st = C.bins[M.steel];
    st.setColor(1, 1, 1, 1);
    int ac = 1 + (int)(C.rng.f() * 4);
    for (int k = 0; k < ac; k++) {
        float x = L.x0 + 2 + C.rng.f() * (sx - 4), z = L.z0 + 2 + C.rng.f() * (sz - 4);
        st.box({x, H + 0.7f, z}, {1.6f + C.rng.f() * 2, 1.4f, 1.6f + C.rng.f() * 2}, false);
    }
    if (C.rng.f() < 0.5f) {
        MeshData& d = C.bins[M.darkMetal];
        d.setColor(1, 1, 1, 1);
        float x = L.x0 + 3 + C.rng.f() * (sx - 6), z = L.z0 + 3 + C.rng.f() * (sz - 6);
        d.box({x, H + 2.5f, z}, {3.2f, 3.0f, 3.2f}, false);
        st.box({x, H + 0.5f, z}, {3.6f, 1.0f, 3.6f}, false);
    }
    if (tall) {
        // antenna mast with a red aircraft beacon
        float x = (L.x0 + L.x1) * 0.5f + (C.rng.f() - 0.5f) * sx * 0.4f, z = (L.z0 + L.z1) * 0.5f + (C.rng.f() - 0.5f) * sz * 0.4f;
        float h = 8 + C.rng.f() * 18;
        st.box({x, H + h * 0.5f, z}, {0.3f, h, 0.3f}, false);
        MeshData& b = C.bins[M.beacon];
        b.setColor(1, 1, 1, 1);
        b.box({x, H + h + 0.25f, z}, {0.6f, 0.5f, 0.6f});
    }
}

// Rooftop billboard facing the street side f of the lot.
void billboard(Ctx& C, const Lot& L, float H, int f) {
    Vec3 normals[4] = {{0, 0, -1}, {1, 0, 0}, {0, 0, 1}, {-1, 0, 0}};
    Vec3 n = normals[f], r = faceRight(n);
    float cx = (L.x0 + L.x1) * 0.5f, cz = (L.z0 + L.z1) * 0.5f;
    float half = std::fabs(dot(Vec3{L.x1 - L.x0, 0, L.z1 - L.z0}, n)) * 0.5f;
    Vec3 c = Vec3{cx, 0, cz} + n * (half - 2.0f);
    float w = std::min(14.0f, std::fabs(dot(Vec3{L.x1 - L.x0, 0, L.z1 - L.z0}, r)) - 2.0f), h = w * 0.5f;
    if (w < 6) return;
    float yb = H + 2.5f;
    MeshData& st = C.bins[C.M.steel];
    st.setColor(1, 1, 1, 1);
    for (float o : {-0.35f, 0.35f}) st.box(c + r * (o * w) + Vec3{0, H + 1.25f + h * 0.5f, 0} - n * 0.8f, {0.35f, 2.5f + h, 0.35f}, false);
    st.box(c + Vec3{0, yb - 0.2f, 0} - n * 0.1f, {std::fabs(r.x) * w + std::fabs(n.x) * 0.8f, 0.2f, std::fabs(r.z) * w + std::fabs(n.z) * 0.8f}, false);
    MeshData& back = C.bins[C.M.darkMetal];
    back.setColor(1, 1, 1, 1);
    back.box(c + Vec3{0, yb + h * 0.5f, 0} - n * 0.2f, {std::fabs(r.x) * w + std::fabs(n.x) * 0.3f, h, std::fabs(r.z) * w + std::fabs(n.z) * 0.3f});
    MeshData& bb = C.bins[C.M.billboard];
    bb.setColor(1, 1, 1, 1);
    int k = (int)(C.rng.f() * 4);
    float u0 = (k % 2) * 0.5f, u1 = u0 + 0.5f, vt = (k / 2) * 0.5f, vb = vt + 0.5f;
    Vec3 o = c - n * 0.04f;
    quadUV(bb, o - r * (w * 0.5f) + Vec3{0, yb, 0}, o - r * (w * 0.5f) + Vec3{0, yb + h, 0}, o + r * (w * 0.5f) + Vec3{0, yb + h, 0},
           o + r * (w * 0.5f) + Vec3{0, yb, 0}, n, {u0, vb}, {u0, vt}, {u1, vt}, {u1, vb});
    // two flood lights in front
    TrackLamp l;
    l.pos = c + n * 3.0f + Vec3{0, yb - 0.5f, 0};
    l.dir = normalize(-n + Vec3{0, 0.6f, 0});
    l.color = Vec3{6, 6, 5.5f};
    l.range = 18;
    l.cosOuter = 0.3f;
    l.cosInner = 0.7f;
    C.lamps.push_back(l);
}

float downtown(float x, float z) {
    float d = length(Vec3{x - 3.6f * P, 0, z - 2.6f * P});
    return clampf(1.0f - d / (5.2f * P), 0, 1);
}

void cityBlock(Ctx& C, int bi, int bj) {
    const TrackMaterials& M = C.M;
    float x0 = bi * P + HW, x1 = (bi + 1) * P - HW, z0 = bj * P + HW, z1 = (bj + 1) * P - HW;
    // slab with chamfered corners
    Vec3 poly[8] = {{x0 + CHAMF, CURB, z0}, {x1 - CHAMF, CURB, z0}, {x1, CURB, z0 + CHAMF}, {x1, CURB, z1 - CHAMF},
                    {x1 - CHAMF, CURB, z1}, {x0 + CHAMF, CURB, z1}, {x0, CURB, z1 - CHAMF}, {x0, CURB, z0 + CHAMF}};
    MeshData& top = C.bins[M.sidewalk];
    top.setColor(1, 1, 1, 1);
    Vec3 ctr{(x0 + x1) * 0.5f, CURB, (z0 + z1) * 0.5f};
    Vec3 up{0, 1, 0};
    uint32_t ic = top.vertex(ctr, up, ctr.x / 4, ctr.z / 4);
    std::vector<uint32_t> idx(8);
    for (int k = 0; k < 8; k++) idx[k] = top.vertex(poly[k], up, poly[k].x / 4, poly[k].z / 4);
    for (int k = 0; k < 8; k++) {
        Vec3 a = poly[k], b = poly[(k + 1) % 8];
        if (dot(cross(a - ctr, b - ctr), up) >= 0) top.tri(ic, idx[k], idx[(k + 1) % 8]);
        else top.tri(ic, idx[(k + 1) % 8], idx[k]);
        C.W.addTriangle(ctr, a, b, SURF_CONCRETE);
        // curb face and wall
        MeshData& curb = C.bins[M.concrete];
        curb.setColor(0.8f, 0.8f, 0.8f, 1);
        Vec3 e = b - a;
        Vec3 n = normalize(Vec3{e.z, 0, -e.x});
        if (dot(n, Vec3{a.x - ctr.x, 0, a.z - ctr.z}) < 0) n = -n;
        curb.quad({a.x, -0.1f, a.z}, {a.x, CURB, a.z}, {b.x, CURB, b.z}, {b.x, -0.1f, b.z}, n, {0, 0}, {length(e) / 2, CURB});
        C.W.addWall({a.x, a.z}, {b.x, b.z}, -1.0f, 2.5f);
    }

    // lots
    float ix0 = x0 + SW, ix1 = x1 - SW, iz0 = z0 + SW, iz1 = z1 - SW;
    int nx = 2 + (C.rng.f() < 0.45f), nz = 2 + (C.rng.f() < 0.45f);
    std::vector<float> cutsX{ix0}, cutsZ{iz0};
    for (int k = 1; k < nx; k++) cutsX.push_back(lerpf(ix0, ix1, (k + (C.rng.f() - 0.5f) * 0.4f) / nx));
    for (int k = 1; k < nz; k++) cutsZ.push_back(lerpf(iz0, iz1, (k + (C.rng.f() - 0.5f) * 0.4f) / nz));
    cutsX.push_back(ix1);
    cutsZ.push_back(iz1);
    for (int a = 0; a < nx; a++)
        for (int b = 0; b < nz; b++) {
            Lot L;
            L.x0 = cutsX[a] + (a > 0 ? 0.6f : 0);
            L.x1 = cutsX[a + 1] - (a < nx - 1 ? 0.6f : 0);
            L.z0 = cutsZ[b] + (b > 0 ? 0.6f : 0);
            L.z1 = cutsZ[b + 1] - (b < nz - 1 ? 0.6f : 0);
            L.street[0] = b == 0;
            L.street[1] = a == nx - 1;
            L.street[2] = b == nz - 1;
            L.street[3] = a == 0;
            bool interior = !(L.street[0] || L.street[1] || L.street[2] || L.street[3]);
            float cx = (L.x0 + L.x1) * 0.5f, cz = (L.z0 + L.z1) * 0.5f;
            float t = downtown(cx, cz);
            float base = lerpf(12.0f, 95.0f, std::pow(t, 1.4f));
            float H = base * (0.6f + 0.8f * C.rng.f());
            if (t > 0.55f && C.rng.f() < 0.35f) H *= 1.7f;
            if (interior) H = std::max(H, 20.0f);
            H = std::max(H, 9.0f + C.rng.f() * 4.0f);
            H = std::floor(H / 3.5f) * 3.5f + 1.0f;
            int style;
            float s = C.rng.f();
            if (t > 0.55f) style = s < 0.55f ? 0 : 3;
            else if (t > 0.25f) style = s < 0.3f ? 0 : (s < 0.55f ? 1 : (s < 0.8f ? 2 : 3));
            else style = s < 0.55f ? 1 : (s < 0.9f ? 2 : 3);
            float g = 0.82f + C.rng.f() * 0.3f;
            Vec3 tint{g * (0.95f + C.rng.f() * 0.1f), g, g * (0.95f + C.rng.f() * 0.1f)};
            bool towerTier = H > 55 && C.rng.f() < 0.45f;
            float H1 = towerTier ? std::floor(H * (0.35f + C.rng.f() * 0.25f) / 3.5f) * 3.5f + 1.0f : H;
            building(C, L, 0, H1, style, tint, true, false);
            if (towerTier) {
                Lot T = L;
                float ix = (L.x1 - L.x0) * (0.12f + C.rng.f() * 0.12f), iz = (L.z1 - L.z0) * (0.12f + C.rng.f() * 0.12f);
                T.x0 += ix; T.x1 -= ix; T.z0 += iz; T.z1 -= iz;
                rooftop(C, L, H1, false);
                building(C, T, H1, H, style == 1 ? 0 : style, tint, false, true);
                rooftop(C, T, H, true);
                if (C.rng.f() < 0.6f) {  // light band around the crown
                    MeshData& band = C.bins[C.M.lampHeadCool];
                    band.setColor(1, 1, 1, 1);
                    float y = H - 1.2f;
                    band.box({(T.x0 + T.x1) * 0.5f, y, (T.z0 + T.z1) * 0.5f}, {T.x1 - T.x0 + 0.2f, 0.35f, T.z1 - T.z0 + 0.2f}, false);
                }
            } else {
                rooftop(C, L, H, H > 45);
                int f = -1;
                for (int k = 0; k < 4; k++)
                    if (L.street[k] && C.rng.f() < 0.5f) f = k;
                if (H < 32 && f >= 0 && C.rng.f() < 0.45f) billboard(C, L, H + 1.0f, f);
            }
        }
}

// ------------------------------------------------------------------ streets
void streetLamp(Ctx& C, Vec3 base, Vec3 toRoad, bool cool) {
    MeshData& pole = C.bins[C.M.steel];
    pole.setColor(0.4f, 0.4f, 0.42f, 1);
    pole.box(base + Vec3{0, 4.25f, 0}, {0.22f, 8.5f, 0.22f}, false);
    Vec3 armEnd = base + toRoad * 2.5f + Vec3{0, 8.5f, 0};
    pole.box((base + Vec3{0, 8.5f, 0} + armEnd) * 0.5f, {std::fabs(toRoad.x) * 2.5f + 0.14f, 0.14f, std::fabs(toRoad.z) * 2.5f + 0.14f}, false);
    MeshData& head = C.bins[cool ? C.M.lampHeadCool : C.M.lampHead];
    head.setColor(1, 1, 1, 1);
    head.box(armEnd - Vec3{0, 0.1f, 0}, {std::fabs(toRoad.x) * 0.9f + 0.35f, 0.14f, std::fabs(toRoad.z) * 0.9f + 0.35f});
    TrackLamp l;
    l.pos = armEnd - Vec3{0, 0.3f, 0};
    l.dir = normalize(Vec3{0, -1, 0} + toRoad * 0.3f);
    l.color = cool ? Vec3{11.0f, 12.0f, 13.5f} : Vec3{14.0f, 8.4f, 3.4f};
    l.range = 34;
    l.cosOuter = 0.1f;
    l.cosInner = 0.62f;
    C.lamps.push_back(l);
}

void trafficLight(Ctx& C, Vec3 base, Vec3 arm, bool greenAlongArmNormal) {
    MeshData& pole = C.bins[C.M.paint];
    pole.setColor(0.08f, 0.08f, 0.09f, 1);
    pole.box(base + Vec3{0, 3.2f, 0}, {0.2f, 6.4f, 0.2f}, false);
    Vec3 end = base + arm * 5.5f + Vec3{0, 6.2f, 0};
    pole.box((base + Vec3{0, 6.2f, 0} + end) * 0.5f, {std::fabs(arm.x) * 5.5f + 0.12f, 0.12f, std::fabs(arm.z) * 5.5f + 0.12f}, false);
    // signal heads: one on the arm (facing along the arm's normal), one on the pole (facing along the arm)
    Vec3 an = Vec3{arm.z, 0, -arm.x};
    struct Head { Vec3 c; Vec3 face; bool green; };
    Head heads[2] = {{end - Vec3{0, 0.75f, 0}, an, greenAlongArmNormal}, {base + Vec3{0, 3.0f, 0} + arm * 0.25f, arm, !greenAlongArmNormal}};
    for (const Head& h : heads) {
        MeshData& box = C.bins[C.M.darkMetal];
        box.setColor(1, 1, 1, 1);
        Vec3 r = faceRight(h.face);
        box.box(h.c, {std::fabs(r.x) * 0.38f + std::fabs(h.face.x) * 0.3f, 1.05f, std::fabs(r.z) * 0.38f + std::fabs(h.face.z) * 0.3f});
        for (int side = -1; side <= 1; side += 2) {
            Vec3 f = h.face * (float)side;
            for (int k = 0; k < 3; k++) {
                int mat = C.M.darkMetal;
                if (k == 0 && !h.green) mat = C.M.trafficRed;
                if (k == 2 && h.green) mat = C.M.trafficGreen;
                MeshData& lm = C.bins[mat];
                lm.setColor(1, 1, 1, 1);
                Vec3 c = h.c + f * 0.16f + Vec3{0, 0.32f - k * 0.32f, 0};
                Vec3 rr = faceRight(f);
                lm.quad(c - rr * 0.11f - Vec3{0, 0.11f, 0}, c - rr * 0.11f + Vec3{0, 0.11f, 0}, c + rr * 0.11f + Vec3{0, 0.11f, 0},
                        c + rr * 0.11f - Vec3{0, 0.11f, 0}, f);
            }
        }
    }
}

// Zebra crossing across a street; c = centre of the crossing, along = street direction.
void zebra(Ctx& C, Vec3 c, Vec3 along) {
    MeshData& p = C.bins[C.M.linePaint];
    p.setColor(1, 1, 1, 1);
    Vec3 across{along.z, 0, -along.x};
    for (float o = -HW + 1.0f; o < HW - 0.6f; o += 1.0f) {
        Vec3 m = c + across * (o + 0.25f) + Vec3{0, 0.012f, 0};
        p.quad(m - across * 0.25f - along * 1.5f, m - across * 0.25f + along * 1.5f, m + across * 0.25f + along * 1.5f, m + across * 0.25f - along * 1.5f,
               {0, 1, 0});
    }
}

}  // namespace

void Track::buildCity(const TrackMaterials& M, CollisionWorld& W, MeshData& out) {
    // ---------------------------------------------------------------- route
    {
        const float pts[][2] = {{0, 4}, {2, 4}, {2, 6}, {7, 6}, {7, 2}, {5, 2}, {5, -1}, {0, -1}};
        const int n = 8;
        std::vector<Vec3> V;
        for (auto& p : pts) V.push_back({p[0] * P, 0, p[1] * P});
        std::vector<Vec3> dense;
        Vec3 cur{0, 0, 0};
        auto line = [&](Vec3 a, Vec3 b) {
            float len = length(b - a);
            int steps = std::max(1, (int)(len / 0.5f));
            for (int k = 0; k < steps; k++) dense.push_back(lerp(a, b, (float)k / steps));
        };
        for (int k = 0; k < n; k++) {
            Vec3 prev = k == 0 ? Vec3{0, 0, -P} : V[k - 1];
            Vec3 next = V[(k + 1) % n];
            Vec3 din = normalize(V[k] - prev), dout = normalize(next - V[k]);
            Vec3 A = V[k] - din * R_TURN, B = V[k] + dout * R_TURN;
            Vec3 Cc = A + dout * R_TURN;
            line(cur, A);
            for (int s = 0; s < 64; s++) {
                float ph = (PI * 0.5f) * s / 64.0f;
                dense.push_back(Cc + (A - Cc) * std::cos(ph) + (B - Cc) * std::sin(ph));
            }
            cur = B;
        }
        line(cur, {0, 0, 0});
        for (Vec3& p : dense) p.y = deckY(p.x, p.z);
        finishSamples(dense);
    }
    auto onRoute = [&](Vec3 p) { return distanceToTrack(p.x, p.z) < 4.0f; };

    Bins bins;
    Rng rng(20261213);
    Ctx C{M, W, bins, rng, lamps};
    Vec3 up{0, 1, 0};

    // ---------------------------------------------------------------- ground
    {
        MeshData& g = bins[M.ground];
        g.setColor(1, 1, 1, 1);
        const float E = 3500;
        g.quad({-E, -0.04f, -E}, {-E, -0.04f, E}, {E, -0.04f, E}, {E, -0.04f, -E}, up, {-E / 16, -E / 16}, {E / 16, E / 16});
        float a0 = (IX0 - 2) * P, a1 = (IX1 + 2) * P, b0 = (JZ0 - 2) * P, b1 = (JZ1 + 2) * P;
        collideQuad(W, {a0, -0.04f, b0}, {a0, -0.04f, b1}, {a1, -0.04f, b1}, {a1, -0.04f, b0}, SURF_CONCRETE);
    }

    // ---------------------------------------------------------------- streets
    for (int i = IX0; i <= IX1; i++)
        for (int j = JZ0; j <= JZ1; j++) {
            float x = i * P, z = j * P;
            // intersection
            MeshData& is = bins[M.asphalt];
            is.setColor(1, 1, 1, 1);
            Vec3 q0{x - HW, 0, z - HW}, q1{x - HW, 0, z + HW}, q2{x + HW, 0, z + HW}, q3{x + HW, 0, z - HW};
            is.quad(q0, q1, q2, q3, up, {q0.x / 8, q0.z / 8}, {q2.x / 8, q2.z / 8});
            collideQuad(W, q0, q1, q2, q3, SURF_ASPHALT);
            // chamfered corners of the blocks leave triangles of road
            for (int cx = -1; cx <= 1; cx += 2)
                for (int cz = -1; cz <= 1; cz += 2) {
                    Vec3 a{x + cx * HW, 0, z + cz * HW}, b{x + cx * (HW + CHAMF), 0, z + cz * HW}, c{x + cx * HW, 0, z + cz * (HW + CHAMF)};
                    uint32_t ia = is.vertex(a, up, a.x / 8, a.z / 8), ib = is.vertex(b, up, b.x / 8, b.z / 8), ic = is.vertex(c, up, c.x / 8, c.z / 8);
                    if (dot(cross(b - a, c - a), up) >= 0) is.tri(ia, ib, ic);
                    else is.tri(ia, ic, ib);
                    W.addTriangle(a, b, c, SURF_ASPHALT);
                }
            // crossings on each arm
            if (j < JZ1) zebra(C, {x, 0, z + HW + 2.2f}, {0, 0, 1});
            if (j > JZ0) zebra(C, {x, 0, z - HW - 2.2f}, {0, 0, 1});
            if (i < IX1 && !(j == 6 && i >= 2 && i <= 5)) zebra(C, {x + HW + 2.2f, 0, z}, {1, 0, 0});
            if (i > IX0 && !(j == 6 && i >= 3 && i <= 6)) zebra(C, {x - HW - 2.2f, 0, z}, {1, 0, 0});
            // traffic lights on two corners
            int arms = (i > IX0) + (i < IX1) + (j > JZ0) + (j < JZ1);
            if (arms >= 3 && !(j == 6 && i >= 3 && i <= 5)) {
                trafficLight(C, {x + HW + 3.0f, CURB, z + HW + 3.0f}, {-1, 0, 0}, true);
                trafficLight(C, {x - HW - 3.0f, CURB, z - HW - 3.0f}, {1, 0, 0}, true);
            }

            // street segments to the east (+x) and north (+z)
            for (int dir = 0; dir < 2; dir++) {
                if (dir == 0 && i == IX1) continue;
                if (dir == 1 && j == JZ1) continue;
                Vec3 along = dir == 0 ? Vec3{1, 0, 0} : Vec3{0, 0, 1};
                Vec3 across{along.z, 0, -along.x};
                Vec3 s0 = Vec3{x, 0, z} + along * HW, s1 = Vec3{x, 0, z} + along * (P - HW);
                float len = P - 2 * HW;
                Vec3 mid = (s0 + s1) * 0.5f;
                if (dir == 0 && underDeck(i, j)) {
                    if (i == 3 || i == 4) {  // plain ground strip below the deck
                        MeshData& gs = bins[M.asphalt];
                        gs.setColor(0.7f, 0.7f, 0.7f, 1);
                        Vec3 a = s0 - across * HW, b = s1 - across * HW, c = s1 + across * HW, d = s0 + across * HW;
                        gs.quad(a, b, c, d, up, {a.x / 8, a.z / 8}, {c.x / 8, c.z / 8});
                        collideQuad(W, a, b, c, d, SURF_ASPHALT);
                    }
                    continue;  // the deck is built below
                }
                MeshData& st = bins[M.street];
                st.setColor(1, 1, 1, 1);
                Vec3 p0 = s0 + across * HW, p1 = s1 + across * HW, p2 = s1 - across * HW, p3 = s0 - across * HW;
                // u across from one curb to the other, v along
                st.quad(p0, p1, p2, p3, up, {0, 0}, {1, len / 16.0f});
                collideQuad(W, p0, p1, p2, p3, SURF_ASPHALT);
                // lamps, alternating sides
                bool cool = onRoute(mid);
                int k = 0;
                for (float d = 12; d < len - 6; d += (cool ? 22.0f : 30.0f), k++) {
                    float side = ((k + i + j) % 2) ? 1.0f : -1.0f;
                    Vec3 base = s0 + along * d + across * (side * (HW + 1.0f)) + Vec3{0, CURB, 0};
                    streetLamp(C, base, across * -side, cool);
                }
            }
        }

    // start / finish line on the route at the origin
    {
        for (int a = 0; a < 16; a++)
            for (int b = 0; b < 2; b++) {
                MeshData& m = bins[((a + b) % 2) ? M.linePaint : M.darkMetal];
                m.setColor(1, 1, 1, 1);
                float x0 = -HW + a, z0 = -0.5f + b * 0.5f;
                m.quad({x0, 0.014f, z0}, {x0, 0.014f, z0 + 0.5f}, {x0 + 1, 0.014f, z0 + 0.5f}, {x0 + 1, 0.014f, z0}, up);
            }
        // gantry with a lit banner
        MeshData& g = bins[M.steel];
        g.setColor(0.5f, 0.5f, 0.52f, 1);
        g.box({-HW - 0.6f, 3.5f, 4}, {0.5f, 7.0f, 0.5f}, false);
        g.box({HW + 0.6f, 3.5f, 4}, {0.5f, 7.0f, 0.5f}, false);
        g.box({0, 7.1f, 4}, {2 * HW + 1.7f, 0.6f, 0.6f}, false);
        flatSign(C, {0, 6.0f, 4.3f}, {0, 0, -1}, 9.0f, 2.25f, 13, true);
        flatSign(C, {0, 6.0f, 3.7f}, {0, 0, 1}, 9.0f, 2.25f, 13, false);
    }

    // ---------------------------------------------------------------- elevated deck
    {
        const float zc = 6 * P, xa = 2 * P + HW, xb = 6 * P - HW, step = 2.0f;
        MeshData& top = bins[M.street];
        top.setColor(1, 1, 1, 1);
        MeshData& con = bins[M.concrete];
        con.setColor(0.55f, 0.55f, 0.58f, 1);
        int lampK = 0;
        for (float x = xa; x < xb - 0.01f; x += step) {
            float xn = std::min(x + step, xb);
            float y0 = deckY(x, zc), y1 = deckY(xn, zc);
            Vec3 a{x, y0, zc - HW}, b{xn, y1, zc - HW}, c{xn, y1, zc + HW}, d{x, y0, zc + HW};
            Vec3 n = normalize(cross(b - a, d - a));
            if (n.y < 0) n = -n;
            // u across (from +z curb to -z curb as on the ground streets), v along
            quadUV(top, d, c, b, a, n, {0, x / 16}, {0, xn / 16}, {1, xn / 16}, {1, x / 16});
            collideQuad(W, a, b, c, d, SURF_ASPHALT);
            for (int side = -1; side <= 1; side += 2) {
                float ze = zc + side * HW;
                Vec3 sn{0, 0, (float)side};
                // outer fascia, inner parapet face and its top
                con.quad({x, y0 - 1.2f, ze + side * 0.3f}, {x, y0 + 1.1f, ze + side * 0.3f}, {xn, y1 + 1.1f, ze + side * 0.3f}, {xn, y1 - 1.2f, ze + side * 0.3f}, sn,
                         {x / 4, 0}, {xn / 4, 0.6f});
                con.quad({x, y0, ze}, {x, y0 + 1.1f, ze}, {xn, y1 + 1.1f, ze}, {xn, y1, ze}, -sn, {x / 4, 0}, {xn / 4, 0.3f});
                con.quad({x, y0 + 1.1f, ze}, {x, y0 + 1.1f, ze + side * 0.3f}, {xn, y1 + 1.1f, ze + side * 0.3f}, {xn, y1 + 1.1f, ze}, up);
                if (std::max(y0, y1) > 0.4f) W.addWall({x, ze}, {xn, ze}, std::min(y0, y1) - 0.3f, std::max(y0, y1) + 1.5f);
            }
            if (y0 > 1.3f || y1 > 1.3f)
                con.quad({x, y0 - 1.2f, zc - HW - 0.3f}, {x, y0 - 1.2f, zc + HW + 0.3f}, {xn, y1 - 1.2f, zc + HW + 0.3f}, {xn, y1 - 1.2f, zc - HW - 0.3f},
                         {0, -1, 0});
            // pillars
            if (std::fmod(x - xa, 22.0f) < step * 0.5f && y0 > 3.0f) {
                for (int side = -1; side <= 1; side += 2) con.box({x, (y0 - 1.2f) * 0.5f, zc + side * 4.5f}, {1.5f, y0 - 1.2f, 1.5f});
                con.box({x, y0 - 1.7f, zc}, {1.2f, 1.0f, 2 * HW}, false);
            }
            // LED lamps on the parapet every 30 m
            if (std::fmod(x - xa, 30.0f) < step * 0.5f && x > xa + 10) {
                float side = (lampK++ % 2) ? 1.0f : -1.0f;
                Vec3 base{x, y0 + 1.1f, zc + side * (HW + 0.15f)};
                streetLamp(C, base, {0, 0, -side}, true);
            }
        }
        // close the strip under the deck where cross streets pass
        for (int c = 3; c <= 5; c++)
            for (int s = -1; s <= 1; s += 2) W.addWall({c * P + s * HW, zc - HW}, {c * P + s * HW, zc + HW}, -1.0f, 5.0f);
    }

    // ---------------------------------------------------------------- blocks
    for (int bi = IX0 - 1; bi <= IX1; bi++)
        for (int bj = JZ0 - 1; bj <= JZ1; bj++) cityBlock(C, bi, bj);

    // ---------------------------------------------------------------- distant skyline
    {
        Vec3 c0{3.5f * P, 0, 2.5f * P};
        for (int k = 0; k < 260; k++) {
            float ang = rng.f() * TAU, r = 1250 + rng.f() * 900;
            float cx = c0.x + std::cos(ang) * r, cz = c0.z + std::sin(ang) * r;
            float w = 25 + rng.f() * 40, d = 25 + rng.f() * 40;
            float H = 30 + std::pow(rng.f(), 2.0f) * 220;
            Lot L{cx - w / 2, cz - d / 2, cx + w / 2, cz + d / 2, {false, false, false, false}};
            int style = rng.f() < 0.5f ? 0 : (rng.f() < 0.5f ? 3 : 1);
            float g = 0.7f + rng.f() * 0.3f;
            building(C, L, 0, H, style, {g, g, g}, false, true);
            if (H > 120) {
                MeshData& b = bins[M.beacon];
                b.setColor(1, 1, 1, 1);
                b.box({cx, H + 1.5f, cz}, {1.2f, 1.0f, 1.2f});
            }
        }
    }

    bins.flushInto(out);
}
