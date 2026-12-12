#pragma once
// CPU-side mesh data and helpers for building geometry procedurally.
#include <cstdint>
#include <vector>

#include "../core/math.h"

struct Vertex {
    float p[3];
    float n[3];
    float uv[2];
    float c[4];  // rgb = vertex colour, a = baked ambient occlusion
};

struct SubMesh {
    uint32_t start = 0, count = 0;
    int material = 0;
};

struct Bounds {
    Vec3 mn{1e30f, 1e30f, 1e30f}, mx{-1e30f, -1e30f, -1e30f};
    void add(Vec3 p) {
        mn = {std::fmin(mn.x, p.x), std::fmin(mn.y, p.y), std::fmin(mn.z, p.z)};
        mx = {std::fmax(mx.x, p.x), std::fmax(mx.y, p.y), std::fmax(mx.z, p.z)};
    }
    bool valid() const { return mn.x <= mx.x; }
    Vec3 center() const { return (mn + mx) * 0.5f; }
    Vec3 extent() const { return (mx - mn) * 0.5f; }
};

struct MeshData {
    std::vector<Vertex> v;
    std::vector<uint32_t> i;
    std::vector<SubMesh> sub;
    Vec4 color{1, 1, 1, 1};  // colour applied to new vertices

    // Select the material for the following triangles.
    void material(int m);
    void setColor(float r, float g, float b, float ao = 1.0f) { color = {r, g, b, ao}; }

    uint32_t vertex(Vec3 p, Vec3 n, float u, float vv);
    uint32_t vertex(Vec3 p, Vec3 n, float u, float vv, Vec4 c);
    void tri(uint32_t a, uint32_t b, uint32_t c);
    // Adds a quad p0..p3 with the front face toward n (any winding accepted).
    void quad(Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, Vec3 n, Vec2 uv0 = {0, 0}, Vec2 uv1 = {1, 1});
    void quadFlat(Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, Vec2 uv0 = {0, 0}, Vec2 uv1 = {1, 1});
    void triFlat(Vec3 a, Vec3 b, Vec3 c);
    void box(Vec3 center, Vec3 size, bool bottom = true);
    void boxTransformed(const Mat4& m, Vec3 size, bool bottom = true);
    // Cylinder along the local X axis (for wheels), centred at the origin.
    void cylinderX(float radius, float width, int segments, bool caps);
    void append(const MeshData& o, const Mat4& m);
    Bounds bounds() const;
    void finish();  // closes the last submesh
};

// Splits a large static mesh into square chunks (by triangle centre) so the
// renderer can frustum-cull them.
std::vector<MeshData> splitGrid(const MeshData& m, float cellSize);
