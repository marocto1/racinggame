#include "gltf.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>

namespace {

// ------------------------------------------------------------------ JSON
struct Json {
    enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } type = NUL;
    double num = 0;
    bool b = false;
    std::string str;
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj;

    const Json* get(const char* key) const {
        if (type != OBJ) return nullptr;
        for (auto& kv : obj)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
    double number(const char* key, double def) const {
        const Json* j = get(key);
        return j && j->type == NUM ? j->num : def;
    }
    std::string string(const char* key) const {
        const Json* j = get(key);
        return j && j->type == STR ? j->str : std::string();
    }
    size_t size() const { return type == ARR ? arr.size() : 0; }
    const Json& operator[](size_t i) const { return arr[i]; }
};

struct Parser {
    const char* p;
    const char* end;
    bool ok = true;
    void ws() { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    Json value() {
        ws();
        Json j;
        if (p >= end) { ok = false; return j; }
        if (*p == '{') {
            j.type = Json::OBJ;
            p++;
            ws();
            if (p < end && *p == '}') { p++; return j; }
            while (ok && p < end) {
                ws();
                Json k = value();
                ws();
                if (p >= end || *p != ':') { ok = false; break; }
                p++;
                j.obj.push_back({k.str, value()});
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == '}') { p++; break; }
                ok = false;
            }
        } else if (*p == '[') {
            j.type = Json::ARR;
            p++;
            ws();
            if (p < end && *p == ']') { p++; return j; }
            while (ok && p < end) {
                j.arr.push_back(value());
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == ']') { p++; break; }
                ok = false;
            }
        } else if (*p == '"') {
            j.type = Json::STR;
            p++;
            while (p < end && *p != '"') {
                if (*p == '\\' && p + 1 < end) {
                    p++;
                    char c = *p;
                    if (c == 'n') j.str += '\n';
                    else if (c == 't') j.str += '\t';
                    else if (c == 'u' && p + 4 < end) {
                        unsigned cp = (unsigned)strtoul(std::string(p + 1, 4).c_str(), nullptr, 16);
                        p += 4;
                        if (cp < 0x80) j.str += (char)cp;
                        else if (cp < 0x800) { j.str += (char)(0xC0 | (cp >> 6)); j.str += (char)(0x80 | (cp & 63)); }
                        else { j.str += (char)(0xE0 | (cp >> 12)); j.str += (char)(0x80 | ((cp >> 6) & 63)); j.str += (char)(0x80 | (cp & 63)); }
                    } else j.str += c;
                } else {
                    j.str += *p;
                }
                p++;
            }
            p++;
        } else if (*p == 't' || *p == 'f') {
            j.type = Json::BOOL;
            j.b = *p == 't';
            p += j.b ? 4 : 5;
        } else if (*p == 'n') {
            p += 4;
        } else {
            j.type = Json::NUM;
            char* e = nullptr;
            j.num = strtod(p, &e);
            if (e == p) ok = false;
            p = e;
        }
        return j;
    }
};

// ------------------------------------------------------------------ accessors
struct Accessor {
    const uint8_t* data = nullptr;
    size_t count = 0, stride = 0;
    int comps = 0, ctype = 0;
    bool normalized = false;
    float get(size_t i, int c) const {
        const uint8_t* q = data + i * stride;
        switch (ctype) {
            case 5126: { float f; memcpy(&f, q + c * 4, 4); return f; }
            case 5125: { uint32_t v; memcpy(&v, q + c * 4, 4); return (float)v; }
            case 5123: { uint16_t v; memcpy(&v, q + c * 2, 2); return normalized ? v / 65535.0f : (float)v; }
            case 5122: { int16_t v; memcpy(&v, q + c * 2, 2); return normalized ? std::fmax(v / 32767.0f, -1.0f) : (float)v; }
            case 5121: { uint8_t v = q[c]; return normalized ? v / 255.0f : (float)v; }
            case 5120: { int8_t v = (int8_t)q[c]; return normalized ? std::fmax(v / 127.0f, -1.0f) : (float)v; }
        }
        return 0;
    }
    uint32_t index(size_t i) const {
        const uint8_t* q = data + i * stride;
        if (ctype == 5125) { uint32_t v; memcpy(&v, q, 4); return v; }
        if (ctype == 5123) { uint16_t v; memcpy(&v, q, 2); return v; }
        return q[0];
    }
};

int compSize(int ctype) { return ctype == 5126 || ctype == 5125 ? 4 : (ctype == 5123 || ctype == 5122 ? 2 : 1); }
int typeComps(const std::string& t) {
    if (t == "SCALAR") return 1;
    if (t == "VEC2") return 2;
    if (t == "VEC3") return 3;
    if (t == "VEC4") return 4;
    if (t == "MAT4") return 16;
    return 0;
}

bool accessor(const Json& root, const std::vector<uint8_t>& bin, int idx, Accessor& a) {
    const Json* accs = root.get("accessors");
    const Json* views = root.get("bufferViews");
    if (!accs || !views || idx < 0 || idx >= (int)accs->size()) return false;
    const Json& ac = (*accs)[idx];
    int view = (int)ac.number("bufferView", -1);
    if (view < 0 || view >= (int)views->size()) return false;
    const Json& bv = (*views)[view];
    a.ctype = (int)ac.number("componentType", 5126);
    a.comps = typeComps(ac.string("type"));
    a.count = (size_t)ac.number("count", 0);
    const Json* n = ac.get("normalized");
    a.normalized = n && n->type == Json::BOOL && n->b;
    size_t off = (size_t)bv.number("byteOffset", 0) + (size_t)ac.number("byteOffset", 0);
    a.stride = (size_t)bv.number("byteStride", 0);
    if (a.stride == 0) a.stride = (size_t)(compSize(a.ctype) * a.comps);
    if (off + (a.count ? (a.count - 1) * a.stride + compSize(a.ctype) * a.comps : 0) > bin.size()) return false;
    a.data = bin.data() + off;
    return true;
}

Mat4 nodeMatrix(const Json& node) {
    const Json* m = node.get("matrix");
    if (m && m->size() == 16) {
        Mat4 r;  // glTF is column-major with column vectors == row-major with row vectors
        for (int i = 0; i < 16; i++) r.m[i] = (float)(*m)[i].num;
        return r;
    }
    Vec3 t{0, 0, 0}, s{1, 1, 1};
    Quat q;
    if (const Json* j = node.get("translation")) if (j->size() == 3) t = {(float)(*j)[0].num, (float)(*j)[1].num, (float)(*j)[2].num};
    if (const Json* j = node.get("scale")) if (j->size() == 3) s = {(float)(*j)[0].num, (float)(*j)[1].num, (float)(*j)[2].num};
    if (const Json* j = node.get("rotation")) if (j->size() == 4) q = {(float)(*j)[0].num, (float)(*j)[1].num, (float)(*j)[2].num, (float)(*j)[3].num};
    // Row-vector convention: v * S * R * T
    return mul(scaling(s), fromQuat(q, t));
}

}  // namespace

bool loadGlb(const std::string& path, GltfModel& out, std::string& error) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { error = "не найден файл " + path; return false; }
    std::vector<uint8_t> file;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    file.resize(sz > 0 ? (size_t)sz : 0);
    if (sz > 0 && fread(file.data(), 1, file.size(), f) != file.size()) { fclose(f); error = "ошибка чтения"; return false; }
    fclose(f);
    return loadGlbMemory(file, out, error);
}

bool loadGlbMemory(const std::vector<uint8_t>& file, GltfModel& out, std::string& error) {
    if (file.size() < 20 || memcmp(file.data(), "glTF", 4) != 0) { error = "не GLB файл"; return false; }
    uint32_t jsonLen, jsonType;
    memcpy(&jsonLen, file.data() + 12, 4);
    memcpy(&jsonType, file.data() + 16, 4);
    if (jsonType != 0x4E4F534A || 20 + (size_t)jsonLen > file.size()) { error = "повреждённый GLB"; return false; }
    std::vector<uint8_t> bin;
    size_t binStart = 20 + jsonLen;
    if (binStart + 8 <= file.size()) {
        uint32_t binLen;
        memcpy(&binLen, file.data() + binStart, 4);
        if (binStart + 8 + binLen <= file.size()) bin.assign(file.begin() + binStart + 8, file.begin() + binStart + 8 + binLen);
    }
    Parser ps{(const char*)file.data() + 20, (const char*)file.data() + 20 + jsonLen};
    Json root = ps.value();
    if (!ps.ok) { error = "ошибка JSON в GLB"; return false; }

    const Json* nodes = root.get("nodes");
    const Json* meshes = root.get("meshes");
    const Json* materials = root.get("materials");
    if (!nodes || !meshes) { error = "в GLB нет мешей"; return false; }

    // World matrices through the node hierarchy, starting at scene roots.
    std::vector<Mat4> world(nodes->size(), identity());
    std::vector<int> parent(nodes->size(), -1);
    for (size_t i = 0; i < nodes->size(); i++)
        if (const Json* ch = (*nodes)[i].get("children"))
            for (size_t k = 0; k < ch->size(); k++) parent[(size_t)(*ch)[k].num] = (int)i;
    std::vector<char> done(nodes->size(), 0);
    for (size_t i = 0; i < nodes->size(); i++) {
        // iterative ancestor walk
        std::vector<size_t> chain;
        size_t n = i;
        while (true) {
            chain.push_back(n);
            if (parent[n] < 0 || done[parent[n]]) break;
            n = (size_t)parent[n];
        }
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            size_t c = *it;
            if (done[c]) continue;
            Mat4 local = nodeMatrix((*nodes)[c]);
            world[c] = parent[c] >= 0 ? mul(local, world[parent[c]]) : local;
            done[c] = 1;
        }
    }

    for (size_t ni = 0; ni < nodes->size(); ni++) {
        const Json& node = (*nodes)[ni];
        int mi = (int)node.number("mesh", -1);
        if (mi < 0 || mi >= (int)meshes->size()) continue;
        const Json& mesh = (*meshes)[mi];
        const Json* prims = mesh.get("primitives");
        if (!prims) continue;
        Mat4 W = world[ni];
        // Normals: inverse-transpose; the exported transforms have no shear, so
        // normalising the transformed direction with a positive determinant suffices.
        for (size_t pi = 0; pi < prims->size(); pi++) {
            const Json& prim = (*prims)[pi];
            if ((int)prim.number("mode", 4) != 4) continue;
            const Json* attr = prim.get("attributes");
            if (!attr) continue;
            Accessor pos, nrm, uv, col, idx;
            if (!accessor(root, bin, (int)attr->number("POSITION", -1), pos) || pos.comps < 3) continue;
            bool hasN = accessor(root, bin, (int)attr->number("NORMAL", -1), nrm);
            bool hasUV = accessor(root, bin, (int)attr->number("TEXCOORD_0", -1), uv);
            bool hasC = accessor(root, bin, (int)attr->number("COLOR_0", -1), col);
            bool hasI = accessor(root, bin, (int)prim.number("indices", -1), idx);

            GltfPart part;
            part.name = node.string("name");
            if (part.name.empty()) part.name = mesh.string("name");
            int mat = (int)prim.number("material", -1);
            if (materials && mat >= 0 && mat < (int)materials->size()) {
                const Json& m = (*materials)[mat];
                part.materialName = m.string("name");
                if (const Json* pbr = m.get("pbrMetallicRoughness")) {
                    if (const Json* bc = pbr->get("baseColorFactor"))
                        if (bc->size() == 4) part.baseColor = {(float)(*bc)[0].num, (float)(*bc)[1].num, (float)(*bc)[2].num, (float)(*bc)[3].num};
                    part.metallic = (float)pbr->number("metallicFactor", 1.0);
                    part.roughness = (float)pbr->number("roughnessFactor", 1.0);
                }
                if (const Json* em = m.get("emissiveFactor"))
                    if (em->size() == 3) part.emissive = {(float)(*em)[0].num, (float)(*em)[1].num, (float)(*em)[2].num};
            }
            MeshData& md = part.mesh;
            md.material(0);
            md.v.reserve(pos.count);
            for (size_t v = 0; v < pos.count; v++) {
                Vec3 p = transformPoint(W, {pos.get(v, 0), pos.get(v, 1), pos.get(v, 2)});
                Vec3 n = hasN ? normalize(transformDir(W, {nrm.get(v, 0), nrm.get(v, 1), nrm.get(v, 2)})) : Vec3{0, 1, 0};
                Vec4 c{1, 1, 1, 1};
                if (hasC) c = {col.get(v, 0), col.get(v, 1), col.get(v, 2), 1};
                float u = hasUV ? uv.get(v, 0) : 0, w = hasUV ? uv.get(v, 1) : 0;
                md.vertex({p.x, p.y, -p.z}, {n.x, n.y, -n.z}, u, w, c);  // to left-handed
            }
            size_t count = hasI ? idx.count : pos.count;
            for (size_t t = 0; t + 2 < count; t += 3) {
                uint32_t a = hasI ? idx.index(t) : (uint32_t)t, b = hasI ? idx.index(t + 1) : (uint32_t)t + 1,
                         c = hasI ? idx.index(t + 2) : (uint32_t)t + 2;
                if (a >= pos.count || b >= pos.count || c >= pos.count) continue;
                md.tri(a, c, b);  // mirrored space: reverse the winding
            }
            if (!hasN) {  // flat-ish normals from faces
                std::vector<Vec3> acc(md.v.size(), Vec3{0, 0, 0});
                for (size_t t = 0; t + 2 < md.i.size(); t += 3) {
                    Vertex* V[3] = {&md.v[md.i[t]], &md.v[md.i[t + 1]], &md.v[md.i[t + 2]]};
                    Vec3 p0{V[0]->p[0], V[0]->p[1], V[0]->p[2]}, p1{V[1]->p[0], V[1]->p[1], V[1]->p[2]}, p2{V[2]->p[0], V[2]->p[1], V[2]->p[2]};
                    Vec3 fn = cross(p1 - p0, p2 - p0);
                    for (int k = 0; k < 3; k++) acc[md.i[t + k]] += fn;
                }
                for (size_t k = 0; k < md.v.size(); k++) {
                    Vec3 n = normalize(acc[k]);
                    md.v[k].n[0] = n.x; md.v[k].n[1] = n.y; md.v[k].n[2] = n.z;
                }
            }
            md.finish();
            out.triangles += md.i.size() / 3;
            out.parts.push_back(std::move(part));
        }
    }
    if (out.parts.empty()) { error = "в GLB нет треугольников"; return false; }
    return true;
}
