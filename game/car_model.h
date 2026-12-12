#pragma once
// Procedural model of a generic late-80s Japanese coupe (original design).
// Coordinates are body space: origin at the centre of mass, +Z forward.
#include "../engine/render/mesh.h"

struct CarMaterials {
    int paint, glass, trim, chrome, tyre, rim, headlight, taillight, interior, dash, gauge, needle, plate;
};

struct CarMeshes {
    MeshData body;        // paint, glass, trim, chrome, plate
    MeshData headlights;  // emissive when the lights are on
    MeshData taillights;  // emissive: dim with lights, bright when braking
    MeshData wheel;       // one wheel, axle along +X, outer face at +X
    MeshData interior;    // inside shell, dash, seats
    MeshData steering;    // steering wheel, centred at the origin, rim in the XY plane
    MeshData needle;      // gauge needle pointing up (+Y), pivot at the origin
    Vec3 driverEye;       // cockpit camera position
    Vec3 hoodCam;
    Vec3 steeringPos;     // where the steering wheel hub sits
    float steeringTilt = 0;
    Vec3 tachoPos, speedoPos;  // gauge centres (needles drawn in front)
    float gaugeTilt = 0;
};

// withShell: the procedural body's inside shell (off when a GLB body is used).
void buildCar(const CarMaterials& m, float cgHeight, CarMeshes& out, bool withShell = true);
