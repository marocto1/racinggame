#pragma once
// GLSL ES 3.00 port of shaders_d3d11.h. Differences from the D3D version:
// matrices are row_major in the uniform blocks so `v * M` matches HLSL mul(v, M);
// clip-space z is remapped from [0,1] to [-1,1]; render-target uvs are not flipped.

static const char* kGlslCommon = R"GLSL(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2DShadow;
#define MAX_LIGHTS 48
#define saturate(x) clamp(x, 0.0, 1.0)
struct LightData { vec4 posRange; vec4 colorOuter; vec4 dirInner; };
layout(std140, row_major) uniform Frame {
    mat4 viewProj;
    mat4 shadowVP[3];        // cascaded sun shadows (near, mid, far)
    vec4 camPos; vec4 sunDir; vec4 sunColor; vec4 ambSky; vec4 ambGround;
    vec4 skyZenith; vec4 skyHorizon; vec4 fogColor;
    vec4 camRight; vec4 camUp; vec4 camFwd; vec4 screen; vec4 debugv; vec4 weather;
    vec4 cascade;            // xyz = world size of a shadow texel per cascade, w = 1 / atlas size
    vec4 grade0;             // rgb = shadow tint (lift), a = saturation
    vec4 grade1;             // rgb = highlight tint (gain), a = contrast
    vec4 post0;              // x = vignette, y = chromatic aberration, z = film grain, w = speed blur
    vec4 post1;              // x = SSR strength, y = light scattering, z = height fog density, w = height fog falloff
    LightData lights[MAX_LIGHTS];
};
layout(std140, row_major) uniform Object { mat4 world; vec4 albedo; vec4 emissive; vec4 params; vec4 tint; };
layout(std140) uniform Post { vec4 postParams; };

float hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}
float vnoise(vec2 p) {
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash12(i), b = hash12(i + vec2(1, 0)), c = hash12(i + vec2(0, 1)), d = hash12(i + vec2(1, 1));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
float fbm(vec2 p) {
    float s = 0.0, a = 0.5;
    for (int i = 0; i < 5; i++) { s += vnoise(p) * a; p = p * 2.03 + 17.1; a *= 0.5; }
    return s;
}
vec3 skyColor(vec3 d, bool detail) {
    float h = d.y;
    vec3 col = mix(skyHorizon.rgb, skyZenith.rgb, pow(saturate(h), 0.5));
    col = mix(col, skyHorizon.rgb * 0.55 + ambGround.rgb * 0.25, saturate(-h * 3.0));
    float sd = saturate(dot(d, -sunDir.xyz));
    col += sunColor.rgb * (pow(sd, 5.0) * 0.02 + pow(sd, 48.0) * 0.07);
    if (detail && h > 0.0) {
        vec2 uv = d.xz / (h + 0.08) * 0.9 + camPos.w * 0.004;
        float c = fbm(uv * 1.3);
        float cover = skyZenith.w;
        c = smoothstep(1.0 - cover - 0.15, 1.0 - cover + 0.45, c);
        vec3 lit = skyHorizon.rgb * 1.05 + sunColor.rgb * 0.025 * (0.5 + 0.5 * sd);
        vec3 shade = mix(skyHorizon.rgb, ambGround.rgb, 0.35) * 0.82;
        vec3 cloud = mix(lit, shade, saturate(c * 1.2 - 0.2));
        col = mix(col, cloud, c * saturate(h * 5.0) * 0.92);
        float stars = step(0.9975, hash12(floor(d.xz / (h + 0.3) * 260.0)));
        col += stars * skyHorizon.w * saturate(h * 4.0) * (1.0 - c);
    }
    return col;
}
// Exponential distance fog plus an analytic height-fog layer that hugs the ground
// (streets at night get a thin haze that lamps and headlights light up).
float fogAmount(vec3 wp, out vec3 dir) {
    vec3 v = wp - camPos.xyz;
    float dist = length(v);
    dir = v / max(dist, 1e-3);
    float k = post1.w;
    float hf = 0.0;
    if (post1.z > 0.0) {
        float dy = v.y;
        float e0 = exp(-k * max(camPos.y, 0.0));
        float lineK = abs(dy) > 0.01 ? (1.0 - exp(-k * dy)) / (k * dy) : 1.0;
        hf = post1.z * e0 * lineK * dist;
    }
    return 1.0 - exp(-dist * sunColor.w - hf);
}
vec3 applyFog(vec3 col, vec3 wp) {
    vec3 dir;
    float f = fogAmount(wp, dir);
    float sd = pow(saturate(dot(dir, -sunDir.xyz)), 8.0);
    vec3 fc = fogColor.rgb + sunColor.rgb * 0.025 * sd;
    return mix(col, fc, f);
}
// Light scattered toward the eye by haze/rain along the view ray (0..tmax):
// for each light, the integral of 1/(h^2 + s^2) along the ray, done analytically.
vec3 lightScatter(vec3 ro, vec3 rd, float tmax) {
    vec3 acc = vec3(0.0);
    if (post1.y <= 0.0) return acc;
    int count = int(camFwd.w);
    for (int k = 0; k < MAX_LIGHTS; k++) {
        if (k >= count) break;
        vec3 oc = lights[k].posRange.xyz - ro;
        float r = lights[k].posRange.w;
        float tc = dot(oc, rd);
        float h2 = max(dot(oc, oc) - tc * tc, 0.09);
        if (h2 > r * r) continue;
        float h = sqrt(h2);
        float I = (atan((tmax - tc) / h) - atan(-tc / h)) / h;
        float fade = 1.0 - h / r;
        float outer = lights[k].colorOuter.w;
        if (outer > -1.5) {
            vec3 p = ro + rd * clamp(tc, 0.0, tmax) - lights[k].posRange.xyz;
            float cone = smoothstep(outer, lights[k].dirInner.w, dot(normalize(p), lights[k].dirInner.xyz));
            fade *= 0.12 + 0.88 * cone;
        }
        acc += lights[k].colorOuter.rgb * (I * fade * fade);
    }
    return acc * post1.y;
}
vec2 octWrap(vec2 v) { return (1.0 - abs(v.yx)) * vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0); }
vec2 octEncode(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 e = n.z >= 0.0 ? n.xy : octWrap(n.xy);
    return e * 0.5 + 0.5;
}
vec3 octDecode(vec2 e) {
    e = e * 2.0 - 1.0;
    vec3 n = vec3(e.x, e.y, 1.0 - abs(e.x) - abs(e.y));
    float t = saturate(-n.z);
    n.x += n.x >= 0.0 ? -t : t;
    n.y += n.y >= 0.0 ? -t : t;
    return normalize(n);
}
vec4 toClip(vec4 p) { p.z = p.z * 2.0 - p.w; return p; }
)GLSL";

// ------------------------------------------------------------------ mesh
static const char* kVSMain = R"GLSL(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in vec4 aColor;
out vec3 vWP; out vec3 vN; out vec2 vUV; out vec4 vC;
void main() {
    vec4 wp = vec4(aPos, 1.0) * world;
    gl_Position = toClip(wp * viewProj);
    vWP = wp.xyz;
    vN = aNormal * mat3(world);
    vUV = aUV;
    vC = aColor;
}
)GLSL";

static const char* kVSShadow = R"GLSL(
layout(location = 0) in vec3 aPos;
uniform int cascadeIndex;
void main() { gl_Position = toClip((vec4(aPos, 1.0) * world) * shadowVP[cascadeIndex]); }
)GLSL";

static const char* kFSShadow = R"GLSL(
out vec4 oColor;
void main() { oColor = vec4(1.0); }
)GLSL";

static const char* kFSMain = R"GLSL(
in vec3 vWP; in vec3 vN; in vec2 vUV; in vec4 vC;
uniform sampler2D texAlbedo;
uniform sampler2DShadow texShadow;
layout(location = 0) out vec4 oColor;   // rgb = HDR colour, a = linear view depth (metres)
layout(location = 1) out vec4 oGbuf;    // rg = normal (octahedral), b = SSR weight, a = roughness

// Three cascades packed in a 2x2 atlas; the first one that contains the point wins.
float shadowFactor(vec3 wp, vec3 n, float ndl) {
    if (ambGround.w < 0.5) return 1.0;
    for (int c = 0; c < 3; c++) {
        float wt = cascade[c];
        vec3 offs = n * wt * (1.2 + 2.2 * (1.0 - ndl));
        vec4 sp = vec4(wp + offs, 1.0) * shadowVP[c];
        vec2 uv = sp.xy * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.015))) || any(greaterThan(uv, vec2(0.985))) || sp.z > 1.0 || sp.z < 0.0) continue;
        vec2 auv = uv * 0.5 + vec2(float(c - (c / 2) * 2), float(c / 2)) * 0.5;
        float z = sp.z - 0.00025 * float(c + 1);
        float t = cascade.w;
        float s = 0.0;
        for (int y = -1; y <= 1; y++)
            for (int x = -1; x <= 1; x++)
                s += texture(texShadow, vec3(auv + vec2(x, y) * t * 1.25, z));
        s /= 9.0;
        if (c == 2) {
            vec2 edge = saturate((abs(uv - 0.5) - 0.40) / 0.085);
            s = mix(s, 1.0, max(edge.x, edge.y));
        }
        return s;
    }
    return 1.0;
}
float D_GGX(float ndh, float a) { float a2 = a * a; float d = ndh * ndh * (a2 - 1.0) + 1.0; return a2 / (3.14159 * d * d + 1e-5); }
float V_Smith(float ndv, float ndl, float a) { float k = a * 0.5; return 0.25 / ((ndv * (1.0 - k) + k) * (ndl * (1.0 - k) + k) + 1e-5); }
vec3 F_Schlick(vec3 f0, float c) { return f0 + (1.0 - f0) * pow(1.0 - c, 5.0); }
vec3 shadeLight(vec3 L, vec3 radiance, vec3 N, vec3 V, vec3 diff, vec3 f0, float a) {
    float ndl = saturate(dot(N, L));
    if (ndl <= 0.0) return vec3(0.0);
    vec3 H = normalize(L + V);
    float ndv = saturate(dot(N, V)) + 1e-3;
    vec3 F = F_Schlick(f0, saturate(dot(H, V)));
    vec3 spec = D_GGX(saturate(dot(N, H)), a) * V_Smith(ndv, ndl, a) * F;
    return (diff * (1.0 - F) + spec) * radiance * ndl;
}
// Expanding rain-drop rings in puddles: returns a normal offset in xz.
vec2 ripples(vec2 p, float t) {
    vec2 acc = vec2(0.0);
    for (int k = 0; k < 2; k++) {
        vec2 q = p * (1.6 + float(k) * 0.9) + float(k) * 7.3;
        vec2 cell = floor(q), f = fract(q) - 0.5;
        float h = hash12(cell + float(k) * 13.1);
        vec2 o = vec2(hash12(cell + 3.7), hash12(cell + 9.2)) - 0.5;
        vec2 d = f - o * 0.6;
        float r = length(d);
        float ph = fract(t * 0.9 + h);
        float ring = sin((r - ph * 0.55) * 60.0) * saturate(1.0 - abs(r - ph * 0.55) * 14.0) * (1.0 - ph);
        acc += d / max(r, 1e-3) * ring;
    }
    return acc;
}

void main() {
    vec3 base = albedo.rgb * tint.rgb * vC.rgb;
    vec3 texc = vec3(1.0);
    if (params.z > 0.5) { texc = texture(texAlbedo, vUV * params.y).rgb; base *= texc; }
    float rough = clamp(albedo.a, 0.04, 1.0);
    float metal = emissive.a;
    float ao = vC.a;
    vec3 N = normalize(vN);
    if (!gl_FrontFacing) N = -N;
    vec3 V = normalize(camPos.xyz - vWP);
    float up = saturate(N.y);

    float sn = vnoise(vWP.xz * 0.35) * 0.55 + vnoise(vWP.xz * 2.3) * 0.45;
    float snowAmt = weather.y * params.w * smoothstep(0.45, 0.8, up) * smoothstep(0.3, 0.6, sn + weather.y * 0.35);
    base = mix(base, vec3(0.82, 0.86, 0.92), snowAmt);
    rough = mix(rough, 0.55, snowAmt);
    metal *= 1.0 - snowAmt;
    float puddle = smoothstep(0.6, 0.76, vnoise(vWP.xz * 0.11) * 0.7 + vnoise(vWP.xz * 0.7) * 0.3) * step(0.92, up) * saturate(params.w * 3.0);
    float wet = weather.x * (1.0 - snowAmt);
    base *= mix(1.0, 0.6, wet * (1.0 - metal) * (0.4 + 0.6 * up));
    rough = mix(rough, mix(0.2, 0.03, puddle), wet * saturate(0.35 + up));
    float wetRefl = wet * (0.35 + 0.65 * puddle) * up;
    if (weather.z > 0.5 && weather.z < 1.5 && puddle * wet > 0.05) {
        vec2 rp = ripples(vWP.xz, camPos.w) * (0.12 * weather.w * puddle * wet);
        N = normalize(N + vec3(rp.x, 0.0, rp.y));
    }

    float a = rough * rough;
    vec3 f0 = mix(vec3(0.04), base, metal);
    vec3 diff = base * (1.0 - metal) / 3.14159;

    vec3 L = -sunDir.xyz;
    float ndl = saturate(dot(N, L));
    float sh = shadowFactor(vWP, N, ndl);
    vec3 col = shadeLight(L, sunColor.rgb * sh, N, V, diff, f0, a);
    vec3 amb = mix(ambGround.rgb, ambSky.rgb, N.y * 0.5 + 0.5);
    col += base * (1.0 - metal) * amb * ao;

    float ndv = saturate(dot(N, V));
    vec3 R = reflect(-V, N);
    R.y = max(R.y, -0.2);
    vec3 env = mix(skyColor(normalize(R), false), amb, saturate(rough * 1.3));
    vec3 Fe = f0 + (max(vec3(1.0 - rough), f0) - f0) * pow(1.0 - ndv, 5.0);
    float reflAmount = saturate(params.x + metal + wetRefl);
    col += env * Fe * ao * (0.25 + 0.75 * reflAmount) * mix(1.0, sh * 0.7 + 0.3, saturate(N.y));

    int count = int(camFwd.w);
    for (int k = 0; k < MAX_LIGHTS; k++) {
        if (k >= count) break;
        vec3 lv = lights[k].posRange.xyz - vWP;
        float d2 = dot(lv, lv);
        float r = lights[k].posRange.w;
        if (d2 > r * r) continue;
        float d = sqrt(d2);
        vec3 Ld = lv / d;
        float att = saturate(1.0 - d2 / (r * r));
        att = att * att / (1.0 + d2 * 0.05);
        float outer = lights[k].colorOuter.w;
        if (outer > -1.5) att *= smoothstep(outer, lights[k].dirInner.w, dot(-Ld, lights[k].dirInner.xyz));
        col += shadeLight(Ld, lights[k].colorOuter.rgb * att, N, V, diff, f0, max(a, 0.05));
    }
    vec3 em = emissive.rgb;
    if (params.z > 1.5) {  // lamps painted in the texture: glow only on the lens, in its colour
        float lens = params.z > 2.5 ? saturate(dot(texc, vec3(0.3, 0.59, 0.11)) * 1.8 - 0.35)
                                    : saturate((texc.r - max(texc.g, texc.b)) * 3.0);
        em *= texc * lens * 2.2;
    }
    col += em;
    col = applyFog(col, vWP);
    float dist = length(vWP - camPos.xyz);
    col += lightScatter(camPos.xyz, -V, dist);
    float viewZ = dot(vWP - camPos.xyz, camFwd.xyz);
    float Fl = dot(Fe, vec3(0.333));
    float ssrW = post1.x * saturate(reflAmount) * Fl * (1.0 - rough) * (1.0 - rough) * ao;
    oGbuf = vec4(octEncode(N), saturate(ssrW * 2.0), rough);
    if (debugv.x > 0.5) { oColor = vec4(sh, sh * 0.5 + 0.5 * ndl, ndl, viewZ); return; }
    oColor = vec4(col, viewZ);
}
)GLSL";

// ------------------------------------------------------------------ sky
static const char* kVSSky = R"GLSL(
out vec3 vDir;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    gl_Position = vec4(p, 1.0, 1.0);
    vDir = camFwd.xyz + p.x * camRight.xyz + p.y * camUp.xyz;
}
)GLSL";
static const char* kFSSky = R"GLSL(
in vec3 vDir;
layout(location = 0) out vec4 oColor;
layout(location = 1) out vec4 oGbuf;
void main() {
    vec3 d = normalize(vDir);
    vec3 col = skyColor(d, true);
    float sd = dot(d, -sunDir.xyz);
    col += sunColor.rgb * smoothstep(0.9993, 0.9997, sd) * 2.5;
    col = mix(col, fogColor.rgb, saturate(1.0 - abs(d.y) * 9.0) * saturate(sunColor.w * 600.0));
    col += lightScatter(camPos.xyz, d, 400.0);
    oColor = vec4(col, 30000.0);
    oGbuf = vec4(0.5, 0.5, 0.0, 1.0);
}
)GLSL";

// ------------------------------------------------------------------ particles
static const char* kVSParticle = R"GLSL(
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aColor;
out vec3 vWP; out vec2 vUV; out vec4 vC;
void main() { gl_Position = toClip(vec4(aPos, 1.0) * viewProj); vWP = aPos; vUV = aUV; vC = aColor; }
)GLSL";
static const char* kFSParticle = R"GLSL(
in vec3 vWP; in vec2 vUV; in vec4 vC;
out vec4 oColor;
void main() {
    vec2 q = vUV * 2.0 - 1.0;
    float r2 = dot(q, q);
    if (r2 > 1.0) discard;
    float n = vnoise(vUV * 5.0 + vC.rg * 40.0);
    float alpha = pow(1.0 - r2, 1.6) * (0.6 + 0.4 * n) * vC.a;
    vec3 light = ambSky.rgb * 0.9 + sunColor.rgb * 0.1 + ambGround.rgb * 0.3;
    oColor = vec4(applyFog(vC.rgb * light, vWP), alpha);
}
)GLSL";

// ------------------------------------------------------------------ precipitation
static const char* kVSPrecip = R"GLSL(
out vec2 vUV; out vec3 vWP; out float vAlpha;
void main() {
    int q = gl_VertexID / 4, c = gl_VertexID % 4;
    float fq = float(q);
    vec3 h = vec3(hash12(vec2(fq, 1.7)), hash12(vec2(fq * 1.37, 9.1)), hash12(vec2(fq * 0.73, 4.3)));
    bool snow = weather.z > 1.5;
    float box = snow ? 28.0 : 22.0;
    float t = camPos.w;
    float fall = snow ? 1.3 + h.x * 0.6 : 10.0 + h.y * 3.0;
    vec3 wind = snow ? vec3(0.5, 0, 0.2) : vec3(1.2, 0, 0.5);
    vec3 p = h * box + vec3(wind.x, -fall, wind.z) * t;
    if (snow) p += vec3(sin(t * 0.9 + h.x * 31.0), 0, cos(t * 0.7 + h.z * 17.0)) * 0.35;
    p = camPos.xyz + (fract((p - camPos.xyz) / box + 0.5) - 0.5) * box;
    vec2 k = vec2((c == 2 || c == 3) ? 1.0 : -1.0, (c == 1 || c == 2) ? 1.0 : -1.0);
    vec3 toCam = camPos.xyz - p;
    float dist = length(toCam);
    if (snow) {
        float size = 0.022 + h.z * 0.02;
        p += (normalize(camRight.xyz) * k.x + normalize(camUp.xyz) * k.y) * size;
    } else {
        vec3 vel = normalize(vec3(wind.x, -fall, wind.z));
        vec3 side = normalize(cross(vel, toCam / max(dist, 1e-3)));
        p += side * k.x * 0.009 + vel * k.y * 0.38;
    }
    gl_Position = toClip(vec4(p, 1.0) * viewProj);
    vWP = p;
    vUV = k * 0.5 + 0.5;
    vAlpha = smoothstep(0.9, 2.2, dist) * (1.0 - smoothstep(box * 0.32, box * 0.5, dist));
}
)GLSL";
static const char* kFSPrecip = R"GLSL(
in vec2 vUV; in vec3 vWP; in float vAlpha;
out vec4 oColor;
void main() {
    bool snow = weather.z > 1.5;
    vec3 light = ambSky.rgb * 1.6 + sunColor.rgb * 0.06 + ambGround.rgb * 0.4;
    float a; vec3 col;
    if (snow) {
        vec2 q = vUV * 2.0 - 1.0;
        float r2 = dot(q, q);
        if (r2 > 1.0) discard;
        a = (1.0 - r2) * 0.9;
        col = vec3(0.95, 0.96, 1.0) * light * 1.4;
    } else {
        a = (1.0 - abs(vUV.x * 2.0 - 1.0)) * smoothstep(0.0, 0.3, vUV.y) * 0.22;
        col = vec3(0.75, 0.8, 0.88) * light * 1.2 + 0.03;
    }
    oColor = vec4(applyFog(col, vWP), a * vAlpha);
}
)GLSL";

// ------------------------------------------------------------------ post
static const char* kVSFull = R"GLSL(
out vec2 vUV;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
    vUV = p;
}
)GLSL";
static const char* kFSBright = R"GLSL(
in vec2 vUV;
uniform sampler2D texPost0;
out vec4 oColor;
void main() {
    vec2 t = postParams.zw;
    vec3 c = texture(texPost0, vUV + t * vec2(-1, -1)).rgb + texture(texPost0, vUV + t * vec2(1, -1)).rgb +
             texture(texPost0, vUV + t * vec2(-1, 1)).rgb + texture(texPost0, vUV + t * vec2(1, 1)).rgb;
    c = min(c * 0.25 * sunDir.w, vec3(60.0));
    float l = max(c.r, max(c.g, c.b));
    float k = saturate((l - 0.7) / 1.3);
    oColor = vec4(c * k * k, 1.0);
}
)GLSL";
// 4-tap box downsample (next bloom level).
static const char* kFSDown = R"GLSL(
in vec2 vUV;
uniform sampler2D texPost0;
out vec4 oColor;
void main() {
    vec2 t = postParams.zw;
    vec3 c = texture(texPost0, vUV + t * vec2(-1, -1)).rgb + texture(texPost0, vUV + t * vec2(1, -1)).rgb +
             texture(texPost0, vUV + t * vec2(-1, 1)).rgb + texture(texPost0, vUV + t * vec2(1, 1)).rgb;
    oColor = vec4(c * 0.25, 1.0);
}
)GLSL";
static const char* kFSBlur = R"GLSL(
in vec2 vUV;
uniform sampler2D texPost0;
uniform vec2 blurDir;
out vec4 oColor;
void main() {
    float w[5] = float[5](0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216);
    vec2 dir = blurDir * postParams.zw * 1.5;
    vec3 c = texture(texPost0, vUV).rgb * w[0];
    for (int k = 1; k < 5; k++) {
        c += texture(texPost0, vUV + dir * float(k)).rgb * w[k];
        c += texture(texPost0, vUV - dir * float(k)).rgb * w[k];
    }
    oColor = vec4(c, 1.0);
}
)GLSL";
// Screen-space reflections at half resolution: march the reflected ray against
// the linear depth kept in the HDR target's alpha.
static const char* kFSSSR = R"GLSL(
in vec2 vUV;
uniform sampler2D texPost0;   // HDR colour, a = view depth
uniform sampler2D texPost1;   // normal / SSR weight / roughness
out vec4 oColor;
void main() {
    vec4 g = texture(texPost1, vUV);
    float w = g.b;
    float z = textureLod(texPost0, vUV, 0.0).a;
    if (w < 0.01 || z > 2000.0) { oColor = vec4(0.0); return; }
    vec2 ndc = vUV * 2.0 - 1.0;
    vec3 ray = camFwd.xyz + ndc.x * camRight.xyz + ndc.y * camUp.xyz;
    vec3 P = camPos.xyz + ray * z;
    vec3 N = octDecode(g.rg);
    vec3 V = normalize(P - camPos.xyz);
    vec3 R = reflect(V, N);
    float jit = hash12(gl_FragCoord.xy + fract(camPos.w * 7.0) * 113.0);
    P += N * (0.03 + z * 0.002);
    float t = 0.25 + jit * 0.5, prevT = 0.0;
    bool hit = false;
    vec2 huv = vec2(0.0);
    for (int i = 0; i < 30; i++) {
        vec3 Q = P + R * t;
        vec4 c = vec4(Q, 1.0) * viewProj;
        if (c.w < 0.05) break;
        vec2 uv = c.xy / c.w * 0.5 + 0.5;
        if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) break;
        float sz = textureLod(texPost0, uv, 0.0).a;
        float qz = dot(Q - camPos.xyz, camFwd.xyz);
        float d = qz - sz;
        if (d > 0.0 && d < max(0.35, (t - prevT) * 1.6)) {
            float lo = prevT, hi = t;
            for (int b = 0; b < 5; b++) {
                float m = (lo + hi) * 0.5;
                vec3 Qm = P + R * m;
                vec4 cm = vec4(Qm, 1.0) * viewProj;
                vec2 um = cm.xy / cm.w * 0.5 + 0.5;
                if (dot(Qm - camPos.xyz, camFwd.xyz) > textureLod(texPost0, um, 0.0).a) hi = m; else lo = m;
            }
            vec4 ch = vec4(P + R * hi, 1.0) * viewProj;
            huv = ch.xy / ch.w * 0.5 + 0.5;
            t = hi;
            hit = true;
            break;
        }
        prevT = t;
        t = t * 1.16 + 0.2;
        if (t > 150.0) break;
    }
    if (!hit) { oColor = vec4(0.0); return; }
    vec3 col = min(textureLod(texPost0, huv, 0.0).rgb, vec3(30.0));
    vec2 e = smoothstep(vec2(0.0), vec2(0.1), huv) * smoothstep(vec2(0.0), vec2(0.1), 1.0 - huv);
    float fade = e.x * e.y * (1.0 - smoothstep(70.0, 150.0, t));
    float dayDamp = saturate(1.15 - dot(skyHorizon.rgb, vec3(0.33)) * 0.9);
    oColor = vec4(col * (w * fade * dayDamp), 1.0);
}
)GLSL";
// Adds the (blurred, half resolution) reflections to the scene.
static const char* kFSCombine = R"GLSL(
in vec2 vUV;
uniform sampler2D texPost0;
uniform sampler2D texPost1;
out vec4 oColor;
void main() {
    vec4 h = texture(texPost0, vUV);
    oColor = vec4(h.rgb + texture(texPost1, vUV).rgb, h.a);
}
)GLSL";
static const char* kFSTonemap = R"GLSL(
in vec2 vUV;
uniform sampler2D texPost0;
uniform sampler2D texPost1;
uniform sampler2D texPost2;
out vec4 oColor;
vec3 aces(vec3 x) { return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14)); }
void main() {
    vec2 uv = vUV;
    vec2 dc = uv - 0.5;
    float r2 = dot(dc, dc);
    // speed blur toward the centre of the screen, and lens fringing at the edges
    vec3 hdr;
    float ca = post0.y * r2;
    if (post0.w > 0.001) {
        hdr = vec3(0.0);
        float j = hash12(gl_FragCoord.xy) * 0.9;
        for (int k = 0; k < 8; k++) {
            vec2 o = dc * (post0.w * 0.06 * (float(k) + j) / 8.0) * smoothstep(0.02, 0.18, r2);
            vec2 u = uv - o;
            hdr += vec3(texture(texPost0, u + dc * ca).r, texture(texPost0, u).g, texture(texPost0, u - dc * ca).b);
        }
        hdr /= 8.0;
    } else {
        hdr = vec3(texture(texPost0, uv + dc * ca).r, texture(texPost0, uv).g, texture(texPost0, uv - dc * ca).b);
    }
    vec3 bloom = texture(texPost1, uv).rgb * 0.6 + texture(texPost2, uv).rgb * 0.9;
    vec3 c = (hdr + bloom * fogColor.w * 8.0) * sunDir.w;
    c = aces(c);
    c = pow(saturate(c), vec3(1.0 / 2.2));
    // grading: lift / gain tints, contrast around mid grey, saturation
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = c * mix(grade0.rgb, grade1.rgb, smoothstep(0.05, 0.75, l));
    c = (c - 0.5) * grade1.a + 0.5;
    l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = mix(vec3(l), c, grade0.a);
    c *= 1.0 - r2 * post0.x;
    float n = hash12(gl_FragCoord.xy + fract(camPos.w * 13.7) * 91.0) - 0.5;
    c += n * post0.z * (1.0 - l * 0.6);
    float dither = (hash12(gl_FragCoord.xy * 1.37) - 0.5) / 255.0;
    oColor = vec4(saturate(c) + dither, 1.0);
}
)GLSL";

// ------------------------------------------------------------------ UI
static const char* kVSUI = R"GLSL(
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aColor;
out vec2 vUV; out vec4 vC;
void main() {
    gl_Position = vec4(aPos.x * screen.z * 2.0 - 1.0, 1.0 - aPos.y * screen.w * 2.0, 0.0, 1.0);
    vUV = aUV; vC = aColor;
}
)GLSL";
static const char* kFSUI = R"GLSL(
in vec2 vUV; in vec4 vC;
uniform sampler2D texFont;
out vec4 oColor;
void main() { oColor = vec4(vC.rgb, vC.a * texture(texFont, vUV).r); }
)GLSL";
