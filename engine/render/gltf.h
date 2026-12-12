#pragma once
// Minimal glTF 2.0 binary (.glb) loader: meshes, node transforms, PBR factors,
// vertex colours. Converts glTF's right-handed Y-up space to the engine's
// left-handed Y-up space (z is negated, triangle winding reversed).
#include <string>
#include <vector>

#include "mesh.h"

struct GltfPart {
    std::string name;      // node name (or mesh name)
    MeshData mesh;         // single submesh, material index 0 (the caller assigns materials)
    Vec4 baseColor{1, 1, 1, 1};
    float metallic = 0, roughness = 1;
    Vec3 emissive{0, 0, 0};
    std::string materialName;
};

struct GltfModel {
    std::vector<GltfPart> parts;
    size_t triangles = 0;
};

bool loadGlb(const std::string& path, GltfModel& out, std::string& error);
bool loadGlbMemory(const std::vector<uint8_t>& file, GltfModel& out, std::string& error);
