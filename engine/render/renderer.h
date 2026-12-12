#pragma once
// Backend-neutral renderer. Game code only sees this interface; the Direct3D 11
// backend lives in renderer_d3d11.cpp, and DX9 / DX12 backends can be added the
// same way later.
#include <cstdint>
#include <memory>
#include <vector>

#include "mesh.h"

struct Material {
    Vec3 albedo{1, 1, 1};
    float roughness = 0.8f;
    float metallic = 0.0f;
    float reflect = 0.0f;   // extra sky reflection (car paint, glass, wet road)
    Vec3 emissive{0, 0, 0};
    int texture = -1;       // -1 = white
    float uvScale = 1.0f;
    bool doubleSided = false;
    bool castShadow = true;
    float snowCover = 1.0f;  // how much snow / puddles this surface takes (0 for the car)
    // With a texture: 1 plain; 2 emission only where the texture is a red/amber lens
    // (rear lamps); 3 emission where the texture is bright (front lamps). Emission is
    // tinted by the texture in modes 2 and 3.
    float textureMode = 1.0f;
};

struct Light {
    Vec3 pos;
    float range = 20;
    Vec3 color{1, 1, 1};
    float spotCosOuter = -2;  // < -1 means point light
    Vec3 dir{0, 0, 1};
    float spotCosInner = -2;
};

struct Particle {
    Vec3 pos;
    float size = 1;
    float alpha = 1;
    float rot = 0;
    Vec3 color{0.85f, 0.85f, 0.85f};
};

constexpr int MAX_LIGHTS = 48;

struct FrameSettings {
    Vec3 camPos, camFwd{0, 0, 1}, camUp{0, 1, 0};
    float fovY = 1.1f, zNear = 0.1f, zFar = 3000.0f;
    Vec3 sunDir = normalize(Vec3{-0.4f, -0.7f, 0.5f});  // direction the light travels
    Vec3 sunColor{3.0f, 2.8f, 2.5f};
    Vec3 ambientSky{0.55f, 0.62f, 0.75f};
    Vec3 ambientGround{0.30f, 0.28f, 0.25f};
    Vec3 skyZenith{0.32f, 0.48f, 0.78f};
    Vec3 skyHorizon{0.78f, 0.82f, 0.88f};
    Vec3 fogColor{0.70f, 0.76f, 0.85f};
    float fogDensity = 0.0012f;
    float cloudCover = 0.5f;
    float starBrightness = 0.0f;
    float exposure = 1.0f;
    float bloomStrength = 0.06f;
    Vec3 shadowFocus;          // centre of the near shadow cascade
    float shadowExtent = 90;   // half size of the near cascade in metres; the mid and far
                               // cascades cover 3x and 10x that around the camera
    float time = 0;
    int debugView = 0;  // 1 = shadow factor
    float wetness = 0, snow = 0;       // surface weather, 0..1
    int precipitation = 0;             // 0 none, 1 rain, 2 snow
    float precipIntensity = 0;         // 0..1
    std::vector<Light> lights;

    // ---- look (v0.7)
    float ssr = 1.0f;              // screen-space reflections strength (0 = off)
    float lightScatter = 0.0f;     // light halos in haze / rain around lamps and headlights
    float heightFog = 0.0f;        // extra ground-hugging fog density
    float heightFogFalloff = 0.08f;// 1/m
    Vec3 gradeShadows{1, 1, 1};    // colour tint of the dark tones
    Vec3 gradeHighlights{1, 1, 1}; // colour tint of the bright tones
    float saturation = 1.06f;
    float contrast = 1.0f;
    float vignette = 0.35f;
    float chromatic = 0.0f;        // lens fringing at the screen edges
    float grain = 0.0f;            // film grain
    float speedBlur = 0.0f;        // radial blur (0..1), used at high speed
};

struct DrawParams {
    Vec4 tint{1, 1, 1, 1};
    float emissiveScale = 1.0f;
    int materialOverride = -1;   // replaces the material of every submesh
    bool castShadow = true;
    bool skipMaterial = false;   // used to hide e.g. exterior glass from the cockpit
    int skipMaterialId = -1;
    int remapFrom = -1, remapTo = -1;  // draw submeshes of one material with another (e.g. paint colour)
};

class Renderer {
public:
    virtual ~Renderer() {}
    virtual bool init(void* hwnd, int width, int height, int msaa) = 0;
    virtual void resize(int width, int height) = 0;
    virtual int width() const = 0;
    virtual int height() const = 0;

    // Resources. Textures are RGBA8.
    virtual int createTexture(const uint8_t* rgba, int w, int h, bool mipmaps, bool wrap) = 0;
    virtual int createMaterial(const Material& m) = 0;
    virtual Material& material(int id) = 0;
    virtual int createMesh(const MeshData& m) = 0;
    // Frees a mesh's GPU buffers (its id becomes an empty slot that draws ignore).
    virtual void destroyMesh(int id) = 0;

    // Frame. Draws are queued and executed in endFrame (shadow pass, opaque,
    // sky, particles, bloom + tonemap, UI, present).
    virtual void beginFrame(const FrameSettings& fs) = 0;
    virtual void drawMesh(int mesh, const Mat4& world, const DrawParams& p = DrawParams()) = 0;
    virtual void drawParticles(const std::vector<Particle>& ps) = 0;
    // UI in pixels from the top-left corner. Text is UTF-8 (Latin + Cyrillic).
    virtual void drawText(float x, float y, const char* utf8, float scale, Vec4 color) = 0;
    virtual void drawRect(float x, float y, float w, float h, Vec4 color) = 0;
    virtual float textWidth(const char* utf8, float scale) const = 0;
    virtual void endFrame(bool present = true) = 0;
    // The next endFrame saves the finished frame (with UI) as a 24-bit BMP.
    virtual void requestScreenshot(const char* path) = 0;
    virtual const char* deviceName() const = 0;
    virtual int drawCallsLastFrame() const = 0;

    // Mobile: the window surface can be destroyed and recreated (no-op on desktop).
    virtual void releaseSurface() {}
    virtual bool setSurface(void* window) { (void)window; return true; }
    // Render resolution scale (mobile performance), 0.4..1.
    virtual void setRenderScale(float s) { (void)s; }
    // Optional effects that cost GPU time (phones turn them off at low quality).
    virtual void setEffects(bool ssr, bool cascades) { (void)ssr; (void)cascades; }

    // UI coordinates are multiplied by this (bigger UI on phones). Layout code
    // works in UI units: uiWidth() x uiHeight().
    void setUIScale(float s) { uiScale_ = s > 0.1f ? s : 1.0f; }
    float uiScale() const { return uiScale_; }
    float uiWidth() const { return width() / uiScale_; }
    float uiHeight() const { return height() / uiScale_; }

protected:
    float uiScale_ = 1.0f;
};

std::unique_ptr<Renderer> createRendererD3D11();
std::unique_ptr<Renderer> createRendererGLES3();
