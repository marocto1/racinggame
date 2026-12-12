#include "car_model.h"

#include <algorithm>
#include <vector>

namespace {

// Piecewise-linear lookup over (z, value) keys sorted by descending z.
float keyed(const std::vector<std::pair<float, float>>& k, float z) {
    if (z >= k.front().first) return k.front().second;
    if (z <= k.back().first) return k.back().second;
    for (size_t i = 1; i < k.size(); i++)
        if (z >= k[i].first) {
            float t = (z - k[i].first) / (k[i - 1].first - k[i].first);
            return lerpf(k[i].second, k[i - 1].second, t);
        }
    return k.back().second;
}

const float Z_FRONT = 2.12f, Z_REAR = -2.27f;
const float WHEEL_Z[2] = {1.16f, -1.315f};
const float WHEEL_R = 0.31f;

float deckY(float z) {
    static const std::vector<std::pair<float, float>> k = {
        {2.12f, 0.56f}, {2.02f, 0.64f}, {1.8f, 0.70f}, {1.4f, 0.75f}, {0.9f, 0.80f}, {0.62f, 0.85f},
        {0.0f, 0.88f},  {-0.8f, 0.90f}, {-1.5f, 0.95f}, {-2.0f, 0.96f}, {-2.2f, 0.93f}, {-2.27f, 0.86f}};
    return keyed(k, z);
}
float roofY(float z) {
    float d = deckY(z);
    if (z > 0.62f || z < -1.55f) return d;
    if (z > -0.12f) return lerpf(1.285f, d, (z + 0.12f) / 0.74f);       // windshield
    if (z > -0.85f) return 1.285f - 0.02f * ((-0.12f - z) / 0.73f);    // roof
    float t = (-0.85f - z) / 0.70f;                                    // rear window, slightly convex
    return lerpf(1.265f, d, t * t * 0.35f + t * 0.65f);
}
float bottomY(float z) {
    static const std::vector<std::pair<float, float>> k = {
        {2.12f, 0.32f}, {2.0f, 0.24f}, {1.8f, 0.20f}, {-1.9f, 0.20f}, {-2.15f, 0.27f}, {-2.27f, 0.34f}};
    float b = keyed(k, z);
    for (float wz : WHEEL_Z) {
        float dz = z - wz, R = 0.42f;
        if (std::fabs(dz) < R) b = std::max(b, WHEEL_R + std::sqrt(R * R - dz * dz) * 0.97f);
    }
    return b;
}
float halfW(float z) {
    static const std::vector<std::pair<float, float>> k = {
        {2.12f, 0.78f}, {1.95f, 0.83f}, {1.6f, 0.855f}, {0.0f, 0.86f}, {-1.8f, 0.86f}, {-2.1f, 0.84f}, {-2.27f, 0.80f}};
    return keyed(k, z);
}

const int K = 10;  // points per half section

void section(float z, Vec2 out[K], float& cabin) {
    float b = bottomY(z), d = deckY(z), r = roofY(z), w = halfW(z);
    cabin = clampf((r - d) / std::max(1.285f - d, 0.05f), 0, 1);
    float roofW = lerpf(w - 0.12f, 0.66f, cabin);
    float h = d - b;
    out[0] = {0, b};
    out[1] = {w - 0.10f, b};
    out[2] = {w - 0.015f, b + std::min(0.10f, h * 0.3f)};
    out[3] = {w, b + h * 0.35f};
    out[4] = {w - 0.01f, d - std::min(0.09f, h * 0.25f)};
    out[5] = {w - 0.05f, d};
    out[6] = {lerpf(w - 0.10f, w - 0.085f, cabin), d + 0.02f * cabin};
    out[7] = {lerpf(w - 0.28f, roofW, cabin), lerpf(d + 0.008f, r - 0.05f, cabin)};
    out[8] = {lerpf(w - 0.45f, roofW - 0.13f, cabin), lerpf(d + 0.014f, r, cabin)};
    out[9] = {0, lerpf(d + 0.02f, r + 0.012f, cabin)};
}

bool isGlass(int seg, float zm, float cabin) {
    if (cabin < 0.25f) return false;
    if (seg == 6) return zm < 0.56f && zm > -1.48f && !(zm < -0.40f && zm > -0.52f);  // side windows with B-pillar
    if (seg == 7 || seg == 8) return (zm < 0.6f && zm > -0.08f) || (zm < -0.9f && zm > -1.53f);
    return false;
}



void ring(MeshData& m, float r0, float r1, float x, int seg, bool facePlus) {
    Vec3 n{facePlus ? 1.0f : -1.0f, 0, 0};
    for (int k = 0; k < seg; k++) {
        float a0 = TAU * k / seg, a1 = TAU * (k + 1) / seg;
        Vec3 p0{x, std::cos(a0) * r0, std::sin(a0) * r0}, p1{x, std::cos(a0) * r1, std::sin(a0) * r1};
        Vec3 p2{x, std::cos(a1) * r1, std::sin(a1) * r1}, p3{x, std::cos(a1) * r0, std::sin(a1) * r0};
        m.quad(p0, p1, p2, p3, n);
    }
}

}  // namespace

void buildCar(const CarMaterials& M, float cg, CarMeshes& out, bool withShell) {
    // ---------------------------------------------------------------- body loft
    std::vector<float> zs;
    const int S = 44;
    for (int i = 0; i <= S; i++) zs.push_back(lerpf(Z_FRONT, Z_REAR, (float)i / S));
    // Extra stations around the wheel arches and pillars for a cleaner shape.
    for (float wz : WHEEL_Z)
        for (int k = -6; k <= 6; k++) zs.push_back(wz + k * 0.07f);
    zs.push_back(0.62f); zs.push_back(-0.12f); zs.push_back(-0.85f); zs.push_back(-1.55f);
    std::sort(zs.begin(), zs.end(), [](float a, float b) { return a > b; });
    zs.erase(std::unique(zs.begin(), zs.end(), [](float a, float b) { return std::fabs(a - b) < 0.01f; }), zs.end());
    int NS = (int)zs.size();

    std::vector<Vec3> P((size_t)NS * K), N((size_t)NS * K, Vec3{0, 0, 0});
    std::vector<float> cab(NS);
    for (int s = 0; s < NS; s++) {
        Vec2 sec[K];
        section(zs[s], sec, cab[s]);
        for (int k = 0; k < K; k++) P[(size_t)s * K + k] = {sec[k].x, sec[k].y - cg, zs[s]};
    }
    // Smooth normals for the right half (outward = +X side).
    for (int s = 0; s + 1 < NS; s++)
        for (int k = 0; k + 1 < K; k++) {
            Vec3 a = P[s * K + k], b = P[(s + 1) * K + k], c = P[(s + 1) * K + k + 1], d = P[s * K + k + 1];
            Vec3 n = cross(c - a, b - d);
            // orient outward: away from the car centre line
            Vec3 mid = (a + b + c + d) * 0.25f;
            Vec3 centre{0, (0.6f - cg), mid.z};
            if (dot(n, mid - centre) < 0) n = -n;
            if (length2(n) < 1e-12f) continue;
            n = normalize(n);
            for (int idx : {s * K + k, (s + 1) * K + k, (s + 1) * K + k + 1, s * K + k + 1}) N[idx] += n;
        }
    for (int s = 0; s < NS; s++)
        for (int k = 0; k < K; k++) {
            Vec3& n = N[s * K + k];
            if (k == 0 || k == K - 1) n.x = 0;
            n = length2(n) > 0 ? normalize(n) : Vec3{0, 1, 0};
        }

    MeshData& body = out.body;
    MeshData glass, inner;
    body.material(M.paint);
    glass.material(M.glass);
    inner.material(M.interior);
    for (int side = -1; side <= 1; side += 2) {
        auto mir = [&](Vec3 v) { return Vec3{v.x * side, v.y, v.z}; };
        for (int s = 0; s + 1 < NS; s++)
            for (int k = 0; k + 1 < K; k++) {
                int i0 = s * K + k, i1 = (s + 1) * K + k, i2 = (s + 1) * K + k + 1, i3 = s * K + k + 1;
                Vec3 p[4] = {mir(P[i0]), mir(P[i1]), mir(P[i2]), mir(P[i3])};
                Vec3 n[4] = {mir(N[i0]), mir(N[i1]), mir(N[i2]), mir(N[i3])};
                Vec3 fn = cross(p[2] - p[0], p[1] - p[3]);
                if (length2(fn) < 1e-10f) continue;
                Vec3 avg = n[0] + n[1] + n[2] + n[3];
                float zm = (zs[s] + zs[s + 1]) * 0.5f;
                bool g = isGlass(k, zm, std::min(cab[s], cab[s + 1]));
                MeshData& dst = g ? glass : body;
                // Lower body and sills in a darker trim colour, bumpers too.
                bool lower = k == 0 || k == 1;
                Vec4 col = lower ? Vec4{0.25f, 0.25f, 0.27f, 1} : Vec4{1, 1, 1, 1};
                uint32_t a = dst.vertex(p[0], n[0], 0, 0, col), b = dst.vertex(p[1], n[1], 0, 1, col),
                         c = dst.vertex(p[2], n[2], 1, 1, col), d = dst.vertex(p[3], n[3], 1, 0, col);
                if (dot(cross(p[1] - p[0], p[2] - p[0]), avg) >= 0) { dst.tri(a, b, c); dst.tri(a, c, d); }
                else { dst.tri(a, c, b); dst.tri(a, d, c); }
                if (!g) {  // inside shell for the cockpit view
                    Vec4 ic{1, 1, 1, 1};
                    uint32_t e = inner.vertex(p[0], -n[0], 0, 0, ic), f = inner.vertex(p[1], -n[1], 0, 1, ic),
                             h = inner.vertex(p[2], -n[2], 1, 1, ic), j = inner.vertex(p[3], -n[3], 1, 0, ic);
                    if (dot(cross(p[1] - p[0], p[2] - p[0]), avg) >= 0) { inner.tri(e, h, f); inner.tri(e, j, h); }
                    else { inner.tri(e, f, h); inner.tri(e, h, j); }
                }
            }
        // End caps (nose and tail) as fans.
        for (int end = 0; end < 2; end++) {
            int s = end == 0 ? 0 : NS - 1;
            Vec3 n{0, 0, end == 0 ? 1.0f : -1.0f};
            Vec3 c = mir(P[s * K]) * 0.5f + mir(P[s * K + K - 1]) * 0.5f;
            for (int k = 0; k + 1 < K; k++) {
                Vec3 a = mir(P[s * K + k]), b = mir(P[s * K + k + 1]);
                Vec4 col = (end == 0 || k < 2) ? Vec4{0.25f, 0.25f, 0.27f, 1} : Vec4{1, 1, 1, 1};
                uint32_t i0 = body.vertex(c, n, 0, 0, col), i1 = body.vertex(a, n, 0, 0, col), i2 = body.vertex(b, n, 0, 0, col);
                if (dot(cross(a - c, b - c), n) >= 0) body.tri(i0, i1, i2);
                else body.tri(i0, i2, i1);
            }
        }
    }
    body.append(glass, identity());

    // Trim: bumpers, mirrors, spoiler, exhaust, plates.
    body.material(M.trim);
    body.setColor(1, 1, 1, 1);
    float y0 = -cg;
    body.box({0, y0 + 0.40f, Z_FRONT + 0.03f}, {1.62f, 0.16f, 0.10f});  // front bumper lip
    body.box({0, y0 + 0.42f, Z_REAR - 0.03f}, {1.62f, 0.18f, 0.10f});
    for (int side = -1; side <= 1; side += 2) {
        body.box({side * 0.93f, y0 + 0.99f, 0.50f}, {0.14f, 0.10f, 0.18f});
        body.box({side * 0.88f, y0 + 0.96f, 0.52f}, {0.10f, 0.04f, 0.06f});
    }
    body.box({0, y0 + deckY(-2.05f) + 0.05f, -2.08f}, {1.40f, 0.05f, 0.22f});  // ducktail spoiler
    body.box({0, y0 + 0.48f, Z_FRONT + 0.01f}, {0.9f, 0.08f, 0.04f});          // grille
    body.material(M.plate);
    body.box({0, y0 + 0.40f, Z_FRONT + 0.09f}, {0.52f, 0.12f, 0.02f});
    body.box({0, y0 + 0.62f, Z_REAR - 0.02f}, {0.36f, 0.18f, 0.02f});
    body.material(M.chrome);
    {
        MeshData ex;
        ex.cylinderX(0.045f, 0.24f, 10, true);
        body.append(ex, mul(rotationY(PI * 0.5f), translation({-0.55f, y0 + 0.27f, Z_REAR - 0.02f})));
    }
    body.finish();

    // ---------------------------------------------------------------- lights
    out.headlights.material(M.headlight);
    out.headlights.setColor(1, 1, 1, 1);
    for (int side = -1; side <= 1; side += 2) {
        float x = side * 0.54f;
        float z = 2.0f;
        out.headlights.boxTransformed(mul(rotationX(-0.35f), translation({x, y0 + deckY(z) - 0.035f, z})), {0.42f, 0.09f, 0.20f}, false);
    }
    out.headlights.finish();
    out.taillights.material(M.taillight);
    out.taillights.setColor(1, 1, 1, 1);
    for (int side = -1; side <= 1; side += 2)
        out.taillights.box({side * 0.52f, y0 + 0.77f, Z_REAR - 0.005f}, {0.50f, 0.12f, 0.03f}, false);
    out.taillights.finish();

    // ---------------------------------------------------------------- wheel
    {
        MeshData& w = out.wheel;
        w.material(M.tyre);
        w.setColor(1, 1, 1, 1);
        w.cylinderX(WHEEL_R, 0.215f, 28, false);
        ring(w, 0.215f, WHEEL_R, 0.1075f, 28, true);
        ring(w, 0.215f, WHEEL_R, -0.1075f, 28, false);
        w.material(M.rim);
        MeshData rim;
        rim.cylinderX(0.215f, 0.18f, 24, false);
        w.append(rim, identity());
        w.material(M.rim);
        ring(w, 0.0f, 0.215f, -0.06f, 24, true);  // dish face, recessed
        w.material(M.chrome);
        for (int k = 0; k < 5; k++) {
            float a = TAU * k / 5;
            Mat4 m = mul(translation({0.03f, 0.10f, 0}), rotationX(a));
            w.boxTransformed(m, {0.06f, 0.20f, 0.055f}, false);
        }
        w.material(M.trim);
        w.box({0.05f, 0, 0}, {0.06f, 0.07f, 0.07f}, false);
        w.finish();
    }

    // ---------------------------------------------------------------- interior
    {
        MeshData& in = out.interior;
        if (withShell) in.append(inner, identity());
        in.material(M.dash);
        in.setColor(1, 1, 1, 1);
        in.box({0, y0 + 0.86f, 0.42f}, {1.48f, 0.16f, 0.40f});          // dash
        in.box({0, y0 + 0.74f, 0.52f}, {1.50f, 0.10f, 0.30f});
        in.box({0.37f, y0 + 0.97f, 0.36f}, {0.50f, 0.10f, 0.22f});        // gauge hood
        in.box({0, y0 + 0.55f, 0.02f}, {0.22f, 0.30f, 0.70f});           // centre console
        for (int side = -1; side <= 1; side += 2) {
            float x = side * 0.37f;
            in.box({x, y0 + 0.40f, -0.45f}, {0.50f, 0.12f, 0.52f});       // seat base
            in.boxTransformed(mul(rotationX(-0.25f), translation({x, y0 + 0.78f, -0.76f})), {0.50f, 0.72f, 0.12f});
        }
        in.box({0, y0 + 0.30f, -0.2f}, {1.5f, 0.04f, 2.2f});              // floor
        in.material(M.gauge);
        out.tachoPos = {0.29f, y0 + 0.935f, 0.255f};
        out.speedoPos = {0.45f, y0 + 0.935f, 0.255f};
        out.gaugeTilt = -0.25f;
        for (Vec3 c : {out.tachoPos, out.speedoPos}) {
            MeshData disc;
            ring(disc, 0, 0.065f, 0, 20, true);  // +X face becomes -Z (toward the driver)
            in.append(disc, mul(mul(rotationY(PI * 0.5f), rotationX(out.gaugeTilt)), translation(c + Vec3{0, 0, 0.002f})));
        }
        in.finish();
    }

    // ---------------------------------------------------------------- steering wheel
    {
        MeshData& st = out.steering;
        st.material(M.dash);
        st.setColor(1, 1, 1, 1);
        const int SEG = 20;
        float R = 0.18f;
        for (int k = 0; k < SEG; k++) {
            float a = TAU * (k + 0.5f) / SEG;
            Vec3 c{std::cos(a) * R, std::sin(a) * R, 0};
            Mat4 m = mul(rotationZ(a), translation(c));
            st.boxTransformed(m, {0.03f, TAU * R / SEG + 0.01f, 0.03f});
        }
        for (int k = 0; k < 3; k++) {
            float a = -PI * 0.5f + k * (PI * 2.0f / 3.0f) + PI / 2;
            Vec3 c{std::cos(a) * R * 0.5f, std::sin(a) * R * 0.5f, 0.01f};
            st.boxTransformed(mul(rotationZ(a), translation(c)), {R, 0.035f, 0.015f});
        }
        st.material(M.chrome);
        st.box({0, 0, 0.02f}, {0.07f, 0.07f, 0.03f});
        st.finish();
        out.steeringPos = {0.37f, y0 + 0.92f, 0.10f};
        out.steeringTilt = 0.38f;
    }

    // ---------------------------------------------------------------- needle
    out.needle.material(M.needle);
    out.needle.setColor(1, 1, 1, 1);
    out.needle.box({0, 0.025f, 0}, {0.006f, 0.055f, 0.004f}, false);
    out.needle.finish();

    out.driverEye = {0.37f, y0 + 1.13f, -0.38f};
    out.hoodCam = {0.0f, y0 + 1.02f, 0.75f};
}
