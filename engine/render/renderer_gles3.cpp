// OpenGL ES 3.0 backend (Android phones; also runs on desktop Linux through
// Mesa for testing). Same pipeline as the D3D11 backend:
// cascaded shadow atlas -> HDR scene + normal/roughness target (MSAA renderbuffers)
// -> sky -> particles -> precipitation -> resolve -> screen-space reflections (1/2)
// -> combine -> bloom (1/4 and 1/16) -> ACES tonemap + grading to the window -> UI.
// The scene can be rendered at a lower resolution (render scale) and is scaled
// up by the tonemap pass; the UI is always drawn at full resolution.
#include "renderer.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "../core/log.h"
#include "font_data.h"
#include "shaders_gles3.h"

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif

namespace {

struct LightGPU { float posRange[4], colorOuter[4], dirInner[4]; };

const int CASCADES = 3;

struct FrameUB {
    float viewProj[16];
    float shadowVP[CASCADES][16];
    float camPos[4], sunDir[4], sunColor[4], ambSky[4], ambGround[4], skyZenith[4], skyHorizon[4], fogColor[4];
    float camRight[4], camUp[4], camFwd[4], screen[4];
    float debug[4];
    float weather[4];
    float cascade[4], grade0[4], grade1[4], post0[4], post1[4];
    LightGPU lights[MAX_LIGHTS];
};

struct ObjectUB {
    float world[16];
    float albedo[4], emissive[4], params[4], tint[4];
};

struct ParticleVertex { float p[3]; float uv[2]; float c[4]; };
struct UIVertex { float p[2]; float uv[2]; float c[4]; };

const int MAX_PARTICLES = 6000;
const int MAX_UI_QUADS = 12000;

void set4(float* d, Vec3 v, float w) { d[0] = v.x; d[1] = v.y; d[2] = v.z; d[3] = w; }

struct Plane { float a, b, c, d; };

bool hasExt(const char* name) {
    const char* e = (const char*)glGetString(GL_EXTENSIONS);
    if (!e) return false;
    size_t n = strlen(name);
    for (const char* p = e; (p = strstr(p, name)); p += n)
        if ((p == e || p[-1] == ' ') && (p[n] == ' ' || p[n] == 0)) return true;
    return false;
}

class RendererGLES3 : public Renderer {
public:
    ~RendererGLES3() override {
        if (display_ != EGL_NO_DISPLAY) {
            eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (surface_ != EGL_NO_SURFACE) eglDestroySurface(display_, surface_);
            if (context_ != EGL_NO_CONTEXT) eglDestroyContext(display_, context_);
            eglTerminate(display_);
        }
    }

    bool init(void* window, int w, int h, int msaa) override {
        if (!initEGL(window, w, h)) return false;
        msaaWanted_ = msaa < 1 ? 1 : msaa;
        glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &uboAlign_);
        if (uboAlign_ < 16) uboAlign_ = 16;
        GLint maxSamples = 1;
        glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
        // HDR render targets need float colour buffers (core in ES 3.2, an extension before).
        const char* ver = (const char*)glGetString(GL_VERSION);
        bool es32 = ver && strstr(ver, "OpenGL ES 3.2");
        floatRT_ = es32 || hasExt("GL_EXT_color_buffer_half_float") || hasExt("GL_EXT_color_buffer_float");
        hdrFormat_ = floatRT_ ? GL_RGBA16F : GL_RGB10_A2;
        msaa_ = msaaWanted_;
        if (msaa_ > maxSamples) msaa_ = maxSamples;
        if (msaa_ < 1) msaa_ = 1;
        anisotropy_ = hasExt("GL_EXT_texture_filter_anisotropic");
        const char* rendererName = (const char*)glGetString(GL_RENDERER);
        deviceName_ = std::string("OpenGL ES ") + (rendererName ? rendererName : "?");
        logf("GLES: %s | %s | float RT %d | MSAA %d", ver ? ver : "?", deviceName_.c_str(), floatRT_ ? 1 : 0, msaa_);

        if (!compileShaders()) return false;
        createBuffers();
        createFont();
        createShadowMap();
        uint8_t white[4] = {255, 255, 255, 255};
        whiteTex_ = createTexture(white, 1, 1, false, true);
        return createTargets(w_, h_);
    }

    // ------------------------------------------------------------ surface
    void releaseSurface() override {
        if (display_ == EGL_NO_DISPLAY) return;
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (surface_ != EGL_NO_SURFACE) eglDestroySurface(display_, surface_);
        surface_ = EGL_NO_SURFACE;
    }

    bool setSurface(void* window) override {
        if (display_ == EGL_NO_DISPLAY) return false;
        releaseSurface();
        surface_ = eglCreateWindowSurface(display_, config_, (EGLNativeWindowType)window, nullptr);
        if (surface_ == EGL_NO_SURFACE) { logf("eglCreateWindowSurface failed 0x%x", eglGetError()); return false; }
        if (!eglMakeCurrent(display_, surface_, surface_, context_)) { logf("eglMakeCurrent failed 0x%x", eglGetError()); return false; }
        EGLint sw = 0, sh = 0;
        eglQuerySurface(display_, surface_, EGL_WIDTH, &sw);
        eglQuerySurface(display_, surface_, EGL_HEIGHT, &sh);
        if (sw > 0 && sh > 0 && (sw != w_ || sh != h_)) createTargets(sw, sh);
        return true;
    }

    void setRenderScale(float s) override {
        s = clampf(s, 0.4f, 1.0f);
        if (std::fabs(s - renderScale_) < 0.01f) return;
        renderScale_ = s;
        createTargets(w_, h_);
    }

    void resize(int w, int h) override {
        if (surface_ != EGL_NO_SURFACE && !pbuffer_) {
            EGLint sw = 0, sh = 0;
            eglQuerySurface(display_, surface_, EGL_WIDTH, &sw);
            eglQuerySurface(display_, surface_, EGL_HEIGHT, &sh);
            if (sw > 0 && sh > 0) { w = sw; h = sh; }
        }
        if (w <= 0 || h <= 0 || (w == w_ && h == h_)) return;
        createTargets(w, h);
    }

    int width() const override { return w_; }
    int height() const override { return h_; }
    const char* deviceName() const override { return deviceName_.c_str(); }
    int drawCallsLastFrame() const override { return drawCalls_; }

    int createTexture(const uint8_t* rgba, int w, int h, bool mips, bool wrap) override {
        GLuint t = 0;
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        if (mips) glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        GLint wm = wrap ? GL_REPEAT : GL_CLAMP_TO_EDGE;
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wm);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wm);
        if (mips && anisotropy_) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 4.0f);
        textures_.push_back(t);
        return (int)textures_.size() - 1;
    }

    int createMaterial(const Material& m) override {
        materials_.push_back(m);
        return (int)materials_.size() - 1;
    }
    Material& material(int id) override { return materials_[id]; }

    int createMesh(const MeshData& md) override {
        if (md.v.empty() || md.i.empty()) return -1;
        MeshData copy;
        const MeshData* src = &md;
        if (md.sub.empty() || md.sub.back().start + md.sub.back().count != md.i.size()) {
            copy = md;
            copy.finish();
            src = &copy;
        }
        GpuMesh m;
        glGenVertexArrays(1, &m.vao);
        glBindVertexArray(m.vao);
        glGenBuffers(1, &m.vb);
        glBindBuffer(GL_ARRAY_BUFFER, m.vb);
        glBufferData(GL_ARRAY_BUFFER, src->v.size() * sizeof(Vertex), src->v.data(), GL_STATIC_DRAW);
        glGenBuffers(1, &m.ib);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m.ib);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, src->i.size() * sizeof(uint32_t), src->i.data(), GL_STATIC_DRAW);
        const GLsizei st = sizeof(Vertex);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, (void*)0);
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, st, (void*)12);
        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, st, (void*)24);
        glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, st, (void*)32);
        glBindVertexArray(0);
        for (const SubMesh& s : src->sub)
            if (s.count) m.sub.push_back(s);
        m.bounds = src->bounds();
        meshes_.push_back(m);
        return (int)meshes_.size() - 1;
    }

    void destroyMesh(int id) override {
        if (id < 0 || id >= (int)meshes_.size()) return;
        GpuMesh& m = meshes_[id];
        if (m.vao) glDeleteVertexArrays(1, &m.vao);
        if (m.vb) glDeleteBuffers(1, &m.vb);
        if (m.ib) glDeleteBuffers(1, &m.ib);
        m = GpuMesh();
    }

    void setEffects(bool ssr, bool cascades) override {
        ssrEnabled_ = ssr;
        cascadesEnabled_ = cascades;
    }

    void beginFrame(const FrameSettings& fs) override {
        fs_ = fs;
        draws_.clear();
        particles_.clear();
        uiVerts_.clear();
    }

    void drawMesh(int mesh, const Mat4& world, const DrawParams& p) override {
        if (mesh < 0 || mesh >= (int)meshes_.size() || !meshes_[mesh].vao) return;
        draws_.push_back({mesh, world, p});
    }

    void drawParticles(const std::vector<Particle>& ps) override { particles_.insert(particles_.end(), ps.begin(), ps.end()); }

    void drawRect(float x, float y, float w, float h, Vec4 c) override {
        float u = (FONT_TEX_W - 2.0f) / FONT_TEX_W, v = (FONT_TEX_H - 2.0f) / FONT_TEX_H;
        pushQuad(x, y, x + w, y + h, u, v, u, v, c);
    }

    float textWidth(const char* s, float scale) const override {
        int n = 0;
        for (const unsigned char* p = (const unsigned char*)s; *p; p++)
            if ((*p & 0xC0) != 0x80) n++;
        return n * FONT_CELL_W * scale;
    }

    void drawText(float x, float y, const char* s, float scale, Vec4 c) override {
        float cx = x;
        const unsigned char* p = (const unsigned char*)s;
        while (*p) {
            uint32_t cp = *p++;
            if (cp >= 0xC0) {
                int extra = cp >= 0xF0 ? 3 : (cp >= 0xE0 ? 2 : 1);
                cp &= (0x3F >> extra);
                for (int k = 0; k < extra && *p; k++) cp = (cp << 6) | (*p++ & 0x3F);
            }
            if (cp == '\n') { cx = x; y += FONT_CELL_H * scale; continue; }
            int g = glyph(cp);
            if (g >= 0 && cp != ' ') {
                float gx = (float)(g % FONT_COLS) * FONT_CELL_W, gy = (float)(g / FONT_COLS) * FONT_CELL_H;
                pushQuad(cx, y, cx + FONT_CELL_W * scale, y + FONT_CELL_H * scale, gx / FONT_TEX_W, gy / FONT_TEX_H,
                         (gx + FONT_CELL_W) / FONT_TEX_W, (gy + FONT_CELL_H) / FONT_TEX_H, c);
            }
            cx += FONT_CELL_W * scale;
        }
    }

    void requestScreenshot(const char* path) override { shotPath_ = path ? path : ""; }

    void endFrame(bool present) override {
        drawCalls_ = 0;
        if (surface_ == EGL_NO_SURFACE) return;  // app in background
        setupFrame();
        buildObjectData();
        renderShadows();
        renderScene();
        renderPost();
        renderUI();
        if (!shotPath_.empty()) { writeScreenshot(shotPath_.c_str()); shotPath_.clear(); }
        if (present) eglSwapBuffers(display_, surface_);
        else glFinish();
    }

private:
    struct GpuMesh {
        GLuint vao = 0, vb = 0, ib = 0;
        std::vector<SubMesh> sub;
        Bounds bounds;
    };
    struct Draw {
        int mesh;
        Mat4 world;
        DrawParams p;
    };
    struct Program {
        GLuint id = 0;
    };

    // ------------------------------------------------------------ EGL
    bool initEGL(void* window, int w, int h) {
        pbuffer_ = window == nullptr;
#if !defined(__ANDROID__) && defined(EGL_PLATFORM_SURFACELESS_MESA)
        if (pbuffer_) {
            auto getPlatformDisplay = (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
            if (getPlatformDisplay) display_ = getPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
        }
#endif
        if (display_ == EGL_NO_DISPLAY) display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (display_ == EGL_NO_DISPLAY || !eglInitialize(display_, nullptr, nullptr)) {
            logf("eglInitialize failed 0x%x", eglGetError());
            return false;
        }
        const EGLint attrs[] = {EGL_RENDERABLE_TYPE, 0x40 /* EGL_OPENGL_ES3_BIT */,
                                EGL_SURFACE_TYPE, pbuffer_ ? EGL_PBUFFER_BIT : EGL_WINDOW_BIT,
                                EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                                EGL_DEPTH_SIZE, 0, EGL_NONE};
        EGLint n = 0;
        if (!eglChooseConfig(display_, attrs, &config_, 1, &n) || n < 1) {
            logf("eglChooseConfig: no ES3 config");
            return false;
        }
        eglBindAPI(EGL_OPENGL_ES_API);
        const EGLint ctxAttrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
        context_ = eglCreateContext(display_, config_, EGL_NO_CONTEXT, ctxAttrs);
        if (context_ == EGL_NO_CONTEXT) { logf("eglCreateContext failed 0x%x", eglGetError()); return false; }
        if (pbuffer_) {
            const EGLint pb[] = {EGL_WIDTH, w, EGL_HEIGHT, h, EGL_NONE};
            surface_ = eglCreatePbufferSurface(display_, config_, pb);
        } else {
            surface_ = eglCreateWindowSurface(display_, config_, (EGLNativeWindowType)window, nullptr);
        }
        if (surface_ == EGL_NO_SURFACE) { logf("EGL surface failed 0x%x", eglGetError()); return false; }
        if (!eglMakeCurrent(display_, surface_, surface_, context_)) { logf("eglMakeCurrent failed 0x%x", eglGetError()); return false; }
        eglSwapInterval(display_, 1);
        EGLint sw = w, sh = h;
        eglQuerySurface(display_, surface_, EGL_WIDTH, &sw);
        eglQuerySurface(display_, surface_, EGL_HEIGHT, &sh);
        w_ = sw; h_ = sh;
        return true;
    }

    // ------------------------------------------------------------ shaders
    GLuint compileStage(GLenum type, const char* body, const char* name) {
        GLuint s = glCreateShader(type);
        const char* parts[2] = {kGlslCommon, body};
        glShaderSource(s, 2, parts, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[4096] = {};
            glGetShaderInfoLog(s, sizeof(log), nullptr, log);
            logf("shader %s failed:\n%s", name, log);
            fprintf(stderr, "shader %s failed:\n%s\n", name, log);
            glDeleteShader(s);
            return 0;
        }
        return s;
    }

    bool link(Program& p, const char* vs, const char* fs, const char* name) {
        GLuint v = compileStage(GL_VERTEX_SHADER, vs, name);
        GLuint f = compileStage(GL_FRAGMENT_SHADER, fs, name);
        if (!v || !f) return false;
        p.id = glCreateProgram();
        glAttachShader(p.id, v);
        glAttachShader(p.id, f);
        glLinkProgram(p.id);
        glDeleteShader(v);
        glDeleteShader(f);
        GLint ok = 0;
        glGetProgramiv(p.id, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[4096] = {};
            glGetProgramInfoLog(p.id, sizeof(log), nullptr, log);
            logf("program %s link failed:\n%s", name, log);
            fprintf(stderr, "program %s link failed:\n%s\n", name, log);
            return false;
        }
        const char* blocks[3] = {"Frame", "Object", "Post"};
        for (int b = 0; b < 3; b++) {
            GLuint idx = glGetUniformBlockIndex(p.id, blocks[b]);
            if (idx != GL_INVALID_INDEX) glUniformBlockBinding(p.id, idx, b);
        }
        glUseProgram(p.id);
        const char* samplers[] = {"texAlbedo", "texShadow", "texPost0", "texPost1", "texPost2", "texFont"};
        const int units[] = {0, 1, 0, 1, 2, 0};
        for (int k = 0; k < 6; k++) {
            GLint loc = glGetUniformLocation(p.id, samplers[k]);
            if (loc >= 0) glUniform1i(loc, units[k]);
        }
        return true;
    }

    bool compileShaders() {
        if (!link(progMain_, kVSMain, kFSMain, "main") || !link(progShadow_, kVSShadow, kFSShadow, "shadow") ||
            !link(progSky_, kVSSky, kFSSky, "sky") || !link(progParticle_, kVSParticle, kFSParticle, "particle") ||
            !link(progPrecip_, kVSPrecip, kFSPrecip, "precip") || !link(progBright_, kVSFull, kFSBright, "bright") ||
            !link(progBlur_, kVSFull, kFSBlur, "blur") || !link(progTonemap_, kVSFull, kFSTonemap, "tonemap") ||
            !link(progUI_, kVSUI, kFSUI, "ui") || !link(progDown_, kVSFull, kFSDown, "down") ||
            !link(progSSR_, kVSFull, kFSSSR, "ssr") || !link(progCombine_, kVSFull, kFSCombine, "combine"))
            return false;
        blurDirLoc_ = glGetUniformLocation(progBlur_.id, "blurDir");
        cascadeLoc_ = glGetUniformLocation(progShadow_.id, "cascadeIndex");
        return true;
    }

    // ------------------------------------------------------------ resources
    void createBuffers() {
        glGenBuffers(1, &ubFrame_);
        glBindBuffer(GL_UNIFORM_BUFFER, ubFrame_);
        glBufferData(GL_UNIFORM_BUFFER, sizeof(FrameUB), nullptr, GL_DYNAMIC_DRAW);
        glGenBuffers(1, &ubObject_);
        glGenBuffers(1, &ubPost_);
        glBindBuffer(GL_UNIFORM_BUFFER, ubPost_);
        glBufferData(GL_UNIFORM_BUFFER, 16, nullptr, GL_DYNAMIC_DRAW);

        int maxQuads = MAX_UI_QUADS > MAX_PARTICLES ? MAX_UI_QUADS : MAX_PARTICLES;
        std::vector<uint32_t> idx(maxQuads * 6);
        for (int q = 0; q < maxQuads; q++) {
            uint32_t b = q * 4;
            uint32_t pat[6] = {b, b + 1, b + 2, b, b + 2, b + 3};
            memcpy(&idx[q * 6], pat, sizeof(pat));
        }
        glGenBuffers(1, &ibQuads_);

        // Particles
        glGenVertexArrays(1, &vaoParticles_);
        glBindVertexArray(vaoParticles_);
        glGenBuffers(1, &vbParticles_);
        glBindBuffer(GL_ARRAY_BUFFER, vbParticles_);
        glBufferData(GL_ARRAY_BUFFER, sizeof(ParticleVertex) * 4 * MAX_PARTICLES, nullptr, GL_STREAM_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibQuads_);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * 4, idx.data(), GL_STATIC_DRAW);
        GLsizei st = sizeof(ParticleVertex);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, (void*)0);
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, st, (void*)12);
        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, st, (void*)20);

        // UI
        glGenVertexArrays(1, &vaoUI_);
        glBindVertexArray(vaoUI_);
        glGenBuffers(1, &vbUI_);
        glBindBuffer(GL_ARRAY_BUFFER, vbUI_);
        glBufferData(GL_ARRAY_BUFFER, sizeof(UIVertex) * 4 * MAX_UI_QUADS, nullptr, GL_STREAM_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibQuads_);
        st = sizeof(UIVertex);
        glEnableVertexAttribArray(0); glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, st, (void*)0);
        glEnableVertexAttribArray(1); glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, st, (void*)8);
        glEnableVertexAttribArray(2); glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, st, (void*)16);

        // Attribute-less draws (sky, fullscreen passes, precipitation)
        glGenVertexArrays(1, &vaoEmpty_);
        glGenVertexArrays(1, &vaoQuadsOnly_);
        glBindVertexArray(vaoQuadsOnly_);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibQuads_);
        glBindVertexArray(0);
    }

    void createFont() {
        glGenTextures(1, &fontTex_);
        glBindTexture(GL_TEXTURE_2D, fontTex_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, FONT_TEX_W, FONT_TEX_H, 0, GL_RED, GL_UNSIGNED_BYTE, FONT_PIXELS);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    void createShadowMap() {
        glGenTextures(1, &shadowTex_);
        glBindTexture(GL_TEXTURE_2D, shadowTex_);
        glTexStorage2D(GL_TEXTURE_2D, 1, GL_DEPTH_COMPONENT24, shadowSize_ * 2, shadowSize_ * 2);  // 2x2 cascade atlas
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        glGenFramebuffers(1, &shadowFBO_);
        glBindFramebuffer(GL_FRAMEBUFFER, shadowFBO_);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowTex_, 0);
        GLenum none = GL_NONE;
        glDrawBuffers(1, &none);
        glReadBuffer(GL_NONE);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    struct Target { GLuint tex = 0, fbo = 0; int w = 0, h = 0; };

    void makeTarget(Target& t, int w, int h, GLenum format = 0) {
        if (t.fbo) glDeleteFramebuffers(1, &t.fbo);
        if (t.tex) glDeleteTextures(1, &t.tex);
        t.w = w; t.h = h;
        glGenTextures(1, &t.tex);
        glBindTexture(GL_TEXTURE_2D, t.tex);
        glTexStorage2D(GL_TEXTURE_2D, 1, format ? format : hdrFormat_, w, h);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glGenFramebuffers(1, &t.fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.tex, 0);
    }

    bool createTargets(int w, int h) {
        w_ = w; h_ = h;
        sw_ = (int)(w * renderScale_ + 0.5f); sh_ = (int)(h * renderScale_ + 0.5f);
        if (sw_ < 16) sw_ = 16;
        if (sh_ < 16) sh_ = 16;
        makeTarget(hdr_, sw_, sh_);
        makeTarget(gbuf_, sw_, sh_, GL_RGBA8);
        // Depth (and the multisampled colour targets, when MSAA is on) live in renderbuffers.
        if (sceneFBO_) glDeleteFramebuffers(1, &sceneFBO_);
        if (msColorRB_) glDeleteRenderbuffers(1, &msColorRB_);
        if (msGbufRB_) glDeleteRenderbuffers(1, &msGbufRB_);
        if (depthRB_) glDeleteRenderbuffers(1, &depthRB_);
        sceneFBO_ = msColorRB_ = msGbufRB_ = depthRB_ = 0;
        int samples = msaa_;
        for (;;) {
            glGenFramebuffers(1, &sceneFBO_);
            glBindFramebuffer(GL_FRAMEBUFFER, sceneFBO_);
            glGenRenderbuffers(1, &depthRB_);
            glBindRenderbuffer(GL_RENDERBUFFER, depthRB_);
            if (samples > 1) {
                glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH_COMPONENT24, sw_, sh_);
                glGenRenderbuffers(1, &msColorRB_);
                glBindRenderbuffer(GL_RENDERBUFFER, msColorRB_);
                glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, hdrFormat_, sw_, sh_);
                glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msColorRB_);
                glGenRenderbuffers(1, &msGbufRB_);
                glBindRenderbuffer(GL_RENDERBUFFER, msGbufRB_);
                glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, sw_, sh_);
                glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_RENDERBUFFER, msGbufRB_);
            } else {
                glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, sw_, sh_);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, hdr_.tex, 0);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, gbuf_.tex, 0);
            }
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depthRB_);
            GLenum bufs[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
            glDrawBuffers(2, bufs);
            GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
            if (st == GL_FRAMEBUFFER_COMPLETE) break;
            logf("scene FBO incomplete (0x%x, %d samples, fmt 0x%x)", st, samples, hdrFormat_);
            glDeleteFramebuffers(1, &sceneFBO_);
            glDeleteRenderbuffers(1, &depthRB_);
            if (msColorRB_) glDeleteRenderbuffers(1, &msColorRB_);
            if (msGbufRB_) glDeleteRenderbuffers(1, &msGbufRB_);
            sceneFBO_ = depthRB_ = msColorRB_ = msGbufRB_ = 0;
            if (samples > 1) { samples = 1; continue; }
            if (hdrFormat_ != GL_RGBA8) {  // last resort: no HDR
                hdrFormat_ = GL_RGBA8;
                makeTarget(hdr_, sw_, sh_);
                samples = msaa_;
                continue;
            }
            return false;
        }
        msaa_ = samples;
        bw_ = (sw_ + 3) / 4; bh_ = (sh_ + 3) / 4;
        makeTarget(bloomA_, bw_, bh_);
        makeTarget(bloomB_, bw_, bh_);
        cw_ = (bw_ + 3) / 4; ch_ = (bh_ + 3) / 4;
        makeTarget(bloomC_, cw_, ch_);
        makeTarget(bloomD_, cw_, ch_);
        hw_ = (sw_ + 1) / 2; hh_ = (sh_ + 1) / 2;
        makeTarget(ssrA_, hw_, hh_);
        makeTarget(ssrB_, hw_, hh_);
        makeTarget(sceneB_, sw_, sh_);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return true;
    }

    // ------------------------------------------------------------ frame
    void setupFrame() {
        const FrameSettings& f = fs_;
        float aspect = (float)w_ / (float)(h_ > 0 ? h_ : 1);
        view_ = lookAtLH(f.camPos, f.camPos + f.camFwd, f.camUp);
        proj_ = perspectiveLH(f.fovY, aspect, f.zNear, f.zFar);
        viewProj_ = mul(view_, proj_);
        extractPlanes(viewProj_, frustum_);

        Vec3 L = normalize(f.sunDir);
        Vec3 up = std::fabs(L.y) > 0.99f ? Vec3{0, 0, 1} : Vec3{0, 1, 0};
        Mat4 lv = lookAtLH({0, 0, 0}, L, up);
        Vec3 fwdH = Vec3{f.camFwd.x, 0, f.camFwd.z};
        fwdH = length(fwdH) > 1e-3f ? normalize(fwdH) : Vec3{0, 0, 1};
        const float scale[CASCADES] = {1.0f, 3.2f, 10.0f};
        for (int c = 0; c < CASCADES; c++) {
            float ext = f.shadowExtent * scale[c];
            Vec3 focus = c == 0 ? f.shadowFocus : f.camPos + fwdH * (ext * 0.55f);
            Vec3 fc = transformPoint(lv, focus);
            float texel = (ext * 2) / shadowSize_;
            fc.x = std::floor(fc.x / texel) * texel;
            fc.y = std::floor(fc.y / texel) * texel;
            float depth = std::max(900.0f, ext * 4.0f);
            Mat4 back = translation({-fc.x, -fc.y, -fc.z + depth * 0.45f});
            Mat4 sproj = orthoLH(ext * 2, ext * 2, 1.0f, depth);
            shadowVP_[c] = mul(mul(lv, back), sproj);
            extractPlanes(shadowVP_[c], shadowFrustum_[c]);
            cascadeTexel_[c] = texel;
        }
        numCascades_ = cascadesEnabled_ ? CASCADES : 1;
        if (!cascadesEnabled_) {  // phones at low quality: one map, no far cascades
            for (int c = 1; c < CASCADES; c++) { shadowVP_[c] = shadowVP_[0]; cascadeTexel_[c] = cascadeTexel_[0]; }
        }
        shadowsOn_ = L.y < -0.02f;
        ssrOn_ = ssrEnabled_ && floatRT_ && hdrFormat_ != GL_RGBA8 && f.ssr > 0.001f;

        FrameUB cb = {};
        memcpy(cb.viewProj, viewProj_.m, 64);
        for (int c = 0; c < CASCADES; c++) memcpy(cb.shadowVP[c], shadowVP_[c].m, 64);
        set4(cb.camPos, f.camPos, f.time);
        set4(cb.sunDir, L, f.exposure);
        set4(cb.sunColor, f.sunColor, f.fogDensity);
        set4(cb.ambSky, f.ambientSky, 0.0f);
        set4(cb.ambGround, f.ambientGround, shadowsOn_ ? 1.0f : 0.0f);
        set4(cb.skyZenith, f.skyZenith, f.cloudCover);
        set4(cb.skyHorizon, f.skyHorizon, f.starBrightness);
        set4(cb.fogColor, f.fogColor, f.bloomStrength);
        float ty = std::tan(f.fovY * 0.5f), tx = ty * aspect;
        Vec3 fwd = normalize(f.camFwd);
        Vec3 right = normalize(cross(f.camUp, fwd));
        Vec3 cup = cross(fwd, right);
        int n = (int)f.lights.size();
        if (n > MAX_LIGHTS) n = MAX_LIGHTS;
        set4(cb.camRight, right * tx, 0);
        set4(cb.camUp, cup * ty, 0);
        set4(cb.camFwd, fwd, (float)n);
        cb.debug[0] = (float)f.debugView;
        cb.weather[0] = f.wetness; cb.weather[1] = f.snow; cb.weather[2] = (float)f.precipitation; cb.weather[3] = f.precipIntensity;
        cb.screen[0] = (float)w_; cb.screen[1] = (float)h_; cb.screen[2] = 1.0f / w_; cb.screen[3] = 1.0f / h_;
        cb.cascade[0] = cascadeTexel_[0]; cb.cascade[1] = cascadeTexel_[1]; cb.cascade[2] = cascadeTexel_[2];
        cb.cascade[3] = 1.0f / (shadowSize_ * 2);
        set4(cb.grade0, f.gradeShadows, f.saturation);
        set4(cb.grade1, f.gradeHighlights, f.contrast);
        cb.post0[0] = f.vignette; cb.post0[1] = f.chromatic; cb.post0[2] = f.grain; cb.post0[3] = f.speedBlur;
        cb.post1[0] = ssrOn_ ? f.ssr : 0.0f; cb.post1[1] = f.lightScatter;
        cb.post1[2] = f.heightFog; cb.post1[3] = std::max(f.heightFogFalloff, 0.001f);
        for (int k = 0; k < n; k++) {
            const Light& l = f.lights[k];
            set4(cb.lights[k].posRange, l.pos, l.range);
            set4(cb.lights[k].colorOuter, l.color, l.spotCosOuter);
            set4(cb.lights[k].dirInner, normalize(l.dir), l.spotCosInner);
        }
        glBindBuffer(GL_UNIFORM_BUFFER, ubFrame_);
        glBufferData(GL_UNIFORM_BUFFER, sizeof(cb), &cb, GL_DYNAMIC_DRAW);
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, ubFrame_);
        glBindBufferBase(GL_UNIFORM_BUFFER, 2, ubPost_);
        camRight_ = right;
        camUp_ = cup;
    }

    static void extractPlanes(const Mat4& M, Plane out[6]) {
        auto col = [&](int j) { return Vec4{M.m[0 * 4 + j], M.m[1 * 4 + j], M.m[2 * 4 + j], M.m[3 * 4 + j]}; };
        Vec4 c0 = col(0), c1 = col(1), c2 = col(2), c3 = col(3);
        Vec4 p[6] = {{c3.x + c0.x, c3.y + c0.y, c3.z + c0.z, c3.w + c0.w}, {c3.x - c0.x, c3.y - c0.y, c3.z - c0.z, c3.w - c0.w},
                     {c3.x + c1.x, c3.y + c1.y, c3.z + c1.z, c3.w + c1.w}, {c3.x - c1.x, c3.y - c1.y, c3.z - c1.z, c3.w - c1.w},
                     {c2.x, c2.y, c2.z, c2.w},                             {c3.x - c2.x, c3.y - c2.y, c3.z - c2.z, c3.w - c2.w}};
        for (int i = 0; i < 6; i++) {
            float l = std::sqrt(p[i].x * p[i].x + p[i].y * p[i].y + p[i].z * p[i].z);
            out[i] = {p[i].x / l, p[i].y / l, p[i].z / l, p[i].w / l};
        }
    }

    bool visible(const Draw& d, const Plane* planes) const {
        const Bounds& b = meshes_[d.mesh].bounds;
        if (!b.valid()) return false;
        Vec3 c = transformPoint(d.world, b.center());
        Vec3 e = b.extent();
        const float* m = d.world.m;
        Vec3 we{std::fabs(m[0]) * e.x + std::fabs(m[4]) * e.y + std::fabs(m[8]) * e.z,
                std::fabs(m[1]) * e.x + std::fabs(m[5]) * e.y + std::fabs(m[9]) * e.z,
                std::fabs(m[2]) * e.x + std::fabs(m[6]) * e.y + std::fabs(m[10]) * e.z};
        for (int i = 0; i < 6; i++) {
            const Plane& p = planes[i];
            float dist = p.a * c.x + p.b * c.y + p.c * c.z + p.d;
            float r = std::fabs(p.a) * we.x + std::fabs(p.b) * we.y + std::fabs(p.c) * we.z;
            if (dist + r < 0) return false;
        }
        return true;
    }

    // All per-object constants of the frame go into one uniform buffer,
    // uploaded once; each draw binds its slice (much cheaper on mobile
    // drivers than one buffer update per draw).
    struct Item { int draw; int sub; int material; size_t offset; };

    size_t pushObject(const ObjectUB& ob) {
        size_t stride = (sizeof(ObjectUB) + uboAlign_ - 1) / uboAlign_ * uboAlign_;
        size_t off = objData_.size();
        objData_.resize(off + stride);
        memcpy(&objData_[off], &ob, sizeof(ob));
        return off;
    }

    void buildObjectData() {
        objData_.clear();
        for (auto& v : shadowItems_) v.clear();
        sceneItems_.clear();
        for (int di = 0; di < (int)draws_.size(); di++) {
            const Draw& d = draws_[di];
            if (shadowsOn_ && d.p.castShadow) {
                size_t off = (size_t)-1;
                for (int c = 0; c < numCascades_; c++) {
                    if (!visible(d, shadowFrustum_[c])) continue;
                    if (off == (size_t)-1) {
                        ObjectUB ob = {};
                        memcpy(ob.world, d.world.m, 64);
                        off = pushObject(ob);
                    }
                    const GpuMesh& m = meshes_[d.mesh];
                    for (int si = 0; si < (int)m.sub.size(); si++) {
                        const SubMesh& s = m.sub[si];
                        int mi = d.p.materialOverride >= 0 ? d.p.materialOverride : s.material;
                        if (mi >= 0 && mi < (int)materials_.size() && !materials_[mi].castShadow) continue;
                        if (d.p.skipMaterialId >= 0 && s.material == d.p.skipMaterialId) continue;
                        shadowItems_[c].push_back({di, si, mi, off});
                    }
                }
            }
            if (!visible(d, frustum_)) continue;
            const GpuMesh& m = meshes_[d.mesh];
            for (int si = 0; si < (int)m.sub.size(); si++) {
                const SubMesh& s = m.sub[si];
                if (d.p.skipMaterialId >= 0 && s.material == d.p.skipMaterialId) continue;
                int mi = d.p.materialOverride >= 0 ? d.p.materialOverride : s.material;
                if (d.p.remapFrom >= 0 && s.material == d.p.remapFrom) mi = d.p.remapTo;
                const Material& mat = (mi >= 0 && mi < (int)materials_.size()) ? materials_[mi] : defaultMat_;
                ObjectUB ob = {};
                memcpy(ob.world, d.world.m, 64);
                set4(ob.albedo, mat.albedo, mat.roughness);
                set4(ob.emissive, mat.emissive * d.p.emissiveScale, mat.metallic);
                bool hasTex = mat.texture >= 0 && mat.texture < (int)textures_.size();
                ob.params[0] = mat.reflect;
                ob.params[1] = mat.uvScale;
                ob.params[2] = hasTex ? mat.textureMode : 0.0f;
                ob.params[3] = mat.snowCover;
                ob.tint[0] = d.p.tint.x; ob.tint[1] = d.p.tint.y; ob.tint[2] = d.p.tint.z; ob.tint[3] = d.p.tint.w;
                sceneItems_.push_back({di, si, mi, pushObject(ob)});
            }
        }
        if (objData_.empty()) objData_.resize(uboAlign_ > 256 ? uboAlign_ : 256);
        glBindBuffer(GL_UNIFORM_BUFFER, ubObject_);
        if (objData_.size() > objCapacity_) {
            objCapacity_ = objData_.size() * 3 / 2;
            glBufferData(GL_UNIFORM_BUFFER, objCapacity_, nullptr, GL_DYNAMIC_DRAW);
        } else {
            glBufferData(GL_UNIFORM_BUFFER, objCapacity_, nullptr, GL_DYNAMIC_DRAW);  // orphan
        }
        glBufferSubData(GL_UNIFORM_BUFFER, 0, objData_.size(), objData_.data());
    }

    void renderShadows() {
        glBindFramebuffer(GL_FRAMEBUFFER, shadowFBO_);
        glViewport(0, 0, shadowSize_ * 2, shadowSize_ * 2);
        glDepthMask(GL_TRUE);
        glClear(GL_DEPTH_BUFFER_BIT);
        if (!shadowsOn_) return;
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(2.0f, 2.0f);
        glUseProgram(progShadow_.id);
        for (int c = 0; c < numCascades_; c++) {
            glViewport((c % 2) * shadowSize_, (c / 2) * shadowSize_, shadowSize_, shadowSize_);
            glUniform1i(cascadeLoc_, c);
            int lastMesh = -1;
            size_t lastOff = (size_t)-1;
            for (const Item& it : shadowItems_[c]) {
                const Draw& d = draws_[it.draw];
                const GpuMesh& m = meshes_[d.mesh];
                if (d.mesh != lastMesh) { glBindVertexArray(m.vao); lastMesh = d.mesh; }
                if (it.offset != lastOff) {
                    glBindBufferRange(GL_UNIFORM_BUFFER, 1, ubObject_, it.offset, sizeof(ObjectUB));
                    lastOff = it.offset;
                }
                const SubMesh& s = m.sub[it.sub];
                glDrawElements(GL_TRIANGLES, s.count, GL_UNSIGNED_INT, (void*)(size_t)(s.start * 4));
                drawCalls_++;
            }
        }
        glDisable(GL_POLYGON_OFFSET_FILL);
    }

    void renderScene() {
        glBindFramebuffer(GL_FRAMEBUFFER, sceneFBO_);
        glViewport(0, 0, sw_, sh_);
        GLenum both[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
        glDrawBuffers(2, both);
        glDepthMask(GL_TRUE);
        glClearColor(0, 0, 0, 30000.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDisable(GL_BLEND);
        glFrontFace(GL_CW);  // the engine's meshes are clockwise like Direct3D
        glCullFace(GL_BACK);
        glUseProgram(progMain_.id);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, shadowTex_);
        glActiveTexture(GL_TEXTURE0);

        int lastMesh = -1, lastTex = -1, lastCull = -1;
        for (const Item& it : sceneItems_) {
            const Draw& d = draws_[it.draw];
            const GpuMesh& m = meshes_[d.mesh];
            if (d.mesh != lastMesh) { glBindVertexArray(m.vao); lastMesh = d.mesh; }
            const Material& mat = (it.material >= 0 && it.material < (int)materials_.size()) ? materials_[it.material] : defaultMat_;
            int tex = (mat.texture >= 0 && mat.texture < (int)textures_.size()) ? mat.texture : whiteTex_;
            if (tex != lastTex) { glBindTexture(GL_TEXTURE_2D, textures_[tex]); lastTex = tex; }
            int cull = mat.doubleSided ? 0 : 1;
            if (cull != lastCull) { if (cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE); lastCull = cull; }
            glBindBufferRange(GL_UNIFORM_BUFFER, 1, ubObject_, it.offset, sizeof(ObjectUB));
            const SubMesh& s = m.sub[it.sub];
            glDrawElements(GL_TRIANGLES, s.count, GL_UNSIGNED_INT, (void*)(size_t)(s.start * 4));
            drawCalls_++;
        }

        // Sky fills the pixels left at the far plane.
        glDisable(GL_CULL_FACE);
        glDepthMask(GL_FALSE);
        glDepthFunc(GL_LEQUAL);
        glUseProgram(progSky_.id);
        glBindVertexArray(vaoEmpty_);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        drawCalls_++;

        // Transparent passes write colour only and keep the depth stored in alpha.
        GLenum first[2] = {GL_COLOR_ATTACHMENT0, GL_NONE};
        glDrawBuffers(2, first);
        renderParticles();
        renderPrecipitation();
        glDrawBuffers(2, both);

        glDepthMask(GL_TRUE);
        if (msaa_ > 1) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, sceneFBO_);
            glReadBuffer(GL_COLOR_ATTACHMENT0);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, hdr_.fbo);
            glBlitFramebuffer(0, 0, sw_, sh_, 0, 0, sw_, sh_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            if (ssrOn_) {
                glReadBuffer(GL_COLOR_ATTACHMENT1);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gbuf_.fbo);
                glBlitFramebuffer(0, 0, sw_, sh_, 0, 0, sw_, sh_, GL_COLOR_BUFFER_BIT, GL_NEAREST);
            }
            glReadBuffer(GL_COLOR_ATTACHMENT0);
        }
        // Tell tilers the depth buffer need not be written back to memory.
        glBindFramebuffer(GL_FRAMEBUFFER, sceneFBO_);
        GLenum discard[3] = {GL_DEPTH_ATTACHMENT, GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
        glInvalidateFramebuffer(GL_FRAMEBUFFER, msaa_ > 1 ? 3 : 1, discard);
    }

    void renderParticles() {
        if (particles_.empty()) return;
        int n = (int)particles_.size();
        if (n > MAX_PARTICLES) n = MAX_PARTICLES;
        partVerts_.resize(n * 4);
        for (int k = 0; k < n; k++) {
            const Particle& p = particles_[k];
            float c = std::cos(p.rot), s = std::sin(p.rot);
            Vec3 r = (camRight_ * c + camUp_ * s) * p.size;
            Vec3 u = (camUp_ * c - camRight_ * s) * p.size;
            Vec3 corners[4] = {p.pos - r - u, p.pos - r + u, p.pos + r + u, p.pos + r - u};
            float uvs[4][2] = {{0, 1}, {0, 0}, {1, 0}, {1, 1}};
            for (int j = 0; j < 4; j++) {
                ParticleVertex& pv = partVerts_[k * 4 + j];
                pv.p[0] = corners[j].x; pv.p[1] = corners[j].y; pv.p[2] = corners[j].z;
                pv.uv[0] = uvs[j][0]; pv.uv[1] = uvs[j][1];
                pv.c[0] = p.color.x; pv.c[1] = p.color.y; pv.c[2] = p.color.z; pv.c[3] = p.alpha;
            }
        }
        glBindVertexArray(vaoParticles_);
        glBindBuffer(GL_ARRAY_BUFFER, vbParticles_);
        glBufferData(GL_ARRAY_BUFFER, sizeof(ParticleVertex) * 4 * MAX_PARTICLES, nullptr, GL_STREAM_DRAW);
        glBufferSubData(GL_ARRAY_BUFFER, 0, partVerts_.size() * sizeof(ParticleVertex), partVerts_.data());
        glUseProgram(progParticle_.id);
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        glDrawElements(GL_TRIANGLES, n * 6, GL_UNSIGNED_INT, nullptr);
        drawCalls_++;
        glDisable(GL_BLEND);
    }

    void renderPrecipitation() {
        if (fs_.precipitation <= 0 || fs_.precipIntensity <= 0.01f) return;
        int maxQuads = fs_.precipitation == 2 ? 9000 : 12000;
        maxQuads = (int)(maxQuads * precipScale_);
        int n = (int)(maxQuads * clampf(fs_.precipIntensity, 0, 1));
        glBindVertexArray(vaoQuadsOnly_);
        glUseProgram(progPrecip_.id);
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        glDrawElements(GL_TRIANGLES, n * 6, GL_UNSIGNED_INT, nullptr);
        drawCalls_++;
        glDisable(GL_BLEND);
    }

    void postPass(GLuint fbo, int w, int h, const Program& p, GLuint a, GLuint b, int srcW, int srcH, GLuint c = 0) {
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glViewport(0, 0, w, h);
        float pp[4] = {(float)srcW, (float)srcH, 1.0f / srcW, 1.0f / srcH};
        glBindBuffer(GL_UNIFORM_BUFFER, ubPost_);
        glBufferData(GL_UNIFORM_BUFFER, 16, pp, GL_DYNAMIC_DRAW);
        glUseProgram(p.id);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, c);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, b);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, a);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        drawCalls_++;
    }

    void renderPost() {
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glBindVertexArray(vaoEmpty_);
        GLuint scene = hdr_.tex;
        if (ssrOn_) {
            // Reflections at half resolution, then smeared mostly vertically like real
            // reflections on a wet road, then added to the scene.
            postPass(ssrA_.fbo, hw_, hh_, progSSR_, hdr_.tex, gbuf_.tex, sw_, sh_);
            glUseProgram(progBlur_.id);
            glUniform2f(blurDirLoc_, 0.6f, 0);
            postPass(ssrB_.fbo, hw_, hh_, progBlur_, ssrA_.tex, 0, hw_, hh_);
            glUniform2f(blurDirLoc_, 0, 2.2f);
            postPass(ssrA_.fbo, hw_, hh_, progBlur_, ssrB_.tex, 0, hw_, hh_);
            postPass(sceneB_.fbo, sw_, sh_, progCombine_, hdr_.tex, ssrA_.tex, sw_, sh_);
            scene = sceneB_.tex;
        }
        postPass(bloomA_.fbo, bw_, bh_, progBright_, scene, 0, sw_, sh_);
        glUseProgram(progBlur_.id);
        glUniform2f(blurDirLoc_, 1, 0);
        postPass(bloomB_.fbo, bw_, bh_, progBlur_, bloomA_.tex, 0, bw_, bh_);
        glUniform2f(blurDirLoc_, 0, 1);
        postPass(bloomA_.fbo, bw_, bh_, progBlur_, bloomB_.tex, 0, bw_, bh_);
        // wide glow: 1/16 resolution
        postPass(bloomC_.fbo, cw_, ch_, progDown_, bloomA_.tex, 0, bw_, bh_);
        glUseProgram(progBlur_.id);
        glUniform2f(blurDirLoc_, 1, 0);
        postPass(bloomD_.fbo, cw_, ch_, progBlur_, bloomC_.tex, 0, cw_, ch_);
        glUniform2f(blurDirLoc_, 0, 1);
        postPass(bloomC_.fbo, cw_, ch_, progBlur_, bloomD_.tex, 0, cw_, ch_);
        postPass(0, w_, h_, progTonemap_, scene, bloomA_.tex, sw_, sh_, bloomC_.tex);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
    }

    void pushQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, Vec4 c) {
        if (uiVerts_.size() / 4 >= (size_t)MAX_UI_QUADS) return;
        float k = uiScale_;
        x0 *= k; y0 *= k; x1 *= k; y1 *= k;
        UIVertex q[4] = {{{x0, y0}, {u0, v0}, {c.x, c.y, c.z, c.w}},
                         {{x1, y0}, {u1, v0}, {c.x, c.y, c.z, c.w}},
                         {{x1, y1}, {u1, v1}, {c.x, c.y, c.z, c.w}},
                         {{x0, y1}, {u0, v1}, {c.x, c.y, c.z, c.w}}};
        uiVerts_.insert(uiVerts_.end(), q, q + 4);
    }

    void renderUI() {
        if (uiVerts_.empty()) return;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, w_, h_);
        glBindVertexArray(vaoUI_);
        glBindBuffer(GL_ARRAY_BUFFER, vbUI_);
        glBufferData(GL_ARRAY_BUFFER, sizeof(UIVertex) * 4 * MAX_UI_QUADS, nullptr, GL_STREAM_DRAW);
        glBufferSubData(GL_ARRAY_BUFFER, 0, uiVerts_.size() * sizeof(UIVertex), uiVerts_.data());
        glUseProgram(progUI_.id);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, fontTex_);
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDisable(GL_DEPTH_TEST);
        glDrawElements(GL_TRIANGLES, (GLsizei)(uiVerts_.size() / 4 * 6), GL_UNSIGNED_INT, nullptr);
        drawCalls_++;
        glDisable(GL_BLEND);
    }

    int glyph(uint32_t cp) const {
        for (int g = 0; g < FONT_GLYPHS; g++)
            if (FONT_CODEPOINTS[g] == cp) return g;
        return glyph('?');
    }

    void writeScreenshot(const char* path) {
        int w = w_, h = h_;
        std::vector<uint8_t> px((size_t)w * h * 4);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        FILE* f = fopen(path, "wb");
        if (!f) return;
        int row = (w * 3 + 3) & ~3;
        uint32_t size = 54 + row * h;
        uint8_t hdr[54] = {'B', 'M'};
        memcpy(hdr + 2, &size, 4);
        uint32_t off = 54, hs = 40, planesBpp = 1 | (24 << 16), img = row * h;
        memcpy(hdr + 10, &off, 4);
        memcpy(hdr + 14, &hs, 4);
        memcpy(hdr + 18, &w, 4);
        memcpy(hdr + 22, &h, 4);
        memcpy(hdr + 26, &planesBpp, 4);
        memcpy(hdr + 34, &img, 4);
        fwrite(hdr, 1, 54, f);
        std::vector<uint8_t> line(row, 0);
        for (int y = 0; y < h; y++) {  // GL rows are already bottom-up, like BMP
            const uint8_t* src = &px[(size_t)y * w * 4];
            for (int x = 0; x < w; x++) {
                line[x * 3 + 0] = src[x * 4 + 2];
                line[x * 3 + 1] = src[x * 4 + 1];
                line[x * 3 + 2] = src[x * 4 + 0];
            }
            fwrite(line.data(), 1, row, f);
        }
        fclose(f);
    }

    // ------------------------------------------------------------ state
    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLContext context_ = EGL_NO_CONTEXT;
    EGLSurface surface_ = EGL_NO_SURFACE;
    EGLConfig config_ = nullptr;
    bool pbuffer_ = false;

    int w_ = 0, h_ = 0, sw_ = 0, sh_ = 0, bw_ = 0, bh_ = 0, cw_ = 0, ch_ = 0, hw_ = 0, hh_ = 0, msaa_ = 1, msaaWanted_ = 1;
    bool ssrEnabled_ = true, cascadesEnabled_ = true, ssrOn_ = false;
    int numCascades_ = CASCADES;
    float cascadeTexel_[CASCADES] = {};
    float renderScale_ = 1.0f;
    float precipScale_ = 0.6f;
#ifdef __ANDROID__
    int shadowSize_ = 1024;
#else
    int shadowSize_ = 2048;
#endif
    GLint uboAlign_ = 256;
    GLenum hdrFormat_ = GL_RGBA16F;
    bool floatRT_ = true, anisotropy_ = false;
    std::string deviceName_;

    Program progMain_, progShadow_, progSky_, progParticle_, progPrecip_, progBright_, progBlur_, progTonemap_, progUI_;
    Program progDown_, progSSR_, progCombine_;
    GLint blurDirLoc_ = -1, cascadeLoc_ = -1;
    GLuint ubFrame_ = 0, ubObject_ = 0, ubPost_ = 0;
    size_t objCapacity_ = 0;
    GLuint ibQuads_ = 0, vbParticles_ = 0, vbUI_ = 0;
    GLuint vaoParticles_ = 0, vaoUI_ = 0, vaoEmpty_ = 0, vaoQuadsOnly_ = 0;
    GLuint fontTex_ = 0, shadowTex_ = 0, shadowFBO_ = 0;
    GLuint sceneFBO_ = 0, msColorRB_ = 0, msGbufRB_ = 0, depthRB_ = 0;
    Target hdr_, gbuf_, bloomA_, bloomB_, bloomC_, bloomD_, ssrA_, ssrB_, sceneB_;

    std::vector<GpuMesh> meshes_;
    std::vector<GLuint> textures_;
    std::vector<Material> materials_;
    Material defaultMat_;
    int whiteTex_ = 0;

    FrameSettings fs_;
    std::vector<Draw> draws_;
    std::vector<Particle> particles_;
    std::vector<ParticleVertex> partVerts_;
    std::vector<UIVertex> uiVerts_;
    std::vector<uint8_t> objData_;
    std::vector<Item> shadowItems_[CASCADES], sceneItems_;
    Mat4 view_ = identity(), proj_ = identity(), viewProj_ = identity(), shadowVP_[CASCADES] = {identity(), identity(), identity()};
    Plane frustum_[6] = {}, shadowFrustum_[CASCADES][6] = {};
    Vec3 camRight_, camUp_;
    bool shadowsOn_ = true;
    int drawCalls_ = 0;
    std::string shotPath_;
};

}  // namespace

std::unique_ptr<Renderer> createRendererGLES3() { return std::unique_ptr<Renderer>(new RendererGLES3()); }
