#pragma once
// Engine math. Y up, X right, Z forward (left-handed, as in Direct3D).
// Matrices are row-major and used with row vectors: v' = v * M.
#include <cmath>
#include <cstdint>

constexpr float PI = 3.14159265358979f;
constexpr float TAU = 6.28318530717959f;

inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline float signf(float v) { return v < 0 ? -1.0f : 1.0f; }
inline float saturate(float v) { return clampf(v, 0.0f, 1.0f); }
inline float smoothstepf(float a, float b, float x) {
    float t = saturate((x - a) / (b - a));
    return t * t * (3 - 2 * t);
}
inline float wrapAngle(float a) {
    while (a > PI) a -= TAU;
    while (a < -PI) a += TAU;
    return a;
}
// Frame-rate independent exponential approach factor.
inline float expApproach(float rate, float dt) { return 1.0f - std::exp(-rate * dt); }

struct Vec2 { float x = 0, y = 0; };

struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3() {}
    Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
};
inline Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 operator-(Vec3 a) { return {-a.x, -a.y, -a.z}; }
inline Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline Vec3 operator*(float s, Vec3 a) { return a * s; }
inline Vec3 operator/(Vec3 a, float s) { return a * (1.0f / s); }
inline Vec3& operator+=(Vec3& a, Vec3 b) { a = a + b; return a; }
inline Vec3& operator-=(Vec3& a, Vec3 b) { a = a - b; return a; }
inline Vec3& operator*=(Vec3& a, float s) { a = a * s; return a; }
inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline Vec3 mulc(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }
inline float length2(Vec3 a) { return dot(a, a); }
inline Vec3 normalize(Vec3 a) {
    float l = length(a);
    return l > 1e-9f ? a * (1.0f / l) : Vec3(0, 0, 0);
}
inline Vec3 lerp(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }
inline bool isFinite(Vec3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

struct Vec4 { float x = 0, y = 0, z = 0, w = 0; };

struct Quat {
    float x = 0, y = 0, z = 0, w = 1;
};
inline Quat operator*(Quat a, Quat b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
inline Quat normalize(Quat q) {
    float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (l < 1e-9f) return Quat{};
    return {q.x / l, q.y / l, q.z / l, q.w / l};
}
inline Quat quatAxisAngle(Vec3 axis, float a) {
    Vec3 n = normalize(axis);
    float s = std::sin(a * 0.5f);
    return {n.x * s, n.y * s, n.z * s, std::cos(a * 0.5f)};
}
inline Vec3 rotate(Quat q, Vec3 v) {
    Vec3 u{q.x, q.y, q.z};
    Vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}
inline Quat conjugate(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
inline Vec3 rotateInv(Quat q, Vec3 v) { return rotate(conjugate(q), v); }
// Integrate orientation by angular velocity w (world space) over dt.
inline Quat integrate(Quat q, Vec3 w, float dt) {
    Quat dq{w.x * dt * 0.5f, w.y * dt * 0.5f, w.z * dt * 0.5f, 0};
    Quat r = dq * q;
    return normalize(Quat{q.x + r.x, q.y + r.y, q.z + r.z, q.w + r.w});
}

struct Mat4 {
    float m[16];
};
inline Mat4 identity() { return {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}; }
inline Mat4 mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.m[i * 4 + k] * b.m[k * 4 + j];
            r.m[i * 4 + j] = s;
        }
    return r;
}
inline Vec3 transformPoint(const Mat4& M, Vec3 p) {
    return {p.x * M.m[0] + p.y * M.m[4] + p.z * M.m[8] + M.m[12],
            p.x * M.m[1] + p.y * M.m[5] + p.z * M.m[9] + M.m[13],
            p.x * M.m[2] + p.y * M.m[6] + p.z * M.m[10] + M.m[14]};
}
inline Vec3 transformDir(const Mat4& M, Vec3 p) {
    return {p.x * M.m[0] + p.y * M.m[4] + p.z * M.m[8],
            p.x * M.m[1] + p.y * M.m[5] + p.z * M.m[9],
            p.x * M.m[2] + p.y * M.m[6] + p.z * M.m[10]};
}
inline Mat4 translation(Vec3 t) {
    Mat4 r = identity();
    r.m[12] = t.x; r.m[13] = t.y; r.m[14] = t.z;
    return r;
}
inline Mat4 scaling(Vec3 s) {
    Mat4 r = identity();
    r.m[0] = s.x; r.m[5] = s.y; r.m[10] = s.z;
    return r;
}
// Rows are the images of the local X, Y, Z axes.
inline Mat4 fromBasis(Vec3 x, Vec3 y, Vec3 z, Vec3 t) {
    return {{x.x, x.y, x.z, 0, y.x, y.y, y.z, 0, z.x, z.y, z.z, 0, t.x, t.y, t.z, 1}};
}
inline Mat4 fromQuat(Quat q, Vec3 t) {
    return fromBasis(rotate(q, {1, 0, 0}), rotate(q, {0, 1, 0}), rotate(q, {0, 0, 1}), t);
}
inline Mat4 rotationX(float a) {
    float c = std::cos(a), s = std::sin(a);
    return fromBasis({1, 0, 0}, {0, c, s}, {0, -s, c}, {0, 0, 0});
}
inline Mat4 rotationY(float a) {
    float c = std::cos(a), s = std::sin(a);
    return fromBasis({c, 0, -s}, {0, 1, 0}, {s, 0, c}, {0, 0, 0});
}
inline Mat4 rotationZ(float a) {
    float c = std::cos(a), s = std::sin(a);
    return fromBasis({c, s, 0}, {-s, c, 0}, {0, 0, 1}, {0, 0, 0});
}
inline Mat4 lookAtLH(Vec3 eye, Vec3 at, Vec3 up) {
    Vec3 z = normalize(at - eye);
    Vec3 x = normalize(cross(up, z));
    Vec3 y = cross(z, x);
    return {{x.x, y.x, z.x, 0, x.y, y.y, z.y, 0, x.z, y.z, z.z, 0, -dot(x, eye), -dot(y, eye), -dot(z, eye), 1}};
}
inline Mat4 perspectiveLH(float fovY, float aspect, float zn, float zf) {
    float ys = 1.0f / std::tan(fovY * 0.5f), xs = ys / aspect, q = zf / (zf - zn);
    return {{xs, 0, 0, 0, 0, ys, 0, 0, 0, 0, q, 1, 0, 0, -zn * q, 0}};
}
inline Mat4 orthoLH(float w, float h, float zn, float zf) {
    return {{2 / w, 0, 0, 0, 0, 2 / h, 0, 0, 0, 0, 1 / (zf - zn), 0, 0, 0, -zn / (zf - zn), 1}};
}

// Small deterministic RNG (xorshift).
struct Rng {
    uint32_t s;
    explicit Rng(uint32_t seed = 1) : s(seed ? seed : 1) {}
    uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float f() { return (next() & 0xFFFFFF) / 16777216.0f; }
    float range(float a, float b) { return a + (b - a) * f(); }
};

// Smooth value noise in 2D, for terrain and textures.
inline float hash2(int x, int y) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xFFFFFF) / 16777216.0f;
}
inline float valueNoise(float x, float y) {
    int xi = (int)std::floor(x), yi = (int)std::floor(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    float a = hash2(xi, yi), b = hash2(xi + 1, yi), c = hash2(xi, yi + 1), d = hash2(xi + 1, yi + 1);
    return lerpf(lerpf(a, b, fx), lerpf(c, d, fx), fy);
}
inline float fbm(float x, float y, int oct) {
    float s = 0, a = 0.5f, norm = 0;
    for (int i = 0; i < oct; i++) {
        s += valueNoise(x, y) * a;
        norm += a;
        x *= 2.03f; y *= 2.03f; a *= 0.5f;
    }
    return s / norm;
}
