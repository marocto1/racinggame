#pragma once
// HLSL for the Direct3D 11 backend, compiled at start-up with D3DCompile.
// All lighting is in linear HDR; the tonemap pass writes gamma-corrected output.

static const char* kShaderSource = R"HLSL(
#define MAX_LIGHTS 24
struct LightData { float4 posRange; float4 colorOuter; float4 dirInner; };

cbuffer Frame : register(b0) {
    row_major float4x4 viewProj;
    row_major float4x4 shadowViewProj;
    float4 camPos;      // w = time
    float4 sunDir;      // w = exposure
    float4 sunColor;    // w = fog density
    float4 ambSky;      // w = shadow texel size
    float4 ambGround;   // w = shadow enabled
    float4 skyZenith;   // w = cloud cover
    float4 skyHorizon;  // w = star brightness
    float4 fogColor;    // w = bloom strength
    float4 camRight;    // scaled by tan(fovX/2)
    float4 camUp;       // scaled by tan(fovY/2)
    float4 camFwd;      // w = light count
    float4 screen;      // xy = size, zw = 1/size
    float4 debug;       // x = debug view (1 = shadow factor)
    float4 weather;     // x = wetness, y = snow cover, z = precipitation (1 rain, 2 snow), w = intensity
    LightData lights[MAX_LIGHTS];
};

cbuffer Object : register(b1) {
    row_major float4x4 world;
    float4 albedo;      // a = roughness
    float4 emissive;    // a = metallic
    float4 params;      // x = reflect, y = uv scale, z = has texture, w = snow/puddle acceptance
    float4 tint;
};

Texture2D texAlbedo : register(t0);
Texture2D<float> texShadow : register(t1);
SamplerState smpWrap : register(s0);
SamplerComparisonState smpShadow : register(s1);
SamplerState smpClamp : register(s2);

// ------------------------------------------------------------------ noise
float hash12(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}
float vnoise(float2 p) {
    float2 i = floor(p), f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash12(i), b = hash12(i + float2(1, 0)), c = hash12(i + float2(0, 1)), d = hash12(i + float2(1, 1));
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}
float fbm(float2 p) {
    float s = 0.0, a = 0.5;
    for (int i = 0; i < 5; i++) { s += vnoise(p) * a; p = p * 2.03 + 17.1; a *= 0.5; }
    return s;
}

// ------------------------------------------------------------------ sky
float3 skyColor(float3 d, bool detail) {
    float h = d.y;
    float3 col = lerp(skyHorizon.rgb, skyZenith.rgb, pow(saturate(h), 0.5));
    col = lerp(col, skyHorizon.rgb * 0.55 + ambGround.rgb * 0.25, saturate(-h * 3.0));
    float sd = saturate(dot(d, -sunDir.xyz));
    col += sunColor.rgb * (pow(sd, 5.0) * 0.02 + pow(sd, 48.0) * 0.07);
    if (detail && h > 0.0) {
        float2 uv = d.xz / (h + 0.08) * 0.9 + camPos.w * 0.004;
        float c = fbm(uv * 1.3);
        float cover = skyZenith.w;
        c = smoothstep(1.0 - cover - 0.15, 1.0 - cover + 0.45, c);
        float3 lit = skyHorizon.rgb * 1.05 + sunColor.rgb * 0.025 * (0.5 + 0.5 * sd);
        float3 shade = lerp(skyHorizon.rgb, ambGround.rgb, 0.35) * 0.82;
        float3 cloud = lerp(lit, shade, saturate(c * 1.2 - 0.2));
        col = lerp(col, cloud, c * saturate(h * 5.0) * 0.92);
        float stars = step(0.9975, hash12(floor(d.xz / (h + 0.3) * 260.0)));
        col += stars * skyHorizon.w * saturate(h * 4.0) * (1.0 - c);
    }
    return col;
}

float3 applyFog(float3 col, float3 wp) {
    float3 v = wp - camPos.xyz;
    float dist = length(v);
    float3 dir = v / max(dist, 1e-3);
    float f = 1.0 - exp(-dist * sunColor.w);
    float sd = pow(saturate(dot(dir, -sunDir.xyz)), 8.0);
    float3 fc = fogColor.rgb + sunColor.rgb * 0.025 * sd;
    return lerp(col, fc, f);
}

// ------------------------------------------------------------------ mesh
struct VSIn  { float3 p : POSITION; float3 n : NORMAL; float2 uv : TEXCOORD0; float4 c : COLOR0; };
struct VSOut {
    float4 pos : SV_POSITION;
    float3 wp : TEXCOORD0;
    float3 n : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float4 c : COLOR0;
};

VSOut VSMain(VSIn i) {
    VSOut o;
    float4 wp = mul(float4(i.p, 1.0), world);
    o.pos = mul(wp, viewProj);
    o.wp = wp.xyz;
    o.n = mul(i.n, (float3x3)world);
    o.uv = i.uv;
    o.c = i.c;
    return o;
}

float4 VSShadow(VSIn i) : SV_POSITION {
    float4 wp = mul(float4(i.p, 1.0), world);
    return mul(wp, shadowViewProj);
}

float shadowFactor(float3 wp, float3 n, float ndl) {
    if (ambGround.w < 0.5) return 1.0;
    float texel = ambSky.w;
    float3 offs = n * (0.04 + 0.12 * (1.0 - ndl));
    float4 sp = mul(float4(wp + offs, 1.0), shadowViewProj);
    float2 uv = float2(sp.x * 0.5 + 0.5, 0.5 - sp.y * 0.5);
    float z = sp.z - 0.0004;
    if (any(uv < 0.0) || any(uv > 1.0) || z > 1.0) return 1.0;
    float s = 0.0;
    [unroll] for (int y = -1; y <= 1; y++)
        [unroll] for (int x = -1; x <= 1; x++)
            s += texShadow.SampleCmpLevelZero(smpShadow, uv + float2(x, y) * texel * 1.2, z);
    s /= 9.0;
    float2 edge = saturate((abs(uv - 0.5) - 0.42) / 0.08);
    return lerp(s, 1.0, max(edge.x, edge.y));
}

float D_GGX(float ndh, float a) {
    float a2 = a * a;
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    return a2 / (3.14159 * d * d + 1e-5);
}
float V_Smith(float ndv, float ndl, float a) {
    float k = a * 0.5;
    return 0.25 / ((ndv * (1.0 - k) + k) * (ndl * (1.0 - k) + k) + 1e-5);
}
float3 F_Schlick(float3 f0, float c) { return f0 + (1.0 - f0) * pow(1.0 - c, 5.0); }

float3 shadeLight(float3 L, float3 radiance, float3 N, float3 V, float3 diff, float3 f0, float a) {
    float ndl = saturate(dot(N, L));
    if (ndl <= 0.0) return 0;
    float3 H = normalize(L + V);
    float ndv = saturate(dot(N, V)) + 1e-3;
    float3 F = F_Schlick(f0, saturate(dot(H, V)));
    float3 spec = D_GGX(saturate(dot(N, H)), a) * V_Smith(ndv, ndl, a) * F;
    return (diff * (1.0 - F) + spec) * radiance * ndl;
}

float4 PSMain(VSOut i, bool front : SV_IsFrontFace) : SV_Target {
    float3 base = albedo.rgb * tint.rgb * i.c.rgb;
    float3 texc = float3(1, 1, 1);
    if (params.z > 0.5) { texc = texAlbedo.Sample(smpWrap, i.uv * params.y).rgb; base *= texc; }
    float rough = clamp(albedo.a, 0.04, 1.0);
    float metal = emissive.a;
    float ao = i.c.a;
    float3 N = normalize(i.n);
    if (!front) N = -N;
    float3 V = normalize(camPos.xyz - i.wp);
    float up = saturate(N.y);

    // Snow lying on upward faces, patchy.
    float sn = vnoise(i.wp.xz * 0.35) * 0.55 + vnoise(i.wp.xz * 2.3) * 0.45;
    float snowAmt = weather.y * params.w * smoothstep(0.45, 0.8, up) * smoothstep(0.3, 0.6, sn + weather.y * 0.35);
    base = lerp(base, float3(0.82, 0.86, 0.92), snowAmt);
    rough = lerp(rough, 0.55, snowAmt);
    metal *= 1.0 - snowAmt;
    // Rain: darker, glossier surfaces and mirror-like puddles on the ground.
    float puddle = smoothstep(0.6, 0.76, vnoise(i.wp.xz * 0.11) * 0.7 + vnoise(i.wp.xz * 0.7) * 0.3) * step(0.92, up) * saturate(params.w * 3.0);
    float wet = weather.x * (1.0 - snowAmt);
    base *= lerp(1.0, 0.6, wet * (1.0 - metal) * (0.4 + 0.6 * up));
    rough = lerp(rough, lerp(0.2, 0.03, puddle), wet * saturate(0.35 + up));
    float wetRefl = wet * (0.35 + 0.65 * puddle) * up;

    float a = rough * rough;
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), base, metal);
    float3 diff = base * (1.0 - metal) / 3.14159;

    float3 L = -sunDir.xyz;
    float ndl = saturate(dot(N, L));
    float sh = shadowFactor(i.wp, N, ndl);
    float3 col = shadeLight(L, sunColor.rgb * sh, N, V, diff, f0, a);

    // Hemisphere ambient.
    float3 amb = lerp(ambGround.rgb, ambSky.rgb, N.y * 0.5 + 0.5);
    col += base * (1.0 - metal) * amb * ao;

    // Sky reflection (paint, glass, metal). Rough surfaces fall back to ambient.
    float ndv = saturate(dot(N, V));
    float3 R = reflect(-V, N);
    R.y = max(R.y, -0.2);
    float3 env = lerp(skyColor(normalize(R), false), amb, saturate(rough * 1.3));
    float3 Fe = f0 + (max(1.0 - rough, f0) - f0) * pow(1.0 - ndv, 5.0);
    float reflAmount = saturate(params.x + metal + wetRefl);
    col += env * Fe * ao * (0.25 + 0.75 * reflAmount) * lerp(1.0, sh * 0.7 + 0.3, saturate(N.y));

    // Local lights (headlights, street lamps).
    int count = (int)camFwd.w;
    for (int k = 0; k < count; k++) {
        float3 lv = lights[k].posRange.xyz - i.wp;
        float d2 = dot(lv, lv);
        float r = lights[k].posRange.w;
        if (d2 > r * r) continue;
        float d = sqrt(d2);
        float3 Ld = lv / d;
        float att = saturate(1.0 - d2 / (r * r));
        att = att * att / (1.0 + d2 * 0.05);
        float outer = lights[k].colorOuter.w;
        if (outer > -1.5) {
            float cd = dot(-Ld, lights[k].dirInner.xyz);
            att *= smoothstep(outer, lights[k].dirInner.w, cd);
        }
        col += shadeLight(Ld, lights[k].colorOuter.rgb * att, N, V, diff, f0, max(a, 0.05));
    }

    float3 em = emissive.rgb;
    if (params.z > 1.5) {  // lamps painted in the texture: glow only on the lens, in its colour
        float lens = params.z > 2.5 ? saturate(dot(texc, float3(0.3, 0.59, 0.11)) * 1.8 - 0.35)
                                    : saturate((texc.r - max(texc.g, texc.b)) * 3.0);
        em *= texc * lens * 2.2;
    }
    col += em;
    col = applyFog(col, i.wp);
    if (debug.x > 0.5) return float4(sh, sh * 0.5 + 0.5 * ndl, ndl, 1.0);
    return float4(col, 1.0);
}

// ------------------------------------------------------------------ sky pass
struct SkyOut { float4 pos : SV_POSITION; float3 dir : TEXCOORD0; };
SkyOut VSSky(uint id : SV_VertexID) {
    SkyOut o;
    float2 p = float2((id << 1) & 2, id & 2) * 2.0 - 1.0;
    o.pos = float4(p, 1.0, 1.0);
    o.dir = camFwd.xyz + p.x * camRight.xyz + p.y * camUp.xyz;
    return o;
}
float4 PSSky(SkyOut i) : SV_Target {
    float3 d = normalize(i.dir);
    float3 col = skyColor(d, true);
    float sd = dot(d, -sunDir.xyz);
    col += sunColor.rgb * smoothstep(0.9993, 0.9997, sd) * 2.5;
    // Haze toward the horizon matches the fog on distant geometry.
    col = lerp(col, fogColor.rgb, saturate(1.0 - abs(d.y) * 9.0) * saturate(sunColor.w * 600.0));
    return float4(col, 1.0);
}

// ------------------------------------------------------------------ particles
struct PIn  { float3 p : POSITION; float2 uv : TEXCOORD0; float4 c : COLOR0; };
struct POut { float4 pos : SV_POSITION; float3 wp : TEXCOORD0; float2 uv : TEXCOORD1; float4 c : COLOR0; };
POut VSParticle(PIn i) {
    POut o;
    o.pos = mul(float4(i.p, 1.0), viewProj);
    o.wp = i.p;
    o.uv = i.uv;
    o.c = i.c;
    return o;
}
float4 PSParticle(POut i) : SV_Target {
    float2 q = i.uv * 2.0 - 1.0;
    float r2 = dot(q, q);
    if (r2 > 1.0) discard;
    float n = vnoise(i.uv * 5.0 + i.c.rg * 40.0);
    float alpha = pow(1.0 - r2, 1.6) * (0.6 + 0.4 * n) * i.c.a;
    float3 light = ambSky.rgb * 0.9 + sunColor.rgb * 0.1 + ambGround.rgb * 0.3;
    float3 col = i.c.rgb * light;
    col = applyFog(col, i.wp);
    return float4(col, alpha);
}

// ------------------------------------------------------------------ precipitation
// Drops and flakes are generated in the vertex shader from the vertex id: a
// box of particles that follows the camera and wraps around it.
struct PrOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; float3 wp : TEXCOORD1; float alpha : TEXCOORD2; };
PrOut VSPrecip(uint vid : SV_VertexID) {
    PrOut o;
    uint q = vid / 4, c = vid % 4;
    float fq = (float)q;
    float3 h = float3(hash12(float2(fq, 1.7)), hash12(float2(fq * 1.37, 9.1)), hash12(float2(fq * 0.73, 4.3)));
    bool snow = weather.z > 1.5;
    float box = snow ? 28.0 : 22.0;
    float t = camPos.w;
    float fall = snow ? 1.3 + h.x * 0.6 : 10.0 + h.y * 3.0;
    float3 wind = snow ? float3(0.5, 0, 0.2) : float3(1.2, 0, 0.5);
    float3 p = h * box + float3(wind.x, -fall, wind.z) * t;
    if (snow) p += float3(sin(t * 0.9 + h.x * 31.0), 0, cos(t * 0.7 + h.z * 17.0)) * 0.35;
    p = camPos.xyz + (frac((p - camPos.xyz) / box + 0.5) - 0.5) * box;
    float2 k = float2((c == 2 || c == 3) ? 1.0 : -1.0, (c == 1 || c == 2) ? 1.0 : -1.0);
    float3 toCam = camPos.xyz - p;
    float dist = length(toCam);
    if (snow) {
        float3 r = normalize(camRight.xyz), u = normalize(camUp.xyz);
        float size = 0.022 + h.z * 0.02;
        p += (r * k.x + u * k.y) * size;
    } else {
        float3 vel = normalize(float3(wind.x, -fall, wind.z));
        float3 side = normalize(cross(vel, toCam / max(dist, 1e-3)));
        p += side * k.x * 0.009 + vel * k.y * 0.38;
    }
    o.pos = mul(float4(p, 1.0), viewProj);
    o.wp = p;
    o.uv = k * 0.5 + 0.5;
    // Fade near the camera (and inside the car) and toward the edge of the box.
    o.alpha = smoothstep(0.9, 2.2, dist) * (1.0 - smoothstep(box * 0.32, box * 0.5, dist));
    return o;
}
float4 PSPrecip(PrOut i) : SV_Target {
    bool snow = weather.z > 1.5;
    float3 light = ambSky.rgb * 1.6 + sunColor.rgb * 0.06 + ambGround.rgb * 0.4;
    float a;
    float3 col;
    if (snow) {
        float2 q = i.uv * 2.0 - 1.0;
        float r2 = dot(q, q);
        if (r2 > 1.0) discard;
        a = (1.0 - r2) * 0.9;
        col = float3(0.95, 0.96, 1.0) * light * 1.4;
    } else {
        a = (1.0 - abs(i.uv.x * 2.0 - 1.0)) * smoothstep(0.0, 0.3, i.uv.y) * 0.22;
        col = float3(0.75, 0.8, 0.88) * light * 1.2 + 0.03;
    }
    col = applyFog(col, i.wp);
    return float4(col, a * i.alpha);
}

// ------------------------------------------------------------------ post
struct FSOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
FSOut VSFull(uint id : SV_VertexID) {
    FSOut o;
    float2 p = float2((id << 1) & 2, id & 2);
    o.pos = float4(p * 2.0 - 1.0, 0.0, 1.0);
    o.uv = float2(p.x, 1.0 - p.y);
    return o;
}
cbuffer Post : register(b2) { float4 postParams; };  // zw = source texel size
Texture2D texPost0 : register(t0);
Texture2D texPost1 : register(t1);

float4 PSBright(FSOut i) : SV_Target {
    float2 t = postParams.zw;  // source texel size
    float3 c = texPost0.Sample(smpClamp, i.uv + t * float2(-1, -1)).rgb + texPost0.Sample(smpClamp, i.uv + t * float2(1, -1)).rgb +
               texPost0.Sample(smpClamp, i.uv + t * float2(-1, 1)).rgb + texPost0.Sample(smpClamp, i.uv + t * float2(1, 1)).rgb;
    c *= 0.25 * sunDir.w;
    float l = max(c.r, max(c.g, c.b));
    float k = saturate((l - 0.8) / 1.2);
    return float4(c * k * k, 1.0);
}
float4 blur(float2 uv, float2 dir) {
    const float w[5] = {0.227027, 0.1945946, 0.1216216, 0.054054, 0.016216};
    float3 c = texPost0.Sample(smpClamp, uv).rgb * w[0];
    [unroll] for (int k = 1; k < 5; k++) {
        c += texPost0.Sample(smpClamp, uv + dir * k).rgb * w[k];
        c += texPost0.Sample(smpClamp, uv - dir * k).rgb * w[k];
    }
    return float4(c, 1.0);
}
float4 PSBlurH(FSOut i) : SV_Target { return blur(i.uv, float2(postParams.z * 1.5, 0)); }
float4 PSBlurV(FSOut i) : SV_Target { return blur(i.uv, float2(0, postParams.w * 1.5)); }

float3 aces(float3 x) {
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}
float4 PSTonemap(FSOut i) : SV_Target {
    float3 hdr = texPost0.Sample(smpClamp, i.uv).rgb;
    float3 bloom = texPost1.Sample(smpClamp, i.uv).rgb;
    float3 c = (hdr + bloom * fogColor.w * 8.0) * sunDir.w;
    c = aces(c);
    float l = dot(c, float3(0.2126, 0.7152, 0.0722));
    c = lerp(float3(l, l, l), c, 1.06);
    float2 v = i.uv - 0.5;
    c *= 1.0 - dot(v, v) * 0.45;
    c = pow(saturate(c), 1.0 / 2.2);
    float dither = (hash12(i.pos.xy) - 0.5) / 255.0;
    return float4(c + dither, 1.0);
}

// ------------------------------------------------------------------ UI
struct UIIn  { float2 p : POSITION; float2 uv : TEXCOORD0; float4 c : COLOR0; };
struct UIOut { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; float4 c : COLOR0; };
UIOut VSUI(UIIn i) {
    UIOut o;
    o.pos = float4(i.p.x * screen.z * 2.0 - 1.0, 1.0 - i.p.y * screen.w * 2.0, 0.0, 1.0);
    o.uv = i.uv;
    o.c = i.c;
    return o;
}
Texture2D<float> texFont : register(t0);
float4 PSUI(UIOut i) : SV_Target {
    float a = texFont.Sample(smpClamp, i.uv);
    return float4(i.c.rgb, i.c.a * a);
}
)HLSL";
