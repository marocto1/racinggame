#include "mesh.h"

void MeshData::material(int m) {
    finish();
    if (!sub.empty() && sub.back().material == m && sub.back().start + sub.back().count == i.size()) return;
    if (!sub.empty() && sub.back().count == 0) {
        sub.back().material = m;
        sub.back().start = (uint32_t)i.size();
        return;
    }
    SubMesh s;
    s.start = (uint32_t)i.size();
    s.material = m;
    sub.push_back(s);
}

void MeshData::finish() {
    if (sub.empty()) {
        if (!i.empty()) sub.push_back({0, (uint32_t)i.size(), 0});
        return;
    }
    sub.back().count = (uint32_t)i.size() - sub.back().start;
}

uint32_t MeshData::vertex(Vec3 p, Vec3 n, float u, float vv) { return vertex(p, n, u, vv, color); }

uint32_t MeshData::vertex(Vec3 p, Vec3 n, float u, float vv, Vec4 c) {
    Vertex x;
    x.p[0] = p.x; x.p[1] = p.y; x.p[2] = p.z;
    x.n[0] = n.x; x.n[1] = n.y; x.n[2] = n.z;
    x.uv[0] = u; x.uv[1] = vv;
    x.c[0] = c.x; x.c[1] = c.y; x.c[2] = c.z; x.c[3] = c.w;
    v.push_back(x);
    return (uint32_t)v.size() - 1;
}

void MeshData::tri(uint32_t a, uint32_t b, uint32_t c) {
    if (sub.empty()) material(0);
    i.push_back(a); i.push_back(b); i.push_back(c);
}

void MeshData::quad(Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, Vec3 n, Vec2 uv0, Vec2 uv1) {
    uint32_t a = vertex(p0, n, uv0.x, uv0.y);
    uint32_t b = vertex(p1, n, uv0.x, uv1.y);
    uint32_t c = vertex(p2, n, uv1.x, uv1.y);
    uint32_t d = vertex(p3, n, uv1.x, uv0.y);
    // Front faces are clockwise as seen by the viewer. In this left-handed
    // frame cross(b-a, c-a) points toward the viewer for clockwise order.
    if (dot(cross(p1 - p0, p2 - p0), n) >= 0) { tri(a, b, c); tri(a, c, d); }
    else { tri(a, c, b); tri(a, d, c); }
}

void MeshData::quadFlat(Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, Vec2 uv0, Vec2 uv1) {
    Vec3 n = normalize(cross(p1 - p0, p2 - p0));
    quad(p0, p1, p2, p3, n, uv0, uv1);
}

void MeshData::triFlat(Vec3 a, Vec3 b, Vec3 c) {
    Vec3 n = normalize(cross(b - a, c - a));
    uint32_t ia = vertex(a, n, 0, 0), ib = vertex(b, n, 0.5f, 1), ic = vertex(c, n, 1, 0);
    tri(ia, ib, ic);
}

void MeshData::box(Vec3 c, Vec3 s, bool bottom) { boxTransformed(translation(c), s, bottom); }

void MeshData::boxTransformed(const Mat4& m, Vec3 s, bool bottom) {
    float x = s.x / 2, y = s.y / 2, z = s.z / 2;
    auto P = [&](float a, float b, float c) { return transformPoint(m, {a, b, c}); };
    auto N = [&](float a, float b, float c) { return normalize(transformDir(m, {a, b, c})); };
    quad(P(x, -y, -z), P(x, y, -z), P(x, y, z), P(x, -y, z), N(1, 0, 0), {0, 0}, {s.z, s.y});
    quad(P(-x, -y, z), P(-x, y, z), P(-x, y, -z), P(-x, -y, -z), N(-1, 0, 0), {0, 0}, {s.z, s.y});
    quad(P(-x, y, -z), P(-x, y, z), P(x, y, z), P(x, y, -z), N(0, 1, 0), {0, 0}, {s.x, s.z});
    quad(P(x, -y, z), P(x, y, z), P(-x, y, z), P(-x, -y, z), N(0, 0, 1), {0, 0}, {s.x, s.y});
    quad(P(-x, -y, -z), P(-x, y, -z), P(x, y, -z), P(x, -y, -z), N(0, 0, -1), {0, 0}, {s.x, s.y});
    if (bottom) quad(P(-x, -y, z), P(-x, -y, -z), P(x, -y, -z), P(x, -y, z), N(0, -1, 0), {0, 0}, {s.x, s.z});
}

void MeshData::cylinderX(float r, float w, int seg, bool caps) {
    float hx = w / 2;
    for (int k = 0; k < seg; k++) {
        float a0 = TAU * k / seg, a1 = TAU * (k + 1) / seg;
        Vec3 n0{0, std::cos(a0), std::sin(a0)}, n1{0, std::cos(a1), std::sin(a1)};
        uint32_t a = vertex({-hx, n0.y * r, n0.z * r}, n0, 0, (float)k / seg);
        uint32_t b = vertex({hx, n0.y * r, n0.z * r}, n0, 1, (float)k / seg);
        uint32_t c = vertex({hx, n1.y * r, n1.z * r}, n1, 1, (float)(k + 1) / seg);
        uint32_t d = vertex({-hx, n1.y * r, n1.z * r}, n1, 0, (float)(k + 1) / seg);
        Vec3 mid = (n0 + n1) * 0.5f;
        if (dot(cross(Vec3{hx, n0.y * r, n0.z * r} - Vec3{-hx, n0.y * r, n0.z * r},
                      Vec3{hx, n1.y * r, n1.z * r} - Vec3{-hx, n0.y * r, n0.z * r}), mid) >= 0) {
            tri(a, b, c); tri(a, c, d);
        } else {
            tri(a, c, b); tri(a, d, c);
        }
        if (caps) {
            for (int side = -1; side <= 1; side += 2) {
                Vec3 n{(float)side, 0, 0};
                Vec3 p0{side * hx, 0, 0}, p1{side * hx, n0.y * r, n0.z * r}, p2{side * hx, n1.y * r, n1.z * r};
                uint32_t i0 = vertex(p0, n, 0.5f, 0.5f), i1 = vertex(p1, n, 0.5f + n0.y * 0.5f, 0.5f + n0.z * 0.5f),
                         i2 = vertex(p2, n, 0.5f + n1.y * 0.5f, 0.5f + n1.z * 0.5f);
                if (dot(cross(p1 - p0, p2 - p0), n) >= 0) tri(i0, i1, i2);
                else tri(i0, i2, i1);
            }
        }
    }
}

void MeshData::append(const MeshData& o, const Mat4& m) {
    uint32_t base = (uint32_t)v.size();
    for (Vertex x : o.v) {
        Vec3 p = transformPoint(m, {x.p[0], x.p[1], x.p[2]});
        Vec3 n = normalize(transformDir(m, {x.n[0], x.n[1], x.n[2]}));
        x.p[0] = p.x; x.p[1] = p.y; x.p[2] = p.z;
        x.n[0] = n.x; x.n[1] = n.y; x.n[2] = n.z;
        v.push_back(x);
    }
    for (size_t si = 0; si < o.sub.size(); si++) {
        const SubMesh& s = o.sub[si];
        // The last submesh may not be finished yet: it runs to the end.
        uint32_t count = (si + 1 == o.sub.size()) ? (uint32_t)o.i.size() - s.start : s.count;
        material(s.material);
        for (uint32_t k = 0; k < count; k++) i.push_back(base + o.i[s.start + k]);
    }
}

Bounds MeshData::bounds() const {
    Bounds b;
    for (const Vertex& x : v) b.add({x.p[0], x.p[1], x.p[2]});
    return b;
}

#include <map>
#include <unordered_map>

std::vector<MeshData> splitGrid(const MeshData& src, float cell) {
    MeshData m = src;
    m.finish();
    std::map<std::pair<int, int>, MeshData> cells;
    std::map<std::pair<int, int>, std::unordered_map<uint32_t, uint32_t>> remapCache;
    for (const SubMesh& s : m.sub) {
        for (uint32_t t = s.start; t + 2 < s.start + s.count; t += 3) {
            const Vertex* v[3] = {&m.v[m.i[t]], &m.v[m.i[t + 1]], &m.v[m.i[t + 2]]};
            float cx = (v[0]->p[0] + v[1]->p[0] + v[2]->p[0]) / 3.0f;
            float cz = (v[0]->p[2] + v[1]->p[2] + v[2]->p[2]) / 3.0f;
            std::pair<int, int> key((int)std::floor(cx / cell), (int)std::floor(cz / cell));
            MeshData& out = cells[key];
            std::unordered_map<uint32_t, uint32_t>& remap = remapCache[key];
            out.material(s.material);
            uint32_t idx[3];
            for (int k = 0; k < 3; k++) {
                uint32_t vi = m.i[t + k];
                auto it = remap.find(vi);
                if (it == remap.end()) {
                    it = remap.emplace(vi, (uint32_t)out.v.size()).first;
                    out.v.push_back(m.v[vi]);
                }
                idx[k] = it->second;
            }
            out.tri(idx[0], idx[1], idx[2]);
        }
    }
    std::vector<MeshData> res;
    for (auto& kv : cells) {
        kv.second.finish();
        res.push_back(std::move(kv.second));
    }
    return res;
}
