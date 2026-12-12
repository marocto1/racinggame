#pragma once
// GLSL ES 3.00 port of shaders_d3d11.h. Differences from the D3D version:
// matrices are row_major in the uniform blocks so `v * M` matches HLSL mul(v, M);
// clip-space z is remapped from [0,1] to [-1,1]; render-target uvs are not flipped.

static const char* kGlslCommon = R"GLSL(#version 300 es
precision highp float;
precision highp int;
precision highp sampler2DShadow;
#define MAX_LIGHTS 24
#define saturate(x) clamp(x, 0.0, 1.0)
struct LightData { vec4 posRange; vec4 colorOuter; vec4 dirInner; };
layout(std140, row_major) uniform Frame {
    mat4 viewProj;
    mat4 shadowViewProj;
    vec4 camPos; vec4 sunDir; vec4 sunColor; vec4 ambSky; vec4 ambGround;
    vec4 skyZenith; vec4 skyHorizon; vec4 fogColor;
    vec4 camRight; vec4 camUp; vec4 camFwd; vec4 screen; vec4 debugv; vec4 weather;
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
vec3 applyFog(vec3 col, vec3 wp) {
    vec3 v = wp - camPos.xyz;
    float dist = length(v);
    vec3 dir = v / max(dist, 1e-3);
    float f = 1.0 - exp(-dist * sunColor.w);
    float sd = pow(saturate(dot(dir, -sunDir.xyz)), 8.0);
    vec3 fc = fogColor.rgb + sunColor.rgb * 0.025 * sd;
    return mix(col, fc, f);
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
void main() { gl_Position = toClip((vec4(aPos, 1.0) * world) * shadowViewProj); }
)GLSL";

static const char* kFSShadow = R"GLSL(
out vec4 oColor;
void main() { oColor = vec4(1.0); }
)GLSL";

static const char* kFSMain = R"GLSL(
in vec3 vWP; in vec3 vN; in vec2 vUV; in vec4 vC;
uniform sampler2D texAlbedo;
uniform sampler2DShadow texShadow;
out vec4 oColor;

float shadowFactor(vec3 wp, vec3 n, float ndl) {
    if (ambGround.w < 0.5) return 1.0;
    float texel = ambSky.w;
    vec3 offs = n * (0.04 + 0.12 * (1.0 - ndl));
    vec4 sp = vec4(wp + offs, 1.0) * shadowViewProj;
    vec2 uv = sp.xy * 0.5 + 0.5;
    float z = sp.z - 0.0006;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) || z > 1.0) return 1.0;
    float s = 0.0;
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++)
            s += texture(texShadow, vec3(uv + vec2(x, y) * texel * 1.2, z));
    s /= 9.0;
    vec2 edge = saturate((abs(uv - 0.5) - 0.42) / 0.08);
    return mix(s, 1.0, max(edge.x, edge.y));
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
    if (debugv.x > 0.5) { oColor = vec4(sh, sh * 0.5 + 0.5 * ndl, ndl, 1.0); return; }
    oColor = vec4(col, 1.0);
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
out vec4 oColor;
void main() {
    vec3 d = normalize(vDir);
    vec3 col = skyColor(d, true);
    float sd = dot(d, -sunDir.xyz);
    col += sunColor.rgb * smoothstep(0.9993, 0.9997, sd) * 2.5;
    col = mix(col, fogColor.rgb, saturate(1.0 - abs(d.y) * 9.0) * saturate(sunColor.w * 600.0));
    oColor = vec4(col, 1.0);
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
    c *= 0.25 * sunDir.w;
    float l = max(c.r, max(c.g, c.b));
    float k = saturate((l - 0.8) / 1.2);
    oColor = vec4(c * k * k, 1.0);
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
static const char* kFSTonemap = R"GLSL(
in vec2 vUV;
uniform sampler2D texPost0;
uniform sampler2D texPost1;
out vec4 oColor;
vec3 aces(vec3 x) { return saturate((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14)); }
void main() {
    vec3 hdr = texture(texPost0, vUV).rgb;
    vec3 bloom = texture(texPost1, vUV).rgb;
    vec3 c = (hdr + bloom * fogColor.w * 8.0) * sunDir.w;
    c = aces(c);
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = mix(vec3(l), c, 1.06);
    vec2 v = vUV - 0.5;
    c *= 1.0 - dot(v, v) * 0.45;
    c = pow(saturate(c), vec3(1.0 / 2.2));
    float dither = (hash12(gl_FragCoord.xy) - 0.5) / 255.0;
    oColor = vec4(c + dither, 1.0);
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
