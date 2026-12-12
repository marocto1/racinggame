#pragma once
// Procedural race track: a closed spline turned into road, kerbs, run-off,
// barriers, terrain, forest, power lines, lamps and buildings. Produces render
// meshes (split into chunks) and the collision world.
#include <vector>

#include "../engine/physics/collision.h"
#include "../engine/render/mesh.h"

struct TrackMaterials {
    int road, asphalt, kerb, grass, gravel, concrete, armco, tyreWall, terrain;
    int trunk, foliage, building, glass, steel, wire, lampHead, paint, darkMetal, seats;
    // night city (appended so older aggregate initialisers keep working)
    int street, sidewalk, facade0, facade1, facade2, facade3, storefront, sign, billboard, roof;
    int linePaint, trafficRed, trafficGreen, trafficAmber, beacon, lampHeadCool, ground;
};

enum TrackKind { TRACK_CIRCUIT = 0, TRACK_CITY = 1, TRACK_COUNT };
const char* trackName(int kind);

struct TrackSample {
    Vec3 pos, dir, right;
    float dist = 0;
    float curvature = 0;  // signed, 1/m, positive = turning right
    bool corner = false;
};

struct TrackLamp {
    Vec3 pos;   // lamp head
    Vec3 dir;   // pointing direction
    Vec3 color{9, 7.6f, 5.2f};
    float range = 30;
    float cosOuter = 0.25f, cosInner = 0.7f;  // cosOuter < -1: omni light
};

class Track {
public:
    int kind = TRACK_CIRCUIT;
    float halfWidth = 6.0f;
    float vergeWidth = 8.5f;  // from the road edge to the barrier
    int treeCount = 6500;     // fewer on phones (scenery only, no collision)

    void build(const TrackMaterials& mats, CollisionWorld& world);

    std::vector<MeshData> chunks;      // static scenery, split for culling
    std::vector<TrackLamp> lamps;
    std::vector<TrackSample> samples;  // every ~2 m along the centre line
    float totalLength = 0;

    int nearestSample(Vec3 p, int hint = -1) const;
    TrackSample sampleAt(float dist) const;
    float heightAt(float x, float z) const;  // terrain height function

private:
    std::vector<Vec3> control_;
    void makeSpline();
    void finishSamples(const std::vector<Vec3>& dense);
    void buildCity(const TrackMaterials& m, CollisionWorld& w, MeshData& out);
    void buildRoad(const TrackMaterials& m, CollisionWorld& w, MeshData& out);
    void buildBarriers(const TrackMaterials& m, CollisionWorld& w, MeshData& out);
    void buildTerrain(const TrackMaterials& m, CollisionWorld& w, MeshData& out);
    void buildForest(const TrackMaterials& m, MeshData& out);
    void buildPowerLines(const TrackMaterials& m, MeshData& out);
    void buildFacilities(const TrackMaterials& m, CollisionWorld& w, MeshData& out);
    float distanceToTrack(float x, float z, float* trackY = nullptr) const;

    // coarse grid over samples for distance queries
    float gridCell_ = 40, gx0_ = 0, gz0_ = 0;
    int gnx_ = 0, gnz_ = 0;
    std::vector<std::vector<int>> grid_;
};
