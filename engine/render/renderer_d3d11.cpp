// Direct3D 11 backend.
// Pipeline per frame: cascaded sun shadows (2x2 atlas) -> HDR opaque pass + normal /
// roughness target (MSAA) -> sky -> particles -> resolve -> screen-space reflections
// (1/2 res) -> bloom (1/4 and 1/16 res) -> ACES tonemap + grading -> UI -> present.
#include "renderer.h"

#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>

#include <cstdio>
#include <cstring>
#include <string>

#include "font_data.h"
#include "shaders_d3d11.h"

namespace {

template <class T> struct Com {
    T* p = nullptr;
    Com() {}
    ~Com() { reset(); }
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    void reset() { if (p) { p->Release(); p = nullptr; } }
    T** put() { reset(); return &p; }
    T* get() const { return p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

struct LightGPU { float posRange[4], colorOuter[4], dirInner[4]; };

const int CASCADES = 3;

struct FrameCB {
    float viewProj[16];
    float shadowVP[CASCADES][16];
    float camPos[4], sunDir[4], sunColor[4], ambSky[4], ambGround[4], skyZenith[4], skyHorizon[4], fogColor[4];
    float camRight[4], camUp[4], camFwd[4], screen[4];
    float debug[4];
    float weather[4];
    float cascade[4], grade0[4], grade1[4], post0[4], post1[4];
    LightGPU lights[MAX_LIGHTS];
};

struct ObjectCB {
    float world[16];
    float albedo[4], emissive[4], params[4], tint[4];
};

struct ParticleVertex { float p[3]; float uv[2]; float c[4]; };
struct UIVertex { float p[2]; float uv[2]; float c[4]; };

const int SHADOW_SIZE = 2048;  // per cascade; the atlas is twice that each way
const int MAX_PARTICLES = 6000;
const int MAX_UI_QUADS = 12000;

void set4(float* d, Vec3 v, float w) { d[0] = v.x; d[1] = v.y; d[2] = v.z; d[3] = w; }

struct Plane { float a, b, c, d; };

class RendererD3D11 : public Renderer {
public:
    ~RendererD3D11() override {
        for (auto& m : meshes_) { if (m.vb) m.vb->Release(); if (m.ib) m.ib->Release(); }
        for (auto& t : textures_) { if (t) t->Release(); }
    }

    bool init(void* hwnd, int w, int h, int msaa) override {
        DXGI_SWAP_CHAIN_DESC sd = {};
        sd.BufferDesc.Width = w;
        sd.BufferDesc.Height = h;
        sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.OutputWindow = (HWND)hwnd;
        sd.Windowed = TRUE;
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
        D3D_FEATURE_LEVEL got;
        HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 1, D3D11_SDK_VERSION,
                                                   &sd, swap_.put(), dev_.put(), &got, ctx_.put());
        if (FAILED(hr)) {
            hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 1, D3D11_SDK_VERSION, &sd,
                                               swap_.put(), dev_.put(), &got, ctx_.put());
            if (FAILED(hr)) return fail("D3D11CreateDeviceAndSwapChain", hr);
            deviceName_ = "WARP (software)";
        } else {
            deviceName_ = "Direct3D 11";
        }

        UINT q = 0;
        msaa_ = msaa < 1 ? 1 : msaa;
        while (msaa_ > 1 && (FAILED(dev_->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT, msaa_, &q)) || q == 0))
            msaa_ /= 2;

        if (!compileShaders()) return false;
        createStates();
        createBuffers();
        createFont();
        createShadowMap();
        // 1x1 white texture used when a material has none.
        uint8_t white[4] = {255, 255, 255, 255};
        whiteTex_ = createTexture(white, 1, 1, false, true);
        if (!createTargets(w, h)) return false;
        return true;
    }

    void resize(int w, int h) override {
        if (w <= 0 || h <= 0 || (w == w_ && h == h_)) return;
        ctx_->OMSetRenderTargets(0, nullptr, nullptr);
        ctx_->ClearState();
        backRTV_.reset();
        if (FAILED(swap_->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0))) return;
        createTargets(w, h);
    }

    int width() const override { return w_; }
    int height() const override { return h_; }
    const char* deviceName() const override { return deviceName_.c_str(); }
    int drawCallsLastFrame() const override { return drawCalls_; }

    int createTexture(const uint8_t* rgba, int w, int h, bool mips, bool wrap) override {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w; td.Height = h;
        td.MipLevels = mips ? 0 : 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | (mips ? D3D11_BIND_RENDER_TARGET : 0);
        td.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
        Com<ID3D11Texture2D> tex;
        D3D11_SUBRESOURCE_DATA init = {rgba, (UINT)(w * 4), 0};
        HRESULT hr = dev_->CreateTexture2D(&td, mips ? nullptr : &init, tex.put());
        if (FAILED(hr)) return -1;
        ID3D11ShaderResourceView* srv = nullptr;
        if (FAILED(dev_->CreateShaderResourceView(tex.get(), nullptr, &srv))) return -1;
        if (mips) {
            ctx_->UpdateSubresource(tex.get(), 0, nullptr, rgba, w * 4, 0);
            ctx_->GenerateMips(srv);
        }
        (void)wrap;
        textures_.push_back(srv);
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
        D3D11_BUFFER_DESC bd = {};
        D3D11_SUBRESOURCE_DATA sd = {};
        bd.Usage = D3D11_USAGE_IMMUTABLE;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.ByteWidth = (UINT)(src->v.size() * sizeof(Vertex));
        sd.pSysMem = src->v.data();
        if (FAILED(dev_->CreateBuffer(&bd, &sd, &m.vb))) return -1;
        bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        bd.ByteWidth = (UINT)(src->i.size() * sizeof(uint32_t));
        sd.pSysMem = src->i.data();
        if (FAILED(dev_->CreateBuffer(&bd, &sd, &m.ib))) { m.vb->Release(); return -1; }
        for (const SubMesh& s : src->sub)
            if (s.count) m.sub.push_back(s);
        m.bounds = src->bounds();
        meshes_.push_back(m);
        return (int)meshes_.size() - 1;
    }

    void destroyMesh(int id) override {
        if (id < 0 || id >= (int)meshes_.size()) return;
        GpuMesh& m = meshes_[id];
        if (m.vb) m.vb->Release();
        if (m.ib) m.ib->Release();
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
        if (mesh < 0 || mesh >= (int)meshes_.size() || !meshes_[mesh].vb) return;
        draws_.push_back({mesh, world, p});
    }

    void drawParticles(const std::vector<Particle>& ps) override {
        particles_.insert(particles_.end(), ps.begin(), ps.end());
    }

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
        setupFrame();
        renderShadows();
        renderScene();
        renderPost();
        renderUI();
        if (!shotPath_.empty()) { writeScreenshot(shotPath_.c_str()); shotPath_.clear(); }
        if (present) swap_->Present(1, 0);
    }

private:
    struct GpuMesh {
        ID3D11Buffer* vb = nullptr;
        ID3D11Buffer* ib = nullptr;
        std::vector<SubMesh> sub;
        Bounds bounds;
    };
    struct Draw {
        int mesh;
        Mat4 world;
        DrawParams p;
    };

    // ------------------------------------------------------------ setup
    bool fail(const char* what, HRESULT hr) {
        char buf[256];
        snprintf(buf, sizeof(buf), "%s failed (0x%08lX)", what, (unsigned long)hr);
        MessageBoxA(nullptr, buf, "Renderer error", MB_ICONERROR);
        return false;
    }

    bool compile(const char* entry, const char* target, Com<ID3DBlob>& out) {
        Com<ID3DBlob> err;
        HRESULT hr = D3DCompile(kShaderSource, strlen(kShaderSource), "engine.hlsl", nullptr, nullptr, entry, target,
                                D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out.put(), err.put());
        if (FAILED(hr)) {
            std::string msg = std::string("Shader ") + entry + ":\n" + (err ? (const char*)err->GetBufferPointer() : "unknown error");
            MessageBoxA(nullptr, msg.c_str(), "Shader compile error", MB_ICONERROR);
            OutputDebugStringA(msg.c_str());
            fprintf(stderr, "%s\n", msg.c_str());
            return false;
        }
        return true;
    }

    bool vs(const char* e, Com<ID3D11VertexShader>& s, Com<ID3DBlob>* keep = nullptr) {
        Com<ID3DBlob> b;
        if (!compile(e, "vs_5_0", b)) return false;
        if (FAILED(dev_->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, s.put()))) return false;
        if (keep) { keep->reset(); keep->p = b.p; b.p = nullptr; }
        return true;
    }
    bool ps(const char* e, Com<ID3D11PixelShader>& s) {
        Com<ID3DBlob> b;
        if (!compile(e, "ps_5_0", b)) return false;
        return SUCCEEDED(dev_->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, s.put()));
    }

    bool compileShaders() {
        Com<ID3DBlob> meshBlob, partBlob, uiBlob;
        if (!vs("VSMain", vsMain_, &meshBlob) || !ps("PSMain", psMain_) || !vs("VSShadow", vsShadow_) ||
            !vs("VSSky", vsSky_) || !ps("PSSky", psSky_) || !vs("VSParticle", vsParticle_, &partBlob) ||
            !ps("PSParticle", psParticle_) || !vs("VSFull", vsFull_) || !ps("PSBright", psBright_) ||
            !ps("PSBlurH", psBlurH_) || !ps("PSBlurV", psBlurV_) || !ps("PSTonemap", psTonemap_) ||
            !vs("VSUI", vsUI_, &uiBlob) || !ps("PSUI", psUI_) || !vs("VSPrecip", vsPrecip_) || !ps("PSPrecip", psPrecip_) ||
            !ps("PSDown", psDown_) || !ps("PSBlurRH", psBlurRH_) || !ps("PSBlurRV", psBlurRV_) || !ps("PSSSR", psSSR_) ||
            !ps("PSCombine", psCombine_))
            return false;
        D3D11_INPUT_ELEMENT_DESC meshIL[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (FAILED(dev_->CreateInputLayout(meshIL, 4, meshBlob->GetBufferPointer(), meshBlob->GetBufferSize(), ilMesh_.put())))
            return false;
        D3D11_INPUT_ELEMENT_DESC partIL[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (FAILED(dev_->CreateInputLayout(partIL, 3, partBlob->GetBufferPointer(), partBlob->GetBufferSize(), ilParticle_.put())))
            return false;
        D3D11_INPUT_ELEMENT_DESC uiIL[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        if (FAILED(dev_->CreateInputLayout(uiIL, 3, uiBlob->GetBufferPointer(), uiBlob->GetBufferSize(), ilUI_.put())))
            return false;
        return true;
    }

    void createStates() {
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_BACK;
        rd.DepthClipEnable = TRUE;
        rd.MultisampleEnable = TRUE;
        rd.AntialiasedLineEnable = FALSE;
        dev_->CreateRasterizerState(&rd, rsBack_.put());
        rd.CullMode = D3D11_CULL_NONE;
        dev_->CreateRasterizerState(&rd, rsNone_.put());
        rd.MultisampleEnable = FALSE;
        rd.SlopeScaledDepthBias = 2.0f;
        rd.DepthBiasClamp = 0.01f;
        dev_->CreateRasterizerState(&rd, rsShadow_.put());

        D3D11_DEPTH_STENCIL_DESC dd = {};
        dd.DepthEnable = TRUE;
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        dd.DepthFunc = D3D11_COMPARISON_LESS;
        dev_->CreateDepthStencilState(&dd, dsWrite_.put());
        dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
        dd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
        dev_->CreateDepthStencilState(&dd, dsRead_.put());
        dd.DepthEnable = FALSE;
        dev_->CreateDepthStencilState(&dd, dsOff_.put());

        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        dev_->CreateBlendState(&bd, bsAlpha_.put());
        // Transparent effects keep the linear depth stored in the HDR target's alpha.
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        dev_->CreateBlendState(&bd, bsKeepAlpha_.put());

        D3D11_SAMPLER_DESC s = {};
        s.Filter = D3D11_FILTER_ANISOTROPIC;
        s.MaxAnisotropy = 8;
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        s.MaxLOD = D3D11_FLOAT32_MAX;
        dev_->CreateSamplerState(&s, smpWrap_.put());
        s.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        dev_->CreateSamplerState(&s, smpClamp_.put());
        s.Filter = D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
        s.ComparisonFunc = D3D11_COMPARISON_LESS_EQUAL;
        s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_BORDER;
        s.BorderColor[0] = s.BorderColor[1] = s.BorderColor[2] = s.BorderColor[3] = 1.0f;
        dev_->CreateSamplerState(&s, smpShadow_.put());
    }

    void createBuffers() {
        auto cb = [&](UINT size, Com<ID3D11Buffer>& b) {
            D3D11_BUFFER_DESC bd = {};
            bd.Usage = D3D11_USAGE_DYNAMIC;
            bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
            bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
            bd.ByteWidth = (size + 15) & ~15u;
            dev_->CreateBuffer(&bd, nullptr, b.put());
        };
        cb(sizeof(FrameCB), cbFrame_);
        cb(sizeof(ObjectCB), cbObject_);
        cb(16, cbPost_);
        cb(16, cbCascade_);

        D3D11_BUFFER_DESC bd = {};
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        bd.ByteWidth = sizeof(ParticleVertex) * 4 * MAX_PARTICLES;
        dev_->CreateBuffer(&bd, nullptr, vbParticles_.put());
        bd.ByteWidth = sizeof(UIVertex) * 4 * MAX_UI_QUADS;
        dev_->CreateBuffer(&bd, nullptr, vbUI_.put());

        int maxQuads = MAX_UI_QUADS > MAX_PARTICLES ? MAX_UI_QUADS : MAX_PARTICLES;
        std::vector<uint32_t> idx(maxQuads * 6);
        for (int q = 0; q < maxQuads; q++) {
            uint32_t b = q * 4;
            uint32_t pat[6] = {b, b + 1, b + 2, b, b + 2, b + 3};
            memcpy(&idx[q * 6], pat, sizeof(pat));
        }
        D3D11_BUFFER_DESC ib = {};
        ib.Usage = D3D11_USAGE_IMMUTABLE;
        ib.BindFlags = D3D11_BIND_INDEX_BUFFER;
        ib.ByteWidth = (UINT)(idx.size() * 4);
        D3D11_SUBRESOURCE_DATA sd = {idx.data(), 0, 0};
        dev_->CreateBuffer(&ib, &sd, ibQuads_.put());
    }

    void createFont() {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = FONT_TEX_W; td.Height = FONT_TEX_H; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_IMMUTABLE;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA sd = {FONT_PIXELS, FONT_TEX_W, 0};
        Com<ID3D11Texture2D> t;
        dev_->CreateTexture2D(&td, &sd, t.put());
        dev_->CreateShaderResourceView(t.get(), nullptr, fontSRV_.put());
    }

    void createShadowMap() {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = td.Height = SHADOW_SIZE * 2;
        td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_TYPELESS;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        Com<ID3D11Texture2D> t;
        dev_->CreateTexture2D(&td, nullptr, t.put());
        D3D11_DEPTH_STENCIL_VIEW_DESC dv = {};
        dv.Format = DXGI_FORMAT_D32_FLOAT;
        dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        dev_->CreateDepthStencilView(t.get(), &dv, shadowDSV_.put());
        D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = DXGI_FORMAT_R32_FLOAT;
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sv.Texture2D.MipLevels = 1;
        dev_->CreateShaderResourceView(t.get(), &sv, shadowSRV_.put());
    }

    bool makeRT(int w, int h, DXGI_FORMAT f, int samples, Com<ID3D11Texture2D>& tex, Com<ID3D11RenderTargetView>& rtv,
                Com<ID3D11ShaderResourceView>* srv) {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = f;
        td.SampleDesc.Count = samples;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | (srv ? D3D11_BIND_SHADER_RESOURCE : 0);
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, tex.put()))) return false;
        if (FAILED(dev_->CreateRenderTargetView(tex.get(), nullptr, rtv.put()))) return false;
        if (srv && FAILED(dev_->CreateShaderResourceView(tex.get(), nullptr, srv->put()))) return false;
        return true;
    }

    bool createTargets(int w, int h) {
        w_ = w; h_ = h;
        Com<ID3D11Texture2D> back;
        HRESULT hr = swap_->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)back.put());
        if (FAILED(hr)) return fail("GetBuffer", hr);
        if (FAILED(dev_->CreateRenderTargetView(back.get(), nullptr, backRTV_.put()))) return false;

        const DXGI_FORMAT HDR = DXGI_FORMAT_R16G16B16A16_FLOAT;
        const DXGI_FORMAT GB = DXGI_FORMAT_R8G8B8A8_UNORM;
        if (msaa_ > 1) {
            if (!makeRT(w, h, HDR, msaa_, hdrMSTex_, hdrMSRTV_, nullptr)) return fail("HDR MSAA target", E_FAIL);
            if (!makeRT(w, h, GB, msaa_, gbufMSTex_, gbufMSRTV_, nullptr)) return fail("normal MSAA target", E_FAIL);
        } else {
            hdrMSTex_.reset();
            hdrMSRTV_.reset();
            gbufMSTex_.reset();
            gbufMSRTV_.reset();
        }
        if (!makeRT(w, h, HDR, 1, hdrTex_, hdrRTV_, &hdrSRV_)) return fail("HDR target", E_FAIL);
        if (!makeRT(w, h, GB, 1, gbufTex_, gbufRTV_, &gbufSRV_)) return fail("normal target", E_FAIL);
        if (!makeRT(w, h, HDR, 1, sceneBTex_, sceneBRTV_, &sceneBSRV_)) return false;
        bw_ = (w + 3) / 4; bh_ = (h + 3) / 4;
        if (!makeRT(bw_, bh_, HDR, 1, bloomTexA_, bloomRTVA_, &bloomSRVA_)) return false;
        if (!makeRT(bw_, bh_, HDR, 1, bloomTexB_, bloomRTVB_, &bloomSRVB_)) return false;
        cw_ = (bw_ + 3) / 4; ch_ = (bh_ + 3) / 4;
        if (!makeRT(cw_, ch_, HDR, 1, bloomTexC_, bloomRTVC_, &bloomSRVC_)) return false;
        if (!makeRT(cw_, ch_, HDR, 1, bloomTexD_, bloomRTVD_, &bloomSRVD_)) return false;
        hw_ = (w + 1) / 2; hh_ = (h + 1) / 2;
        if (!makeRT(hw_, hh_, HDR, 1, ssrTexA_, ssrRTVA_, &ssrSRVA_)) return false;
        if (!makeRT(hw_, hh_, HDR, 1, ssrTexB_, ssrRTVB_, &ssrSRVB_)) return false;

        D3D11_TEXTURE2D_DESC td = {};
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_D32_FLOAT;
        td.SampleDesc.Count = msaa_;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        Com<ID3D11Texture2D> depth;
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, depth.put()))) return fail("depth buffer", E_FAIL);
        if (FAILED(dev_->CreateDepthStencilView(depth.get(), nullptr, depthDSV_.put()))) return false;
        return true;
    }

    // ------------------------------------------------------------ frame
    void upload(ID3D11Buffer* b, const void* data, size_t n) {
        D3D11_MAPPED_SUBRESOURCE ms;
        if (SUCCEEDED(ctx_->Map(b, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            memcpy(ms.pData, data, n);
            ctx_->Unmap(b, 0);
        }
    }

    void setupFrame() {
        const FrameSettings& f = fs_;
        float aspect = (float)w_ / (float)(h_ > 0 ? h_ : 1);
        view_ = lookAtLH(f.camPos, f.camPos + f.camFwd, f.camUp);
        proj_ = perspectiveLH(f.fovY, aspect, f.zNear, f.zFar);
        viewProj_ = mul(view_, proj_);
        extractPlanes(viewProj_, frustum_);

        // Three shadow boxes (near one around the car, then 3x and 10x wider ahead of
        // the camera), each snapped to its texels to avoid shimmer.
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
            float texel = (ext * 2) / SHADOW_SIZE;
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
        if (!cascadesEnabled_)
            for (int c = 1; c < CASCADES; c++) { shadowVP_[c] = shadowVP_[0]; cascadeTexel_[c] = cascadeTexel_[0]; }
        shadowsOn_ = L.y < -0.02f;
        ssrOn_ = ssrEnabled_ && f.ssr > 0.001f;

        FrameCB cb = {};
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
        cb.cascade[3] = 1.0f / (SHADOW_SIZE * 2);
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
        upload(cbFrame_.get(), &cb, sizeof(cb));
        camRight_ = right;
        camUp_ = cup;

        ID3D11Buffer* cbs[4] = {cbFrame_.get(), cbObject_.get(), cbPost_.get(), cbCascade_.get()};
        ctx_->VSSetConstantBuffers(0, 4, cbs);
        ctx_->PSSetConstantBuffers(0, 4, cbs);
        ID3D11SamplerState* ss[3] = {smpWrap_.get(), smpShadow_.get(), smpClamp_.get()};
        ctx_->PSSetSamplers(0, 3, ss);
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

    void bindMesh(const GpuMesh& m) {
        UINT stride = sizeof(Vertex), off = 0;
        ctx_->IASetVertexBuffers(0, 1, &m.vb, &stride, &off);
        ctx_->IASetIndexBuffer(m.ib, DXGI_FORMAT_R32_UINT, 0);
    }

    void renderShadows() {
        ID3D11ShaderResourceView* nulls[3] = {nullptr, nullptr, nullptr};
        ctx_->PSSetShaderResources(0, 3, nulls);
        ctx_->OMSetRenderTargets(0, nullptr, shadowDSV_.get());
        ctx_->ClearDepthStencilView(shadowDSV_.get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        if (!shadowsOn_) return;
        ctx_->RSSetState(rsShadow_.get());
        ctx_->OMSetDepthStencilState(dsWrite_.get(), 0);
        ctx_->IASetInputLayout(ilMesh_.get());
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(vsShadow_.get(), nullptr, 0);
        ctx_->PSSetShader(nullptr, nullptr, 0);
        for (int c = 0; c < numCascades_; c++) {
            D3D11_VIEWPORT vp = {(float)((c % 2) * SHADOW_SIZE), (float)((c / 2) * SHADOW_SIZE), (float)SHADOW_SIZE, (float)SHADOW_SIZE, 0, 1};
            ctx_->RSSetViewports(1, &vp);
            int ci[4] = {c, 0, 0, 0};
            upload(cbCascade_.get(), ci, sizeof(ci));
            for (const Draw& d : draws_) {
                if (!d.p.castShadow || !visible(d, shadowFrustum_[c])) continue;
                const GpuMesh& m = meshes_[d.mesh];
                ObjectCB ob = {};
                memcpy(ob.world, d.world.m, 64);
                upload(cbObject_.get(), &ob, sizeof(ob));
                bindMesh(m);
                for (const SubMesh& s : m.sub) {
                    int mi = d.p.materialOverride >= 0 ? d.p.materialOverride : s.material;
                    if (mi >= 0 && mi < (int)materials_.size() && !materials_[mi].castShadow) continue;
                    if (d.p.skipMaterialId >= 0 && s.material == d.p.skipMaterialId) continue;
                    ctx_->DrawIndexed(s.count, s.start, 0);
                    drawCalls_++;
                }
            }
        }
    }

    void renderScene() {
        ID3D11RenderTargetView* rtvs[2] = {msaa_ > 1 ? hdrMSRTV_.get() : hdrRTV_.get(),
                                           msaa_ > 1 ? gbufMSRTV_.get() : gbufRTV_.get()};
        float clear[4] = {0, 0, 0, 30000.0f};
        float clearG[4] = {0.5f, 0.5f, 0, 1};
        ctx_->OMSetRenderTargets(2, rtvs, depthDSV_.get());
        ctx_->ClearRenderTargetView(rtvs[0], clear);
        ctx_->ClearRenderTargetView(rtvs[1], clearG);
        ctx_->ClearDepthStencilView(depthDSV_.get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
        D3D11_VIEWPORT vp = {0, 0, (float)w_, (float)h_, 0, 1};
        ctx_->RSSetViewports(1, &vp);
        ctx_->OMSetDepthStencilState(dsWrite_.get(), 0);
        ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        ctx_->IASetInputLayout(ilMesh_.get());
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(vsMain_.get(), nullptr, 0);
        ctx_->PSSetShader(psMain_.get(), nullptr, 0);
        ID3D11ShaderResourceView* sh = shadowSRV_.get();
        ctx_->PSSetShaderResources(1, 1, &sh);

        for (const Draw& d : draws_) {
            if (!visible(d, frustum_)) continue;
            const GpuMesh& m = meshes_[d.mesh];
            bindMesh(m);
            for (const SubMesh& s : m.sub) {
                if (d.p.skipMaterialId >= 0 && s.material == d.p.skipMaterialId) continue;
                int mi = d.p.materialOverride >= 0 ? d.p.materialOverride : s.material;
                if (d.p.remapFrom >= 0 && s.material == d.p.remapFrom) mi = d.p.remapTo;
                const Material& mat = (mi >= 0 && mi < (int)materials_.size()) ? materials_[mi] : defaultMat_;
                ObjectCB ob = {};
                memcpy(ob.world, d.world.m, 64);
                set4(ob.albedo, mat.albedo, mat.roughness);
                set4(ob.emissive, mat.emissive * d.p.emissiveScale, mat.metallic);
                bool hasTex = mat.texture >= 0 && mat.texture < (int)textures_.size();
                ob.params[0] = mat.reflect;
                ob.params[1] = mat.uvScale;
                ob.params[2] = hasTex ? mat.textureMode : 0.0f;
                ob.params[3] = mat.snowCover;
                ob.tint[0] = d.p.tint.x; ob.tint[1] = d.p.tint.y; ob.tint[2] = d.p.tint.z; ob.tint[3] = d.p.tint.w;
                upload(cbObject_.get(), &ob, sizeof(ob));
                ID3D11ShaderResourceView* t = textures_[hasTex ? mat.texture : whiteTex_];
                ctx_->PSSetShaderResources(0, 1, &t);
                ctx_->RSSetState(mat.doubleSided ? rsNone_.get() : rsBack_.get());
                ctx_->DrawIndexed(s.count, s.start, 0);
                drawCalls_++;
            }
        }

        // Sky fills the pixels left at the far plane.
        ctx_->OMSetDepthStencilState(dsRead_.get(), 0);
        ctx_->RSSetState(rsNone_.get());
        ctx_->IASetInputLayout(nullptr);
        ctx_->VSSetShader(vsSky_.get(), nullptr, 0);
        ctx_->PSSetShader(psSky_.get(), nullptr, 0);
        ctx_->Draw(3, 0);
        drawCalls_++;

        // Transparent effects draw into the colour target only.
        ctx_->OMSetRenderTargets(1, rtvs, depthDSV_.get());
        renderParticles();
        renderPrecipitation();
        ctx_->OMSetRenderTargets(0, nullptr, nullptr);

        if (msaa_ > 1) {
            ctx_->ResolveSubresource(hdrTex_.get(), 0, hdrMSTex_.get(), 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
            if (ssrOn_) ctx_->ResolveSubresource(gbufTex_.get(), 0, gbufMSTex_.get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM);
        }
    }

    void renderParticles() {
        if (particles_.empty()) return;
        int n = (int)particles_.size();
        if (n > MAX_PARTICLES) n = MAX_PARTICLES;
        D3D11_MAPPED_SUBRESOURCE ms;
        if (FAILED(ctx_->Map(vbParticles_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
        ParticleVertex* v = (ParticleVertex*)ms.pData;
        for (int k = 0; k < n; k++) {
            const Particle& p = particles_[k];
            float c = std::cos(p.rot), s = std::sin(p.rot);
            Vec3 r = (camRight_ * c + camUp_ * s) * p.size;
            Vec3 u = (camUp_ * c - camRight_ * s) * p.size;
            Vec3 corners[4] = {p.pos - r - u, p.pos - r + u, p.pos + r + u, p.pos + r - u};
            float uvs[4][2] = {{0, 1}, {0, 0}, {1, 0}, {1, 1}};
            for (int j = 0; j < 4; j++) {
                ParticleVertex& pv = v[k * 4 + j];
                pv.p[0] = corners[j].x; pv.p[1] = corners[j].y; pv.p[2] = corners[j].z;
                pv.uv[0] = uvs[j][0]; pv.uv[1] = uvs[j][1];
                pv.c[0] = p.color.x; pv.c[1] = p.color.y; pv.c[2] = p.color.z; pv.c[3] = p.alpha;
            }
        }
        ctx_->Unmap(vbParticles_.get(), 0);
        UINT stride = sizeof(ParticleVertex), off = 0;
        ID3D11Buffer* vb = vbParticles_.get();
        ctx_->IASetVertexBuffers(0, 1, &vb, &stride, &off);
        ctx_->IASetIndexBuffer(ibQuads_.get(), DXGI_FORMAT_R32_UINT, 0);
        ctx_->IASetInputLayout(ilParticle_.get());
        ctx_->VSSetShader(vsParticle_.get(), nullptr, 0);
        ctx_->PSSetShader(psParticle_.get(), nullptr, 0);
        ctx_->OMSetBlendState(bsKeepAlpha_.get(), nullptr, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dsRead_.get(), 0);
        ctx_->RSSetState(rsNone_.get());
        ctx_->DrawIndexed(n * 6, 0, 0);
        drawCalls_++;
        ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    }

    void renderPrecipitation() {
        if (fs_.precipitation <= 0 || fs_.precipIntensity <= 0.01f) return;
        int maxQuads = fs_.precipitation == 2 ? 9000 : 12000;
        int n = (int)(maxQuads * clampf(fs_.precipIntensity, 0, 1));
        ctx_->IASetInputLayout(nullptr);
        ctx_->IASetVertexBuffers(0, 0, nullptr, nullptr, nullptr);
        ctx_->IASetIndexBuffer(ibQuads_.get(), DXGI_FORMAT_R32_UINT, 0);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(vsPrecip_.get(), nullptr, 0);
        ctx_->PSSetShader(psPrecip_.get(), nullptr, 0);
        ctx_->OMSetBlendState(bsKeepAlpha_.get(), nullptr, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dsRead_.get(), 0);
        ctx_->RSSetState(rsNone_.get());
        ctx_->DrawIndexed(n * 6, 0, 0);
        drawCalls_++;
        ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    }

    void postPass(ID3D11RenderTargetView* rtv, int w, int h, ID3D11PixelShader* shader, ID3D11ShaderResourceView* a,
                  ID3D11ShaderResourceView* b, int srcW, int srcH, ID3D11ShaderResourceView* c = nullptr) {
        ID3D11ShaderResourceView* nulls[3] = {nullptr, nullptr, nullptr};
        ctx_->PSSetShaderResources(0, 3, nulls);
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        D3D11_VIEWPORT vp = {0, 0, (float)w, (float)h, 0, 1};
        ctx_->RSSetViewports(1, &vp);
        float pp[4] = {(float)srcW, (float)srcH, 1.0f / srcW, 1.0f / srcH};
        upload(cbPost_.get(), pp, sizeof(pp));
        ctx_->PSSetShader(shader, nullptr, 0);
        ID3D11ShaderResourceView* srvs[3] = {a, b, c};
        ctx_->PSSetShaderResources(0, 3, srvs);
        ctx_->Draw(3, 0);
        drawCalls_++;
    }

    void renderPost() {
        ctx_->OMSetDepthStencilState(dsOff_.get(), 0);
        ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        ctx_->RSSetState(rsNone_.get());
        ctx_->IASetInputLayout(nullptr);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(vsFull_.get(), nullptr, 0);
        ID3D11ShaderResourceView* scene = hdrSRV_.get();
        if (ssrOn_) {
            postPass(ssrRTVA_.get(), hw_, hh_, psSSR_.get(), hdrSRV_.get(), gbufSRV_.get(), w_, h_);
            postPass(ssrRTVB_.get(), hw_, hh_, psBlurRH_.get(), ssrSRVA_.get(), nullptr, hw_, hh_);
            postPass(ssrRTVA_.get(), hw_, hh_, psBlurRV_.get(), ssrSRVB_.get(), nullptr, hw_, hh_);
            postPass(sceneBRTV_.get(), w_, h_, psCombine_.get(), hdrSRV_.get(), ssrSRVA_.get(), w_, h_);
            scene = sceneBSRV_.get();
        }
        postPass(bloomRTVA_.get(), bw_, bh_, psBright_.get(), scene, nullptr, w_, h_);
        postPass(bloomRTVB_.get(), bw_, bh_, psBlurH_.get(), bloomSRVA_.get(), nullptr, bw_, bh_);
        postPass(bloomRTVA_.get(), bw_, bh_, psBlurV_.get(), bloomSRVB_.get(), nullptr, bw_, bh_);
        postPass(bloomRTVC_.get(), cw_, ch_, psDown_.get(), bloomSRVA_.get(), nullptr, bw_, bh_);
        postPass(bloomRTVD_.get(), cw_, ch_, psBlurH_.get(), bloomSRVC_.get(), nullptr, cw_, ch_);
        postPass(bloomRTVC_.get(), cw_, ch_, psBlurV_.get(), bloomSRVD_.get(), nullptr, cw_, ch_);
        postPass(backRTV_.get(), w_, h_, psTonemap_.get(), scene, bloomSRVA_.get(), w_, h_, bloomSRVC_.get());
        ID3D11ShaderResourceView* nulls[3] = {nullptr, nullptr, nullptr};
        ctx_->PSSetShaderResources(0, 3, nulls);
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
        D3D11_MAPPED_SUBRESOURCE ms;
        if (FAILED(ctx_->Map(vbUI_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
        memcpy(ms.pData, uiVerts_.data(), uiVerts_.size() * sizeof(UIVertex));
        ctx_->Unmap(vbUI_.get(), 0);
        ID3D11RenderTargetView* rtv = backRTV_.get();
        ctx_->OMSetRenderTargets(1, &rtv, nullptr);
        D3D11_VIEWPORT vp = {0, 0, (float)w_, (float)h_, 0, 1};
        ctx_->RSSetViewports(1, &vp);
        UINT stride = sizeof(UIVertex), off = 0;
        ID3D11Buffer* vb = vbUI_.get();
        ctx_->IASetVertexBuffers(0, 1, &vb, &stride, &off);
        ctx_->IASetIndexBuffer(ibQuads_.get(), DXGI_FORMAT_R32_UINT, 0);
        ctx_->IASetInputLayout(ilUI_.get());
        ctx_->VSSetShader(vsUI_.get(), nullptr, 0);
        ctx_->PSSetShader(psUI_.get(), nullptr, 0);
        ID3D11ShaderResourceView* f = fontSRV_.get();
        ctx_->PSSetShaderResources(0, 1, &f);
        ctx_->OMSetBlendState(bsAlpha_.get(), nullptr, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(dsOff_.get(), 0);
        ctx_->RSSetState(rsNone_.get());
        ctx_->DrawIndexed((UINT)(uiVerts_.size() / 4 * 6), 0, 0);
        drawCalls_++;
        ctx_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    }

    int glyph(uint32_t cp) const {
        for (int g = 0; g < FONT_GLYPHS; g++)
            if (FONT_CODEPOINTS[g] == cp) return g;
        return glyph('?');
    }

    void writeScreenshot(const char* path) {
        Com<ID3D11Texture2D> back;
        if (FAILED(swap_->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)back.put()))) return;
        D3D11_TEXTURE2D_DESC td;
        back->GetDesc(&td);
        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        td.MiscFlags = 0;
        Com<ID3D11Texture2D> staging;
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, staging.put()))) return;
        ctx_->CopyResource(staging.get(), back.get());
        D3D11_MAPPED_SUBRESOURCE ms;
        if (FAILED(ctx_->Map(staging.get(), 0, D3D11_MAP_READ, 0, &ms))) return;
        FILE* f = fopen(path, "wb");
        if (f) {
            int w = td.Width, h = td.Height, row = (w * 3 + 3) & ~3;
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
            for (int y = h - 1; y >= 0; y--) {
                const uint8_t* src = (const uint8_t*)ms.pData + (size_t)y * ms.RowPitch;
                for (int x = 0; x < w; x++) {
                    line[x * 3 + 0] = src[x * 4 + 2];
                    line[x * 3 + 1] = src[x * 4 + 1];
                    line[x * 3 + 2] = src[x * 4 + 0];
                }
                fwrite(line.data(), 1, row, f);
            }
            fclose(f);
        }
        ctx_->Unmap(staging.get(), 0);
    }

    // ------------------------------------------------------------ state
    int w_ = 0, h_ = 0, bw_ = 0, bh_ = 0, cw_ = 0, ch_ = 0, hw_ = 0, hh_ = 0, msaa_ = 4;
    bool ssrEnabled_ = true, cascadesEnabled_ = true, ssrOn_ = false;
    int numCascades_ = CASCADES;
    float cascadeTexel_[CASCADES] = {};
    std::string deviceName_;
    Com<ID3D11Device> dev_;
    Com<ID3D11DeviceContext> ctx_;
    Com<IDXGISwapChain> swap_;
    Com<ID3D11RenderTargetView> backRTV_;
    Com<ID3D11Texture2D> hdrMSTex_, hdrTex_, bloomTexA_, bloomTexB_, bloomTexC_, bloomTexD_;
    Com<ID3D11RenderTargetView> hdrMSRTV_, hdrRTV_, bloomRTVA_, bloomRTVB_, bloomRTVC_, bloomRTVD_;
    Com<ID3D11ShaderResourceView> hdrSRV_, bloomSRVA_, bloomSRVB_, bloomSRVC_, bloomSRVD_, fontSRV_, shadowSRV_;
    Com<ID3D11Texture2D> gbufMSTex_, gbufTex_, sceneBTex_, ssrTexA_, ssrTexB_;
    Com<ID3D11RenderTargetView> gbufMSRTV_, gbufRTV_, sceneBRTV_, ssrRTVA_, ssrRTVB_;
    Com<ID3D11ShaderResourceView> gbufSRV_, sceneBSRV_, ssrSRVA_, ssrSRVB_;
    Com<ID3D11DepthStencilView> depthDSV_, shadowDSV_;
    Com<ID3D11VertexShader> vsMain_, vsShadow_, vsSky_, vsParticle_, vsFull_, vsUI_, vsPrecip_;
    Com<ID3D11PixelShader> psMain_, psSky_, psParticle_, psBright_, psBlurH_, psBlurV_, psTonemap_, psUI_, psPrecip_;
    Com<ID3D11PixelShader> psDown_, psBlurRH_, psBlurRV_, psSSR_, psCombine_;
    Com<ID3D11InputLayout> ilMesh_, ilParticle_, ilUI_;
    Com<ID3D11Buffer> cbFrame_, cbObject_, cbPost_, cbCascade_, vbParticles_, vbUI_, ibQuads_;
    Com<ID3D11RasterizerState> rsBack_, rsNone_, rsShadow_;
    Com<ID3D11DepthStencilState> dsWrite_, dsRead_, dsOff_;
    Com<ID3D11BlendState> bsAlpha_, bsKeepAlpha_;
    Com<ID3D11SamplerState> smpWrap_, smpClamp_, smpShadow_;

    std::vector<GpuMesh> meshes_;
    std::vector<ID3D11ShaderResourceView*> textures_;
    std::vector<Material> materials_;
    Material defaultMat_;
    int whiteTex_ = 0;

    FrameSettings fs_;
    std::vector<Draw> draws_;
    std::vector<Particle> particles_;
    std::vector<UIVertex> uiVerts_;
    Mat4 view_ = identity(), proj_ = identity(), viewProj_ = identity();
    Mat4 shadowVP_[CASCADES] = {identity(), identity(), identity()};
    Plane frustum_[6] = {}, shadowFrustum_[CASCADES][6] = {};
    Vec3 camRight_, camUp_;
    bool shadowsOn_ = true;
    int drawCalls_ = 0;
    std::string shotPath_;
};

}  // namespace

std::unique_ptr<Renderer> createRendererD3D11() { return std::unique_ptr<Renderer>(new RendererD3D11()); }
