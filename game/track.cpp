#include "track.h"

#include <algorithm>
#include <map>

namespace {

// Collects geometry per material so each material ends up as one contiguous
// submesh (one draw call per chunk and material).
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

void collideQuad(CollisionWorld& w, Vec3 a, Vec3 b, Vec3 c, Vec3 d, int surface) {
    w.addTriangle(a, b, c, surface);
    w.addTriangle(a, c, d, surface);
}

Vec3 catmullRom(Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, float t) {
    // Centripetal Catmull-Rom (no cusps or self-intersections inside a segment).
    auto tj = [](float ti, Vec3 a, Vec3 b) { return ti + std::sqrt(std::max(length(b - a), 1e-4f)); };
    float t0 = 0, t1 = tj(t0, p0, p1), t2 = tj(t1, p1, p2), t3 = tj(t2, p2, p3);
    float tt = lerpf(t1, t2, t);
    Vec3 a1 = p0 * ((t1 - tt) / (t1 - t0)) + p1 * ((tt - t0) / (t1 - t0));
    Vec3 a2 = p1 * ((t2 - tt) / (t2 - t1)) + p2 * ((tt - t1) / (t2 - t1));
    Vec3 a3 = p2 * ((t3 - tt) / (t3 - t2)) + p3 * ((tt - t2) / (t3 - t2));
    Vec3 b1 = a1 * ((t2 - tt) / (t2 - t0)) + a2 * ((tt - t0) / (t2 - t0));
    Vec3 b2 = a2 * ((t3 - tt) / (t3 - t1)) + a3 * ((tt - t1) / (t3 - t1));
    return b1 * ((t2 - tt) / (t2 - t1)) + b2 * ((tt - t1) / (t2 - t1));
}

Vec3 srgb(float r, float g, float b) {
    auto f = [](float c) { return std::pow(c, 2.2f); };
    return {f(r), f(g), f(b)};
}

void setCol(MeshData& m, Vec3 c, float ao = 1.0f) { m.setColor(c.x, c.y, c.z, ao); }

}  // namespace

// ------------------------------------------------------------------ spline
void Track::makeSpline() {
    // Control points: x, elevation, z (metres). About 3 km with a long main
    // straight, a fast sweeper, esses, a hairpin and a climbing back section.
    control_ = {
        {0, 0, 0},       {0, 0, 200},     {0, 1.5f, 420},  {20, 3, 560},    {90, 5, 630},    {190, 7, 650},
        {290, 9, 620},   {340, 11, 540},  {330, 12, 450},  {280, 11, 400},  {270, 9, 330},   {320, 7, 270},
        {420, 5, 250},   {500, 3, 200},   {520, 1, 110},   {470, 0, 50},    {390, -1, 60},   {330, -1.5f, 110},
        {250, -1, 140},  {180, 0, 110},   {150, 1.5f, 30}, {160, 3.5f, -60}, {130, 5, -150},  {60, 4, -190},
        {10, 2, -150},   {0, 1, -80},
    };
    int n = (int)control_.size();
    std::vector<Vec3> dense;
    for (int i = 0; i < n; i++) {
        Vec3 p0 = control_[(i - 1 + n) % n], p1 = control_[i], p2 = control_[(i + 1) % n], p3 = control_[(i + 2) % n];
        Vec3 a{p0.x, p0.y, p0.z}, b{p1.x, p1.y, p1.z}, c{p2.x, p2.y, p2.z}, d{p3.x, p3.y, p3.z};
        for (int k = 0; k < 400; k++) dense.push_back(catmullRom(a, b, c, d, k / 400.0f));
    }
    finishSamples(dense);
}

void Track::finishSamples(const std::vector<Vec3>& dense) {
    // Resample at a constant 2 m spacing.
    const float step = 2.0f;
    samples.clear();
    float acc = 0, nextAt = 0;
    for (size_t i = 0; i < dense.size(); i++) {
        Vec3 a = dense[i], b = dense[(i + 1) % dense.size()];
        float seg = length(b - a);
        while (nextAt <= acc + seg && seg > 0) {
            float t = (nextAt - acc) / seg;
            TrackSample s;
            s.pos = lerp(a, b, t);
            s.dist = nextAt;
            samples.push_back(s);
            nextAt += step;
        }
        acc += seg;
    }
    totalLength = acc;
    int N = (int)samples.size();
    std::vector<float> heading(N);
    for (int i = 0; i < N; i++) {
        Vec3 d = samples[(i + 1) % N].pos - samples[(i - 1 + N) % N].pos;
        Vec3 h = normalize(Vec3{d.x, 0, d.z});
        samples[i].dir = normalize(d);
        samples[i].right = Vec3{h.z, 0, -h.x};
        heading[i] = std::atan2(h.x, h.z);
    }
    std::vector<float> curv(N);
    for (int i = 0; i < N; i++) curv[i] = wrapAngle(heading[(i + 2) % N] - heading[(i - 2 + N) % N]) / (4 * step);
    for (int i = 0; i < N; i++) {
        float s = 0;
        for (int k = -6; k <= 6; k++) s += curv[(i + k + N) % N];
        samples[i].curvature = s / 13.0f;
    }
    std::vector<char> corner(N);
    for (int i = 0; i < N; i++) corner[i] = std::fabs(samples[i].curvature) > 1.0f / 110.0f;
    for (int i = 0; i < N; i++) {
        bool c = false;
        for (int k = -10; k <= 10 && !c; k++) c = corner[(i + k + N) % N];
        samples[i].corner = c;
    }

    // Grid over samples for distance queries.
    float mnx = 1e9f, mnz = 1e9f, mxx = -1e9f, mxz = -1e9f;
    for (auto& s : samples) { mnx = std::min(mnx, s.pos.x); mnz = std::min(mnz, s.pos.z); mxx = std::max(mxx, s.pos.x); mxz = std::max(mxz, s.pos.z); }
    gx0_ = mnx - 400; gz0_ = mnz - 400;
    gnx_ = (int)((mxx - gx0_ + 400) / gridCell_) + 1;
    gnz_ = (int)((mxz - gz0_ + 400) / gridCell_) + 1;
    grid_.assign((size_t)gnx_ * gnz_, {});
    for (int i = 0; i < N; i++) {
        int cx = (int)((samples[i].pos.x - gx0_) / gridCell_), cz = (int)((samples[i].pos.z - gz0_) / gridCell_);
        grid_[(size_t)cz * gnx_ + cx].push_back(i);
    }
}

float Track::distanceToTrack(float x, float z, float* trackY) const {
    int cx = (int)std::floor((x - gx0_) / gridCell_), cz = (int)std::floor((z - gz0_) / gridCell_);
    float best = 1e18f;
    int bi = 0;
    for (int r = 0; r <= 3; r++) {
        for (int dz = -r; dz <= r; dz++)
            for (int dx = -r; dx <= r; dx++) {
                if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
                int gx = cx + dx, gz = cz + dz;
                if (gx < 0 || gz < 0 || gx >= gnx_ || gz >= gnz_) continue;
                for (int i : grid_[(size_t)gz * gnx_ + gx]) {
                    float ex = samples[i].pos.x - x, ez = samples[i].pos.z - z;
                    float d2 = ex * ex + ez * ez;
                    if (d2 < best) { best = d2; bi = i; }
                }
            }
        if (best < (r * gridCell_) * (r * gridCell_)) break;
    }
    if (best > 1e17f) {
        for (int i = 0; i < (int)samples.size(); i += 8) {
            float ex = samples[i].pos.x - x, ez = samples[i].pos.z - z;
            float d2 = ex * ex + ez * ez;
            if (d2 < best) { best = d2; bi = i; }
        }
    }
    if (trackY) *trackY = samples[bi].pos.y;
    return std::sqrt(best);
}

float Track::heightAt(float x, float z) const {
    float ty;
    float d = distanceToTrack(x, z, &ty);
    float edge = halfWidth + vergeWidth + 3.0f;
    float hills = (fbm(x * 0.0022f + 3.1f, z * 0.0022f + 7.7f, 5) - 0.45f) * 55.0f;
    float dc = std::sqrt((x - 260) * (x - 260) + (z - 230) * (z - 230));
    float ring = smoothstepf(650, 1600, dc) * (60.0f + fbm(x * 0.004f, z * 0.004f, 4) * 140.0f);
    float far = 4.0f + hills + ring;
    float nearH = ty - 0.12f;
    float t = smoothstepf(edge, edge + 90.0f, d);
    return lerpf(nearH, far, t);
}

int Track::nearestSample(Vec3 p, int hint) const {
    int N = (int)samples.size();
    int best = 0;
    float bd = 1e30f;
    if (hint >= 0) {
        for (int k = -60; k <= 60; k++) {
            int i = (hint + k + N) % N;
            float d = length2(samples[i].pos - p);
            if (d < bd) { bd = d; best = i; }
        }
        if (bd < 40.0f * 40.0f) return best;
    }
    for (int i = 0; i < N; i++) {
        float d = length2(samples[i].pos - p);
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}

TrackSample Track::sampleAt(float dist) const {
    int N = (int)samples.size();
    dist = std::fmod(dist, totalLength);
    if (dist < 0) dist += totalLength;
    int i = std::min(N - 1, (int)(dist / 2.0f));
    return samples[i];
}

// ------------------------------------------------------------------ road
void Track::buildRoad(const TrackMaterials& M, CollisionWorld& W, MeshData& out) {
    Bins bins;
    int N = (int)samples.size();
    const float hw = halfWidth, kerbW = 1.1f, back = vergeWidth + 3.0f;
    Vec3 white = srgb(0.92f, 0.92f, 0.92f), red = srgb(0.78f, 0.08f, 0.06f);
    for (int i = 0; i < N; i++) {
        const TrackSample& a = samples[i];
        const TrackSample& b = samples[(i + 1) % N];
        float va = a.dist / 14.0f, vb = (i + 1 == N ? totalLength : b.dist) / 14.0f;
        Vec3 n = normalize(cross(a.dir, a.right));
        auto P = [](const TrackSample& s, float off, float h) { return s.pos + s.right * off + Vec3{0, h, 0}; };

        // Road surface, 4 strips across.
        MeshData& road = bins[M.road];
        setCol(road, {1, 1, 1});
        for (int k = 0; k < 4; k++) {
            float o0 = -hw + 2 * hw * k / 4, o1 = -hw + 2 * hw * (k + 1) / 4;
            float u0 = (o0 + hw) / (2 * hw), u1 = (o1 + hw) / (2 * hw);
            Vec3 p0 = P(a, o0, 0), p1 = P(b, o0, 0), p2 = P(b, o1, 0), p3 = P(a, o1, 0);
            uint32_t i0 = road.vertex(p0, n, u0, va), i1 = road.vertex(p1, n, u0, vb), i2 = road.vertex(p2, n, u1, vb),
                     i3 = road.vertex(p3, n, u1, va);
            road.tri(i0, i1, i2);
            road.tri(i0, i2, i3);
            collideQuad(W, p0, p1, p2, p3, SURF_ASPHALT);
        }

        for (int side = -1; side <= 1; side += 2) {
            float start = hw;
            if (a.corner) {
                // Kerb: raised profile, red/white stripes.
                MeshData& kerb = bins[M.kerb];
                setCol(kerb, ((i / 2) % 2) ? red : white);
                const float prof[5][2] = {{0, 0}, {0.12f, 0.035f}, {0.8f, 0.045f}, {1.0f, 0.02f}, {kerbW, 0.0f}};
                for (int k = 0; k < 4; k++) {
                    float o0 = side * (hw + prof[k][0]), o1 = side * (hw + prof[k + 1][0]);
                    Vec3 p0 = P(a, o0, prof[k][1]), p1 = P(b, o0, prof[k][1]), p2 = P(b, o1, prof[k + 1][1]), p3 = P(a, o1, prof[k + 1][1]);
                    Vec3 kn = normalize(cross(p1 - p0, p2 - p0));
                    if (kn.y < 0) kn = -kn;
                    kerb.quad(p0, p1, p2, p3, kn);
                    collideQuad(W, p0, p1, p2, p3, SURF_KERB);
                }
                start = hw + kerbW;
            }
            // Run-off: gravel on the outside of corners, grass elsewhere.
            bool outside = a.corner && ((a.curvature > 0) == (side < 0));
            int mat = outside ? M.gravel : M.grass;
            int surf = outside ? SURF_SAND : SURF_GRASS;
            MeshData& g = bins[mat];
            setCol(g, {1, 1, 1});
            float o0 = side * start, o1 = side * (hw + back);
            Vec3 p0 = P(a, o0, -0.005f), p1 = P(b, o0, -0.005f), p2 = P(b, o1, -0.02f), p3 = P(a, o1, -0.02f);
            float u0 = o0 / 4.0f, u1 = o1 / 4.0f;
            uint32_t i0 = g.vertex(p0, n, u0, a.dist / 4), i1 = g.vertex(p1, n, u0, b.dist / 4 + (i + 1 == N ? totalLength / 4 - b.dist / 4 : 0)),
                     i2 = g.vertex(p2, n, u1, b.dist / 4 + (i + 1 == N ? totalLength / 4 - b.dist / 4 : 0)), i3 = g.vertex(p3, n, u1, a.dist / 4);
            if (side > 0) { g.tri(i0, i1, i2); g.tri(i0, i2, i3); }
            else { g.tri(i0, i2, i1); g.tri(i0, i3, i2); }
            collideQuad(W, p0, p1, p2, p3, surf);
        }
    }
    bins.flushInto(out);
}

// ------------------------------------------------------------------ barriers
void Track::buildBarriers(const TrackMaterials& M, CollisionWorld& W, MeshData& out) {
    Bins bins;
    int N = (int)samples.size();
    float off = halfWidth + vergeWidth;
    for (int side = -1; side <= 1; side += 2) {
        for (int i = 0; i < N; i++) {
            const TrackSample& a = samples[i];
            const TrackSample& b = samples[(i + 1) % N];
            Vec3 ia = a.pos + a.right * (side * off), ib = b.pos + b.right * (side * off);
            Vec3 oa = a.pos + a.right * (side * (off + 0.6f)), ob = b.pos + b.right * (side * (off + 0.6f));
            Vec3 inward = a.right * (float)-side;
            bool mainStraight = a.pos.x > -30 && a.pos.x < 30 && a.pos.z > -120 && a.pos.z < 380;
            bool outside = a.corner && ((a.curvature > 0) == (side < 0));
            int type = mainStraight ? 0 : (outside ? 2 : 1);  // 0 concrete, 1 armco, 2 tyre wall
            W.addWall({ia.x, ia.z}, {ib.x, ib.z}, std::min(ia.y, ib.y) - 1.0f, std::max(ia.y, ib.y) + 1.5f);
            Vec3 up{0, 1, 0};
            if (type == 0) {
                MeshData& m = bins[M.concrete];
                setCol(m, {1, 1, 1});
                float h = 1.05f;
                m.quad(ia, ia + up * h, ib + up * h, ib, inward, {a.dist / 3, 0}, {b.dist / 3 + 0.67f, 0.35f});
                m.quad(ia + up * h, oa + up * h, ob + up * h, ib + up * h, up, {0, 0}, {0.2f, 0.67f});
                m.quad(oa, oa + up * h, ob + up * h, ob, -inward, {0, 0}, {0.67f, 0.35f});
                // red/white paint on the inner face every few metres
            } else if (type == 1) {
                MeshData& m = bins[M.armco];
                setCol(m, {1, 1, 1});
                for (int r = 0; r < 2; r++) {
                    float y0 = 0.38f + r * 0.32f, y1 = y0 + 0.26f;
                    Vec3 bulge = inward * 0.06f;
                    m.quad(ia + up * y0, ia + up * ((y0 + y1) * 0.5f) + bulge, ib + up * ((y0 + y1) * 0.5f) + bulge, ib + up * y0,
                           normalize(inward - up * 0.6f));
                    m.quad(ia + up * ((y0 + y1) * 0.5f) + bulge, ia + up * y1, ib + up * y1, ib + up * ((y0 + y1) * 0.5f) + bulge,
                           normalize(inward + up * 0.6f));
                }
                if (i % 2 == 0) {
                    MeshData& p = bins[M.darkMetal];
                    setCol(p, {1, 1, 1});
                    Vec3 c = ia + a.right * (side * 0.12f) + up * 0.5f;
                    p.box(c, {0.12f, 1.0f, 0.12f}, false);
                }
            } else {
                MeshData& m = bins[M.tyreWall];
                float h = 0.95f;
                for (int k = 0; k < 3; k++) {  // stacked rows, alternating white bands
                    Vec3 col = (k == 1 && (i / 2) % 2) ? srgb(0.75f, 0.75f, 0.75f) : srgb(0.12f, 0.12f, 0.12f);
                    setCol(m, col);
                    float y0 = h * k / 3, y1 = h * (k + 1) / 3;
                    m.quad(ia + up * y0, ia + up * y1, ib + up * y1, ib + up * y0, inward);
                }
                setCol(m, srgb(0.12f, 0.12f, 0.12f));
                m.quad(ia + up * h, oa + up * h, ob + up * h, ib + up * h, up);
                m.quad(oa, oa + up * h, ob + up * h, ob, -inward);
            }
        }
    }
    bins.flushInto(out);
}

// ------------------------------------------------------------------ terrain
void Track::buildTerrain(const TrackMaterials& M, CollisionWorld& W, MeshData& out) {
    const float cell = 12.0f;
    const float cx = 260, cz = 230, half = 1900;
    const int n = (int)(2 * half / cell) + 1;
    std::vector<float> h((size_t)n * n);
    for (int z = 0; z < n; z++)
        for (int x = 0; x < n; x++) h[(size_t)z * n + x] = heightAt(cx - half + x * cell, cz - half + z * cell);
    MeshData m;
    m.material(M.terrain);
    auto H = [&](int x, int z) { return h[(size_t)std::clamp(z, 0, n - 1) * n + std::clamp(x, 0, n - 1)]; };
    for (int z = 0; z < n; z++)
        for (int x = 0; x < n; x++) {
            float wx = cx - half + x * cell, wz = cz - half + z * cell;
            Vec3 nrm = normalize(Vec3{H(x - 1, z) - H(x + 1, z), 2 * cell, H(x, z - 1) - H(x, z + 1)});
            float tint = fbm(wx * 0.01f, wz * 0.01f, 3);
            float dry = fbm(wx * 0.003f + 40, wz * 0.003f, 3);
            Vec3 c = lerp(srgb(0.60f, 0.70f, 0.52f), srgb(0.82f, 0.78f, 0.60f), smoothstepf(0.45f, 0.75f, dry));
            c = c * (0.8f + tint * 0.4f);
            float slope = 1.0f - nrm.y;
            c = lerp(c, srgb(0.62f, 0.55f, 0.45f), smoothstepf(0.25f, 0.5f, slope));
            m.vertex({wx, H(x, z), wz}, nrm, wx / 7.0f, wz / 7.0f, Vec4{c.x, c.y, c.z, 1});
        }
    for (int z = 0; z + 1 < n; z++)
        for (int x = 0; x + 1 < n; x++) {
            uint32_t a = z * n + x, b = (z + 1) * n + x, c = (z + 1) * n + x + 1, d = z * n + x + 1;
            m.tri(a, b, c);
            m.tri(a, c, d);
            auto V = [&](uint32_t i) { return Vec3{m.v[i].p[0], m.v[i].p[1], m.v[i].p[2]}; };
            // Only terrain beyond the run-off can be driven on; skip far cells.
            float wx = m.v[a].p[0], wz = m.v[a].p[2];
            if (distanceToTrack(wx, wz) < 160.0f) collideQuad(W, V(a), V(b), V(c), V(d), SURF_GRASS);
        }
    m.finish();
    out.append(m, identity());
}

// ------------------------------------------------------------------ forest
namespace {
void conifer(MeshData& trunk, MeshData& leaves, Vec3 p, float h, Rng& rng) {
    trunk.box(p + Vec3{0, h * 0.2f, 0}, {0.35f, h * 0.4f, 0.35f}, false);
    float g = rng.range(0.75f, 1.1f);
    Vec3 col = srgb(0.16f * g, 0.30f * g, 0.14f * g);
    leaves.setColor(col.x, col.y, col.z, 1);
    const int S = 7;
    float rot = rng.f() * TAU;
    for (int layer = 0; layer < 3; layer++) {
        float yb = h * (0.18f + layer * 0.25f), top = yb + h * (0.5f - layer * 0.08f);
        float r = h * (0.24f - layer * 0.055f);
        Vec3 apex = p + Vec3{0, top, 0};
        for (int k = 0; k < S; k++) {
            float a0 = rot + TAU * k / S, a1 = rot + TAU * (k + 1) / S, am = (a0 + a1) * 0.5f;
            Vec3 b0 = p + Vec3{std::cos(a0) * r, yb, std::sin(a0) * r}, b1 = p + Vec3{std::cos(a1) * r, yb, std::sin(a1) * r};
            Vec3 nA = normalize(Vec3{std::cos(a0), 0.6f, std::sin(a0)}), nB = normalize(Vec3{std::cos(a1), 0.6f, std::sin(a1)});
            Vec3 nT = normalize(Vec3{std::cos(am), 0.9f, std::sin(am)});
            uint32_t i0 = leaves.vertex(b0, nA, 0, 0), i1 = leaves.vertex(apex, nT, 0.5f, 1), i2 = leaves.vertex(b1, nB, 1, 0);
            if (dot(cross(apex - b0, b1 - b0), nT) >= 0) leaves.tri(i0, i1, i2);
            else leaves.tri(i0, i2, i1);
            // underside
            Vec3 c = p + Vec3{0, yb, 0};
            uint32_t j0 = leaves.vertex(b0, {0, -1, 0}, 0, 0), j1 = leaves.vertex(c, {0, -1, 0}, 0, 0), j2 = leaves.vertex(b1, {0, -1, 0}, 0, 0);
            if (dot(cross(c - b0, b1 - b0), Vec3{0, -1, 0}) >= 0) leaves.tri(j0, j1, j2);
            else leaves.tri(j0, j2, j1);
        }
    }
}

void blob(MeshData& m, Vec3 c, Vec3 r, Rng& rng) {
    // Jittered octahedron subdivided once: a cheap leafy clump.
    Vec3 v[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    int f[8][3] = {{0, 2, 4}, {4, 2, 1}, {1, 2, 5}, {5, 2, 0}, {0, 4, 3}, {4, 1, 3}, {1, 5, 3}, {5, 0, 3}};
    float jit[6];
    for (float& j : jit) j = rng.range(0.85f, 1.15f);
    for (auto& t : f) {
        Vec3 a = v[t[0]] * jit[t[0]], b = v[t[1]] * jit[t[1]], cc = v[t[2]] * jit[t[2]];
        Vec3 ab = normalize(a + b), bc = normalize(b + cc), ca = normalize(cc + a);
        Vec3 tris[4][3] = {{a, ab, ca}, {ab, b, bc}, {ca, bc, cc}, {ab, bc, ca}};
        for (auto& q : tris) {
            Vec3 P[3], Nn[3];
            for (int k = 0; k < 3; k++) {
                Vec3 u = q[k];
                P[k] = c + Vec3{u.x * r.x, u.y * r.y, u.z * r.z};
                Nn[k] = normalize(u + Vec3{0, 0.3f, 0});
            }
            uint32_t i0 = m.vertex(P[0], Nn[0], 0, 0), i1 = m.vertex(P[1], Nn[1], 0, 0), i2 = m.vertex(P[2], Nn[2], 0, 0);
            Vec3 mid = (P[0] + P[1] + P[2]) / 3.0f - c;
            if (dot(cross(P[1] - P[0], P[2] - P[0]), mid) >= 0) m.tri(i0, i1, i2);
            else m.tri(i0, i2, i1);
        }
    }
}

void broadleaf(MeshData& trunk, MeshData& leaves, Vec3 p, float h, Rng& rng) {
    trunk.box(p + Vec3{0, h * 0.3f, 0}, {0.4f, h * 0.6f, 0.4f}, false);
    float g = rng.range(0.8f, 1.15f);
    Vec3 col = rng.f() < 0.15f ? srgb(0.38f * g, 0.42f * g, 0.16f * g) : srgb(0.22f * g, 0.36f * g, 0.14f * g);
    leaves.setColor(col.x, col.y, col.z, 1);
    int clumps = 2 + (int)(rng.f() * 2);
    for (int k = 0; k < clumps; k++) {
        Vec3 o{rng.range(-1, 1) * h * 0.15f, h * rng.range(0.55f, 0.8f), rng.range(-1, 1) * h * 0.15f};
        float r = h * rng.range(0.2f, 0.3f);
        blob(leaves, p + o, {r, r * 0.8f, r}, rng);
    }
}
}  // namespace

void Track::buildForest(const TrackMaterials& M, MeshData& out) {
    Bins bins;
    Rng rng(4242);
    MeshData& trunk = bins[M.trunk];
    trunk.setColor(1, 1, 1, 1);
    int placed = 0;
    for (int attempt = 0; attempt < 60000 && placed < treeCount; attempt++) {
        float x = rng.range(-1100, 1600), z = rng.range(-1000, 1450);
        float d = distanceToTrack(x, z);
        if (d < halfWidth + vergeWidth + 7) continue;
        if (x > -110 && x < 70 && z > -140 && z < 260) continue;  // paddock and grandstand
        float mask = fbm(x * 0.006f, z * 0.006f, 4);
        float need = d < 60 ? 0.42f : 0.5f;
        if (mask < need) continue;
        float y = heightAt(x, z);
        float h = rng.range(9, 19);
        MeshData& leaves = bins[M.foliage];
        if (rng.f() < 0.55f) conifer(bins[M.trunk], leaves, {x, y - 0.3f, z}, h, rng);
        else broadleaf(bins[M.trunk], leaves, {x, y - 0.3f, z}, h * 0.8f, rng);
        placed++;
    }
    bins.flushInto(out);
}

// ------------------------------------------------------------------ power lines
void Track::buildPowerLines(const TrackMaterials& M, MeshData& out) {
    Bins bins;
    struct Line { Vec3 a, b; };
    Line lines[2] = {{{-900, 0, -380}, {1500, 0, 820}}, {{-700, 0, 980}, {1400, 0, -300}}};
    for (const Line& L : lines) {
        Vec3 dir = normalize(L.b - L.a);
        Vec3 side = Vec3{dir.z, 0, -dir.x};
        float len = length(L.b - L.a);
        std::vector<Vec3> towers;
        for (float s = 0; s <= len; s += 230.0f) {
            Vec3 p = L.a + dir * s;
            if (distanceToTrack(p.x, p.z) < 40.0f) continue;
            p.y = heightAt(p.x, p.z);
            towers.push_back(p);
        }
        MeshData& steel = bins[M.steel];
        steel.setColor(1, 1, 1, 1);
        const float H = 40.0f;
        const float armY[3] = {26.0f, 31.5f, 37.0f};
        const float armW[3] = {9.0f, 11.0f, 8.0f};
        for (Vec3 p : towers) {
            // Lattice tower: four tapering legs with braces.
            for (int lx = -1; lx <= 1; lx += 2)
                for (int lz = -1; lz <= 1; lz += 2) {
                    Vec3 base = p + side * (lx * 4.0f) + dir * (lz * 4.0f);
                    Vec3 top = p + side * (lx * 0.9f) + dir * (lz * 0.9f) + Vec3{0, H, 0};
                    Vec3 mid = (base + top) * 0.5f;
                    Vec3 axis = normalize(top - base);
                    Vec3 xa = normalize(cross(axis, dir));
                    Vec3 za = cross(xa, axis);
                    steel.boxTransformed(fromBasis(xa, axis, za, mid), {0.35f, length(top - base), 0.35f}, false);
                }
            for (int k = 1; k < 8; k++) {
                float y = H * k / 8.0f, w = lerpf(4.0f, 0.9f, k / 8.0f);
                steel.boxTransformed(fromBasis(side, {0, 1, 0}, dir, p + Vec3{0, y, 0} + dir * w), {w * 2, 0.2f, 0.2f}, false);
                steel.boxTransformed(fromBasis(side, {0, 1, 0}, dir, p + Vec3{0, y, 0} - dir * w), {w * 2, 0.2f, 0.2f}, false);
                steel.boxTransformed(fromBasis(side, {0, 1, 0}, dir, p + Vec3{0, y, 0} + side * w), {0.2f, 0.2f, w * 2}, false);
                steel.boxTransformed(fromBasis(side, {0, 1, 0}, dir, p + Vec3{0, y, 0} - side * w), {0.2f, 0.2f, w * 2}, false);
            }
            for (int a = 0; a < 3; a++)
                steel.boxTransformed(fromBasis(side, {0, 1, 0}, dir, p + Vec3{0, armY[a], 0}), {armW[a] * 2, 0.6f, 0.8f}, false);
        }
        // Wires sag between towers.
        MeshData& wire = bins[M.wire];
        wire.setColor(1, 1, 1, 1);
        for (size_t t = 0; t + 1 < towers.size(); t++) {
            for (int a = 0; a < 3; a++)
                for (int sgn = -1; sgn <= 1; sgn += 2) {
                    Vec3 p0 = towers[t] + side * (sgn * armW[a] * 0.95f) + Vec3{0, armY[a] - 1.5f, 0};
                    Vec3 p1 = towers[t + 1] + side * (sgn * armW[a] * 0.95f) + Vec3{0, armY[a] - 1.5f, 0};
                    const int S = 16;
                    float sag = length(p1 - p0) * 0.035f;
                    for (int k = 0; k < S; k++) {
                        float t0 = (float)k / S, t1 = (float)(k + 1) / S;
                        Vec3 a0 = lerp(p0, p1, t0) - Vec3{0, sag * 4 * t0 * (1 - t0), 0};
                        Vec3 a1 = lerp(p0, p1, t1) - Vec3{0, sag * 4 * t1 * (1 - t1), 0};
                        float r = 0.07f;
                        wire.quad(a0 - side * r, a0 + side * r, a1 + side * r, a1 - side * r, {0, -1, 0});
                        wire.quad(a0 - Vec3{0, r, 0}, a0 + Vec3{0, r, 0}, a1 + Vec3{0, r, 0}, a1 - Vec3{0, r, 0}, side);
                    }
                }
        }
    }
    bins.flushInto(out);
}

// ------------------------------------------------------------------ facilities
void Track::buildFacilities(const TrackMaterials& M, CollisionWorld& W, MeshData& out) {
    (void)W;
    Bins bins;
    Rng rng(99);
    Vec3 up{0, 1, 0};
    float edge = halfWidth + vergeWidth;  // barrier line

    // Grandstand on the left of the main straight.
    {
        MeshData& c = bins[M.concrete];
        c.setColor(1, 1, 1, 1);
        float x0 = -(edge + 3), z0 = 40, z1 = 200;
        for (int s = 0; s < 12; s++) {
            float y = 0.7f + s * 0.65f, xa = x0 - s * 1.6f;
            c.box({xa - 0.8f, y * 0.5f, (z0 + z1) * 0.5f}, {1.6f, y, z1 - z0});
            MeshData& seats = bins[M.seats];
            for (float z = z0 + 0.5f; z < z1 - 0.5f; z += 0.55f) {
                Vec3 col = rng.f() < 0.75f ? srgb(0.12f, 0.28f, 0.62f) : srgb(0.85f, 0.85f, 0.85f);
                seats.setColor(col.x, col.y, col.z, 1);
                seats.box({xa - 0.9f, y + 0.22f, z}, {0.45f, 0.44f, 0.45f}, false);
            }
        }
        float back = x0 - 12 * 1.6f - 0.5f;
        c.box({back, 7.5f, (z0 + z1) * 0.5f}, {0.6f, 15.0f, z1 - z0});
        MeshData& st = bins[M.steel];
        st.setColor(1, 1, 1, 1);
        for (float z = z0; z <= z1; z += 20) {
            st.box({x0 + 0.5f, 7.5f, z}, {0.3f, 15.0f, 0.3f}, false);
        }
        MeshData& roof = bins[M.paint];
        roof.setColor(1, 1, 1, 1);
        roof.box({(x0 + back) * 0.5f + 1.5f, 15.2f, (z0 + z1) * 0.5f}, {x0 - back + 4.0f, 0.4f, z1 - z0 + 2.0f});
    }

    // Pit lane and pit building on the right of the main straight.
    {
        MeshData& lane = bins[M.asphalt];
        lane.setColor(1, 1, 1, 1);
        float xa = edge + 0.6f, xb = edge + 9.0f;
        lane.quad({xa, 0.01f, -100}, {xa, 0.01f, 260}, {xb, 0.01f, 260}, {xb, 0.01f, -100}, up, {0, 0}, {2, 90});
        MeshData& b = bins[M.building];
        b.setColor(1, 1, 1, 1);
        float bx0 = xb, bx1 = xb + 16, bz0 = -80, bz1 = 220;
        b.box({(bx0 + bx1) * 0.5f, 4.0f, (bz0 + bz1) * 0.5f}, {bx1 - bx0, 8.0f, bz1 - bz0});
        b.box({(bx0 + bx1) * 0.5f + 2, 8.5f, (bz0 + bz1) * 0.5f}, {bx1 - bx0 - 4, 1.0f, bz1 - bz0 - 4});
        MeshData& g = bins[M.glass];
        g.setColor(1, 1, 1, 1);
        g.quad({bx0 - 0.02f, 5.0f, bz0 + 2}, {bx0 - 0.02f, 7.3f, bz0 + 2}, {bx0 - 0.02f, 7.3f, bz1 - 2}, {bx0 - 0.02f, 5.0f, bz1 - 2},
               {-1, 0, 0});
        MeshData& doors = bins[M.darkMetal];
        doors.setColor(1, 1, 1, 1);
        for (float z = bz0 + 6; z < bz1 - 6; z += 12)
            doors.quad({bx0 - 0.02f, 0, z}, {bx0 - 0.02f, 3.6f, z}, {bx0 - 0.02f, 3.6f, z + 8}, {bx0 - 0.02f, 0, z + 8}, {-1, 0, 0});
    }

    // Start gantry with start lights.
    {
        MeshData& p = bins[M.paint];
        p.setColor(1, 1, 1, 1);
        float gx = halfWidth + 2.5f;
        p.box({-gx, 3.6f, 0}, {0.8f, 7.2f, 0.8f});
        p.box({gx, 3.6f, 0}, {0.8f, 7.2f, 0.8f});
        p.box({0, 7.0f, 0}, {2 * gx + 0.8f, 1.2f, 0.9f});
        MeshData& l = bins[M.lampHead];
        for (int k = -2; k <= 2; k++) l.box({k * 0.9f, 6.6f, -0.46f}, {0.4f, 0.4f, 0.05f}, false);
    }

    // Arch footbridge over the straight.
    {
        MeshData& p = bins[M.paint];
        float zc = 320, R = halfWidth + 6.0f, thick = 2.2f;
        const int S = 24;
        for (int k = 0; k < S; k++) {
            float a0 = PI * k / S, a1 = PI * (k + 1) / S;
            Vec3 o0{-std::cos(a0) * R, std::sin(a0) * R * 0.7f, zc}, o1{-std::cos(a1) * R, std::sin(a1) * R * 0.7f, zc};
            Vec3 i0{-std::cos(a0) * (R - thick), std::sin(a0) * (R - thick) * 0.7f, zc}, i1{-std::cos(a1) * (R - thick), std::sin(a1) * (R - thick) * 0.7f, zc};
            Vec3 dz{0, 0, 1.8f};
            Vec3 band = (k % 2) ? srgb(0.10f, 0.14f, 0.32f) : srgb(0.10f, 0.14f, 0.32f);
            p.setColor(band.x, band.y, band.z, 1);
            p.quadFlat(o0 - dz, o1 - dz, i1 - dz, i0 - dz);
            p.quadFlat(i0 + dz, i1 + dz, o1 + dz, o0 + dz);
            p.quadFlat(o0 + dz, o1 + dz, o1 - dz, o0 - dz);
            p.quadFlat(i0 - dz, i1 - dz, i1 + dz, i0 + dz);
            Vec3 yel = srgb(0.95f, 0.75f, 0.1f);
            p.setColor(yel.x, yel.y, yel.z, 1);
            Vec3 m0 = lerp(i0, o0, 0.35f), m1 = lerp(i1, o1, 0.35f), n0 = lerp(i0, o0, 0.65f), n1 = lerp(i1, o1, 0.65f);
            p.quadFlat(m0 - dz * 1.01f, m1 - dz * 1.01f, n1 - dz * 1.01f, n0 - dz * 1.01f);
            p.quadFlat(n0 + dz * 1.01f, n1 + dz * 1.01f, m1 + dz * 1.01f, m0 + dz * 1.01f);
        }
    }

    // Lamps every 50 m (both sides on the main straight), behind the barrier.
    {
        int N = (int)samples.size();
        MeshData& pole = bins[M.steel];
        MeshData& head = bins[M.lampHead];
        for (int i = 0; i < N; i += 25) {
            const TrackSample& s = samples[i];
            bool straight = s.pos.x > -30 && s.pos.x < 30 && s.pos.z > -120 && s.pos.z < 380;
            for (int side = -1; side <= 1; side += 2) {
                if (!straight && side == ((i / 25) % 2 ? 1 : -1)) continue;
                Vec3 base = s.pos + s.right * (side * (edge + 1.2f));
                pole.box(base + Vec3{0, 4.5f, 0}, {0.22f, 9.0f, 0.22f}, false);
                Vec3 armEnd = base + s.right * (-side * 2.6f) + Vec3{0, 9.0f, 0};
                pole.box((base + Vec3{0, 9.0f, 0} + armEnd) * 0.5f, {std::fabs(s.right.x) * 2.6f + 0.15f, 0.15f, std::fabs(s.right.z) * 2.6f + 0.15f}, false);
                head.box(armEnd - Vec3{0, 0.12f, 0}, {0.7f, 0.15f, 0.7f}, false);
                lamps.push_back({armEnd - Vec3{0, 0.3f, 0}, normalize(Vec3{0, -1, 0} + s.right * (-side * 0.35f))});
            }
        }
    }
    bins.flushInto(out);
}

// ------------------------------------------------------------------ build
const char* trackName(int kind) { return kind == TRACK_CITY ? "Ночной город" : "Загородная трасса"; }

void Track::build(const TrackMaterials& mats, CollisionWorld& world) {
    world.clear();
    lamps.clear();
    MeshData all;
    if (kind == TRACK_CITY) {
        halfWidth = 8.0f;
        vergeWidth = 4.5f;
        buildCity(mats, world, all);
        all.finish();
        world.build(8.0f);
        chunks = splitGrid(all, 160.0f);
        return;
    }
    halfWidth = 6.0f;
    vergeWidth = 8.5f;
    makeSpline();
    buildRoad(mats, world, all);
    buildBarriers(mats, world, all);
    buildTerrain(mats, world, all);
    buildForest(mats, all);
    buildPowerLines(mats, all);
    buildFacilities(mats, world, all);
    all.finish();
    world.build(8.0f);
    chunks = splitGrid(all, 160.0f);
}
