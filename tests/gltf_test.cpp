// Loads the car GLBs and prints parts, triangle counts and bounds (engine space).
#include <cstdio>
#include <algorithm>
#include "../engine/render/gltf.h"
int main(int argc, char** argv) {
    int fail = 0;
    for (int a = 1; a < argc; a++) {
        GltfModel m; std::string err;
        if (!loadGlb(argv[a], m, err)) { printf("%s: FAIL %s\n", argv[a], err.c_str()); fail++; continue; }
        Bounds all;
        printf("%s: %zu parts, %zu triangles\n", argv[a], m.parts.size(), m.triangles);
        std::vector<std::pair<size_t,std::string>> heavy;
        for (auto& p : m.parts) { Bounds b = p.mesh.bounds(); all.add(b.mn); all.add(b.mx); heavy.push_back({p.mesh.i.size()/3, p.name}); }
        std::sort(heavy.rbegin(), heavy.rend());
        for (size_t i = 0; i < heavy.size() && i < 6; i++) printf("   %7zu  %s\n", heavy[i].first, heavy[i].second.c_str());
        printf("   bounds x %.3f..%.3f  y %.3f..%.3f  z %.3f..%.3f\n", all.mn.x, all.mx.x, all.mn.y, all.mx.y, all.mn.z, all.mx.z);
        // winding check: for a closed-ish mesh, signed volume should be positive with clockwise-front convention
        double vol = 0;
        for (auto& p : m.parts) for (size_t t = 0; t + 2 < p.mesh.i.size(); t += 3) {
            const Vertex& A = p.mesh.v[p.mesh.i[t]]; const Vertex& B = p.mesh.v[p.mesh.i[t+1]]; const Vertex& C = p.mesh.v[p.mesh.i[t+2]];
            Vec3 a{A.p[0],A.p[1],A.p[2]}, b{B.p[0],B.p[1],B.p[2]}, c{C.p[0],C.p[1],C.p[2]};
            vol += dot(a, cross(b, c)) / 6.0;
            // normal agreement: geometric (front=clockwise => cross(b-a,c-a) toward viewer) vs stored
        }
        // check normals agree with winding on the first part
        int agree = 0, total = 0;
        for (auto& p : m.parts) for (size_t t = 0; t + 2 < p.mesh.i.size(); t += 3) {
            const Vertex& A = p.mesh.v[p.mesh.i[t]]; const Vertex& B = p.mesh.v[p.mesh.i[t+1]]; const Vertex& C = p.mesh.v[p.mesh.i[t+2]];
            Vec3 a{A.p[0],A.p[1],A.p[2]}, b{B.p[0],B.p[1],B.p[2]}, c{C.p[0],C.p[1],C.p[2]};
            Vec3 fn = cross(b - a, c - a); Vec3 n{A.n[0]+B.n[0]+C.n[0], A.n[1]+B.n[1]+C.n[1], A.n[2]+B.n[2]+C.n[2]};
            if (length2(fn) < 1e-14f) continue; total++; if (dot(fn, n) > 0) agree++;
        }
        printf("   signed volume %.3f m3, faces whose winding matches normal: %.1f%%\n", vol, 100.0 * agree / std::max(total,1));
    }
    return fail;
}
