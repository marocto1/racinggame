#pragma once
// Static collision world: a triangle soup for the ground (queried with rays,
// e.g. by the suspension) and vertical walls stored as 2D segments.
#include <cstdint>
#include <vector>

#include "../core/math.h"

enum Surface : uint8_t {
    SURF_ASPHALT = 0,
    SURF_KERB,
    SURF_GRASS,
    SURF_SAND,
    SURF_CONCRETE,
    SURF_COUNT
};

struct SurfaceInfo {
    float grip;         // multiplier on tyre friction
    float rolling;      // rolling resistance coefficient
    float bumpiness;    // amplitude of surface noise (m)
};
const SurfaceInfo& surfaceInfo(int s);
const char* surfaceName(int s);

struct RayHit {
    float t = 0;
    Vec3 pos, normal;
    int surface = 0;
};

struct Wall {
    float ax, az, bx, bz;
    float yBottom, yTop;
};

struct WallContact {
    Vec3 point;   // contact point on the probe
    Vec3 normal;  // horizontal, pointing out of the wall
    float depth;
};

class CollisionWorld {
public:
    void addTriangle(Vec3 a, Vec3 b, Vec3 c, int surface);
    void addWall(Vec2 a, Vec2 b, float yBottom, float yTop);
    void build(float cellSize = 8.0f);
    void clear();

    bool raycast(Vec3 origin, Vec3 dir, float maxDist, RayHit& hit) const;
    // Pushes a sphere of the given radius out of every wall it touches.
    int sphereVsWalls(Vec3 c, float radius, WallContact* out, int maxOut) const;

    size_t triangleCount() const { return tris_.size(); }
    size_t wallCount() const { return walls_.size(); }

private:
    struct Tri {
        Vec3 a, e1, e2, n;
        uint8_t surface;
    };
    void cellRange(float x0, float z0, float x1, float z1, int& cx0, int& cz0, int& cx1, int& cz1) const;

    std::vector<Tri> tris_;
    std::vector<Wall> walls_;
    float cell_ = 8, ox_ = 0, oz_ = 0;
    int nx_ = 0, nz_ = 0;
    std::vector<uint32_t> triStart_, triList_;   // CSR grid of triangle indices
    std::vector<uint32_t> wallStart_, wallList_;
    mutable std::vector<uint32_t> stamp_;
    mutable uint32_t query_ = 0;
};
