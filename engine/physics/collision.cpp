#include "collision.h"

#include <algorithm>

namespace {
const SurfaceInfo kSurfaces[SURF_COUNT] = {
    {1.00f, 0.012f, 0.000f},  // asphalt
    {0.95f, 0.015f, 0.006f},  // kerb
    {0.62f, 0.060f, 0.012f},  // grass
    {0.50f, 0.180f, 0.010f},  // sand / gravel
    {0.92f, 0.012f, 0.000f},  // concrete
};
const char* kNames[SURF_COUNT] = {"асфальт", "поребрик", "трава", "гравий", "бетон"};
}  // namespace

const SurfaceInfo& surfaceInfo(int s) { return kSurfaces[(s >= 0 && s < SURF_COUNT) ? s : 0]; }
const char* surfaceName(int s) { return kNames[(s >= 0 && s < SURF_COUNT) ? s : 0]; }

void CollisionWorld::clear() {
    tris_.clear();
    walls_.clear();
    triStart_.clear();
    triList_.clear();
    wallStart_.clear();
    wallList_.clear();
}

void CollisionWorld::addTriangle(Vec3 a, Vec3 b, Vec3 c, int surface) {
    Tri t;
    t.a = a;
    t.e1 = b - a;
    t.e2 = c - a;
    t.n = normalize(cross(t.e1, t.e2));
    if (t.n.y < 0) t.n = -t.n;  // ground triangles face up
    t.surface = (uint8_t)surface;
    if (length2(cross(t.e1, t.e2)) < 1e-10f) return;
    tris_.push_back(t);
}

void CollisionWorld::addWall(Vec2 a, Vec2 b, float y0, float y1) {
    if ((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) < 1e-6f) return;
    walls_.push_back({a.x, a.y, b.x, b.y, y0, y1});
}

void CollisionWorld::cellRange(float x0, float z0, float x1, float z1, int& cx0, int& cz0, int& cx1, int& cz1) const {
    cx0 = std::max(0, (int)std::floor((x0 - ox_) / cell_));
    cz0 = std::max(0, (int)std::floor((z0 - oz_) / cell_));
    cx1 = std::min(nx_ - 1, (int)std::floor((x1 - ox_) / cell_));
    cz1 = std::min(nz_ - 1, (int)std::floor((z1 - oz_) / cell_));
}

void CollisionWorld::build(float cellSize) {
    cell_ = cellSize;
    float mnx = 1e30f, mnz = 1e30f, mxx = -1e30f, mxz = -1e30f;
    for (const Tri& t : tris_) {
        Vec3 p[3] = {t.a, t.a + t.e1, t.a + t.e2};
        for (Vec3 q : p) { mnx = std::min(mnx, q.x); mnz = std::min(mnz, q.z); mxx = std::max(mxx, q.x); mxz = std::max(mxz, q.z); }
    }
    for (const Wall& w : walls_) {
        mnx = std::min(mnx, std::min(w.ax, w.bx)); mxx = std::max(mxx, std::max(w.ax, w.bx));
        mnz = std::min(mnz, std::min(w.az, w.bz)); mxz = std::max(mxz, std::max(w.az, w.bz));
    }
    if (mnx > mxx) { mnx = mnz = 0; mxx = mxz = 1; }
    ox_ = mnx - cell_;
    oz_ = mnz - cell_;
    nx_ = (int)((mxx - ox_) / cell_) + 2;
    nz_ = (int)((mxz - oz_) / cell_) + 2;
    size_t cells = (size_t)nx_ * nz_;

    auto fill = [&](size_t count, auto boundsOf, std::vector<uint32_t>& start, std::vector<uint32_t>& list) {
        std::vector<uint32_t> counts(cells + 1, 0);
        for (size_t i = 0; i < count; i++) {
            float b[4];
            boundsOf(i, b);
            int a0, b0, a1, b1;
            cellRange(b[0], b[1], b[2], b[3], a0, b0, a1, b1);
            for (int z = b0; z <= b1; z++)
                for (int x = a0; x <= a1; x++) counts[(size_t)z * nx_ + x]++;
        }
        start.assign(cells + 1, 0);
        for (size_t c = 0; c < cells; c++) start[c + 1] = start[c] + counts[c];
        list.assign(start[cells], 0);
        std::vector<uint32_t> cursor(start.begin(), start.end() - 1);
        for (size_t i = 0; i < count; i++) {
            float b[4];
            boundsOf(i, b);
            int a0, b0, a1, b1;
            cellRange(b[0], b[1], b[2], b[3], a0, b0, a1, b1);
            for (int z = b0; z <= b1; z++)
                for (int x = a0; x <= a1; x++) list[cursor[(size_t)z * nx_ + x]++] = (uint32_t)i;
        }
    };
    fill(tris_.size(), [&](size_t i, float* b) {
        const Tri& t = tris_[i];
        Vec3 p1 = t.a + t.e1, p2 = t.a + t.e2;
        b[0] = std::min(t.a.x, std::min(p1.x, p2.x)); b[1] = std::min(t.a.z, std::min(p1.z, p2.z));
        b[2] = std::max(t.a.x, std::max(p1.x, p2.x)); b[3] = std::max(t.a.z, std::max(p1.z, p2.z));
    }, triStart_, triList_);
    fill(walls_.size(), [&](size_t i, float* b) {
        const Wall& w = walls_[i];
        b[0] = std::min(w.ax, w.bx) - 1; b[1] = std::min(w.az, w.bz) - 1;
        b[2] = std::max(w.ax, w.bx) + 1; b[3] = std::max(w.az, w.bz) + 1;
    }, wallStart_, wallList_);
    stamp_.assign(std::max(tris_.size(), walls_.size()), 0);
    query_ = 0;
}

bool CollisionWorld::raycast(Vec3 o, Vec3 d, float maxDist, RayHit& hit) const {
    if (triStart_.empty()) return false;
    if (++query_ == 0) { std::fill(stamp_.begin(), stamp_.end(), 0); query_ = 1; }
    Vec3 e = o + d * maxDist;
    int x0, z0, x1, z1;
    cellRange(std::min(o.x, e.x), std::min(o.z, e.z), std::max(o.x, e.x), std::max(o.z, e.z), x0, z0, x1, z1);
    float best = maxDist;
    bool found = false;
    for (int cz = z0; cz <= z1; cz++)
        for (int cx = x0; cx <= x1; cx++) {
            size_t c = (size_t)cz * nx_ + cx;
            for (uint32_t k = triStart_[c]; k < triStart_[c + 1]; k++) {
                uint32_t ti = triList_[k];
                if (stamp_[ti] == query_) continue;
                stamp_[ti] = query_;
                const Tri& t = tris_[ti];
                // Moller-Trumbore
                Vec3 p = cross(d, t.e2);
                float det = dot(t.e1, p);
                if (std::fabs(det) < 1e-9f) continue;
                float inv = 1.0f / det;
                Vec3 s = o - t.a;
                float u = dot(s, p) * inv;
                if (u < 0 || u > 1) continue;
                Vec3 q = cross(s, t.e1);
                float v = dot(d, q) * inv;
                if (v < 0 || u + v > 1) continue;
                float tt = dot(t.e2, q) * inv;
                if (tt < 0 || tt >= best) continue;
                best = tt;
                found = true;
                hit.t = tt;
                hit.normal = t.n;
                hit.surface = t.surface;
            }
        }
    if (found) hit.pos = o + d * hit.t;
    return found;
}

int CollisionWorld::sphereVsWalls(Vec3 c, float r, WallContact* out, int maxOut) const {
    if (wallStart_.empty() || maxOut <= 0) return 0;
    if (++query_ == 0) { std::fill(stamp_.begin(), stamp_.end(), 0); query_ = 1; }
    int x0, z0, x1, z1;
    cellRange(c.x - r, c.z - r, c.x + r, c.z + r, x0, z0, x1, z1);
    int n = 0;
    for (int cz = z0; cz <= z1; cz++)
        for (int cx = x0; cx <= x1; cx++) {
            size_t cell = (size_t)cz * nx_ + cx;
            for (uint32_t k = wallStart_[cell]; k < wallStart_[cell + 1]; k++) {
                uint32_t wi = wallList_[k];
                if (stamp_[wi] == query_) continue;
                stamp_[wi] = query_;
                const Wall& w = walls_[wi];
                if (c.y + r < w.yBottom || c.y - r > w.yTop) continue;
                float dx = w.bx - w.ax, dz = w.bz - w.az;
                float len2 = dx * dx + dz * dz;
                float t = clampf(((c.x - w.ax) * dx + (c.z - w.az) * dz) / len2, 0, 1);
                float px = w.ax + dx * t, pz = w.az + dz * t;
                float ex = c.x - px, ez = c.z - pz;
                float d2 = ex * ex + ez * ez;
                if (d2 >= r * r) continue;
                float d = std::sqrt(d2);
                Vec3 nrm = d > 1e-5f ? Vec3{ex / d, 0, ez / d} : normalize(Vec3{-dz, 0, dx});
                out[n].normal = nrm;
                out[n].depth = r - d;
                out[n].point = Vec3{px, c.y, pz};
                if (++n >= maxOut) return n;
            }
        }
    return n;
}
