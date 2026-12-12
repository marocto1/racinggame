// Drift Project: the game. Ties the engine (platform, renderer, audio,
// collision) to the vehicle, track, cameras, HUD and scoring.

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../engine/audio/audio.h"
#include "../engine/core/log.h"
#include "../engine/platform/platform.h"
#include "../engine/render/gltf.h"
#include "../engine/render/image.h"
#include "../engine/render/renderer.h"
#include "autopilot.h"
#include "car_model.h"
#include "car_sound.h"
#include "net_session.h"
#include "textures.h"
#include "touch_controls.h"
#include "track.h"
#include "vehicle.h"

namespace {

const float PHYS_DT = 1.0f / 360.0f;

Vec3 srgb(float r, float g, float b) { return {std::pow(r, 2.2f), std::pow(g, 2.2f), std::pow(b, 2.2f)}; }

// The cars: their models (models/*.glb, built with sand3d, see art/) and the
// geometry and engine figures that differ between them.
struct CarDef {
    const char* name;
    const char* body;
    const char* wheel;
    float axleFront, axleRear, track, wheelRadius, wheelWidth;
    float mass, torqueScale;
    float interiorShift;  // interior, steering wheel and driver's eye moved along the car, m
    Vec3 headlamp;        // beam origin: x, height above the ground, forward of the centre
    const char* texture = nullptr;  // textured model: body/wheel names take the detail level (%s)
};
static const CarDef kCars[] = {
    {"Ryu", "models/car_body.glb", "models/car_wheel.glb", 1.16f, 1.315f, 1.48f, 0.31f, 0.215f, 1250, 1.00f, 0.0f, {0.47f, 0.455f, 2.16f}},
    {"Kaze", "models/coupe_body.glb", "models/coupe_wheel.glb", 1.20f, 1.40f, 1.48f, 0.305f, 0.205f, 1190, 1.06f, -0.15f, {0.60f, 0.40f, 2.10f}},
    {"Kaze R", "models/kazer_body_%s.glb", "models/kazer_wheel_%s.glb", 1.16f, 1.356f, 1.479f, 0.287f, 0.23f, 1180, 1.08f, -0.10f,
     {0.60f, 0.42f, 2.10f}, "models/kazer_tex.jpg"},
};
static const char* kDetail[3] = {"low", "medium", "high"};
static const int kTextureSize[3] = {1024, 2048, 4096};
constexpr int CAR_COUNT = (int)(sizeof(kCars) / sizeof(kCars[0]));

static void applyCarDef(VehicleSetup& s, int car) {
    const CarDef& c = kCars[std::clamp(car, 0, CAR_COUNT - 1)];
    static const VehicleSetup base;
    s.axleFront = c.axleFront;
    s.axleRear = c.axleRear;
    s.trackFront = c.track;
    s.trackRear = c.track - 0.01f;
    s.wheelRadius = c.wheelRadius;
    s.wheelWidth = c.wheelWidth;
    s.mass = c.mass;
    for (int i = 0; i < VehicleSetup::CURVE_POINTS; i++) s.curveNm[i] = base.curveNm[i] * c.torqueScale;
}

struct Options {
    std::string shot;      // write a screenshot after `frames` frames and exit
    int frames = 0;
    int cam = 0;
    int tod = -1;          // -1: day on the circuit, night in the city
    float startDist = -30;
    bool demo = false;     // autopilot drives
    std::string script;    // "drift": autopilot, then a handbrake drift before the shot
    float orbitYaw = 2.4f;
    int msaa = 4;
    int width = 1280, height = 720;
    bool sound = true;
    bool hud = true;
    int debugView = 0;
    bool host = false, menu = false;
    std::string join, name;
    int port = 0;
    float hour = -1;
    int mode = -1;
    int weather = -1;
    bool mobile = false;
    float renderScale = 0;  // 0 = automatic
    std::string testScreen;  // shot mode: "pause" or "kbd" (phone UI screenshots)
    int car = -1;            // which car (--car), -1 = from settings
    int track = -1;          // --track city|circuit, -1 = from settings
};

Options parseArgs() {
    Options o;
    std::vector<std::string> args = platformArgs();
    int argc = (int)args.size();
    for (int i = 1; i < argc; i++) {
        std::string a = args[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? args[++i].c_str() : ""; };
        if (a == "--shot") o.shot = next();
        else if (a == "--frames") o.frames = atoi(next());
        else if (a == "--cam") o.cam = atoi(next());
        else if (a == "--tod") o.tod = atoi(next());
        else if (a == "--dist") o.startDist = (float)atof(next());
        else if (a == "--demo") o.demo = true;
        else if (a == "--script") o.script = next();
        else if (a == "--orbit") o.orbitYaw = (float)atof(next());
        else if (a == "--msaa") o.msaa = atoi(next());
        else if (a == "--size") { o.width = atoi(next()); o.height = atoi(next()); }
        else if (a == "--nosound") o.sound = false;
        else if (a == "--nohud") o.hud = false;
        else if (a == "--debug") o.debugView = atoi(next());
        else if (a == "--host") o.host = true;
        else if (a == "--join") o.join = next();
        else if (a == "--name") o.name = next();
        else if (a == "--port") o.port = atoi(next());
        else if (a == "--menu") o.menu = true;
        else if (a == "--hour") o.hour = (float)atof(next());
        else if (a == "--mode") o.mode = atoi(next());
        else if (a == "--weather") o.weather = atoi(next());
        else if (a == "--mobile") o.mobile = true;
        else if (a == "--rscale") o.renderScale = (float)atof(next());
        else if (a == "--screen") o.testScreen = next();
        else if (a == "--car") o.car = atoi(next());
        else if (a == "--track") { std::string t = next(); o.track = t == "city" ? TRACK_CITY : (t == "circuit" ? TRACK_CIRCUIT : std::clamp(atoi(t.c_str()), 0, TRACK_COUNT - 1)); }
    }
    return o;
}

enum CamMode { CAM_CHASE, CAM_HOOD, CAM_COCKPIT, CAM_ORBIT, CAM_COUNT };
const char* kCamNames[CAM_COUNT] = {"сзади", "капот", "салон", "облёт"};



// Continuous time of day: lighting keyed by the sun's height above the horizon.
struct SkyKey { float h; Vec3 sunColor, ambSky, ambGround, zenith, horizon, fog; float fogDensity, exposure; };
const SkyKey kSkyKeys[] = {
    {-0.30f, {0.10f, 0.12f, 0.20f}, {0.020f, 0.026f, 0.045f}, {0.008f, 0.008f, 0.012f}, {0.004f, 0.007f, 0.018f}, {0.02f, 0.025f, 0.045f}, {0.012f, 0.015f, 0.026f}, 0.0016f, 1.7f},
    {-0.08f, {0.10f, 0.12f, 0.20f}, {0.040f, 0.045f, 0.075f}, {0.012f, 0.011f, 0.014f}, {0.010f, 0.014f, 0.040f}, {0.10f, 0.08f, 0.12f}, {0.05f, 0.045f, 0.07f}, 0.0015f, 1.6f},
    {0.00f, {1.60f, 0.55f, 0.25f}, {0.16f, 0.15f, 0.24f}, {0.07f, 0.05f, 0.04f}, {0.06f, 0.09f, 0.22f}, {0.80f, 0.42f, 0.28f}, {0.42f, 0.30f, 0.30f}, 0.0013f, 1.3f},
    {0.12f, {7.0f, 3.6f, 1.6f}, {0.30f, 0.30f, 0.42f}, {0.16f, 0.11f, 0.08f}, {0.12f, 0.17f, 0.36f}, {0.95f, 0.56f, 0.34f}, {0.78f, 0.55f, 0.42f}, 0.0011f, 1.0f},
    {0.35f, {7.4f, 6.6f, 5.6f}, {0.46f, 0.53f, 0.68f}, {0.22f, 0.20f, 0.17f}, {0.18f, 0.33f, 0.64f}, {0.70f, 0.74f, 0.84f}, {0.64f, 0.70f, 0.80f}, 0.0009f, 0.9f},
    {1.00f, {7.6f, 7.1f, 6.3f}, {0.50f, 0.58f, 0.74f}, {0.24f, 0.22f, 0.19f}, {0.20f, 0.36f, 0.68f}, {0.66f, 0.74f, 0.86f}, {0.62f, 0.70f, 0.82f}, 0.0008f, 0.85f},
};

struct SkyState {
    Vec3 sunDir, sunColor, ambSky, ambGround, zenith, horizon, fog;
    float fogDensity, exposure, stars, lamps, sunHeight;
};

SkyState skyAt(float hour) {
    float phi = TAU * (hour - 6.0f) / 24.0f;  // 0 at sunrise, pi/2 at noon
    Vec3 toSun = normalize(Vec3{std::cos(phi) * 0.9f, std::sin(phi) * 0.85f, -0.35f + 0.1f * std::cos(phi)});
    SkyState s;
    s.sunHeight = toSun.y;
    const int N = sizeof(kSkyKeys) / sizeof(kSkyKeys[0]);
    int k = 0;
    while (k < N - 2 && toSun.y > kSkyKeys[k + 1].h) k++;
    const SkyKey& a = kSkyKeys[k];
    const SkyKey& b = kSkyKeys[k + 1];
    float t = smoothstepf(a.h, b.h, toSun.y);
    s.sunColor = lerp(a.sunColor, b.sunColor, t);
    s.ambSky = lerp(a.ambSky, b.ambSky, t);
    s.ambGround = lerp(a.ambGround, b.ambGround, t);
    s.zenith = lerp(a.zenith, b.zenith, t);
    s.horizon = lerp(a.horizon, b.horizon, t);
    s.fog = lerp(a.fog, b.fog, t);
    s.fogDensity = lerpf(a.fogDensity, b.fogDensity, t);
    s.exposure = lerpf(a.exposure, b.exposure, t);
    // Below the horizon the moon (opposite the sun) lights the scene.
    Vec3 toLight = toSun.y > -0.04f ? toSun : normalize(Vec3{-toSun.x, std::max(-toSun.y, 0.25f), -toSun.z});
    if (toSun.y > -0.04f && toSun.y < 0.03f) toLight.y = std::max(toLight.y, 0.03f);
    s.sunDir = -toLight;
    s.stars = smoothstepf(-0.02f, -0.18f, toSun.y);
    s.lamps = smoothstepf(0.07f, -0.04f, toSun.y);
    return s;
}

const char* kWeatherNames[3] = {"ясно", "дождь", "снег"};

std::string clockText(float hour) {
    int m = (int)(hour * 60.0f) % (24 * 60);
    char b[16];
    snprintf(b, sizeof(b), "%02d:%02d", m / 60, m % 60);
    return b;
}

struct PaintOption { const char* name; Vec3 color; float metallic, roughness; };
const PaintOption kPaints[6] = {
    {"фиолетовый", {0.16f, 0.10f, 0.32f}, 0.35f, 0.30f}, {"белый", {0.80f, 0.80f, 0.79f}, 0.0f, 0.25f},
    {"чёрный", {0.015f, 0.015f, 0.018f}, 0.0f, 0.18f},    {"красный", {0.55f, 0.025f, 0.02f}, 0.1f, 0.25f},
    {"синий", {0.02f, 0.08f, 0.42f}, 0.4f, 0.28f},        {"серебро", {0.55f, 0.56f, 0.58f}, 0.9f, 0.32f},
};

struct Smoke {
    Vec3 pos, vel, color;
    float size, grow, age, life, alpha0, rot, spin;
};

std::string fmtTime(float t) {
    if (t <= 0) return "--:--.---";
    int ms = (int)(t * 1000.0f + 0.5f);
    char b[32];
    snprintf(b, sizeof(b), "%d:%02d.%03d", ms / 60000, (ms / 1000) % 60, ms % 1000);
    return b;
}

}  // namespace

class Game {
public:
    bool init(const Options& o);
    void run();

private:
    void createContent();
    void resetCar(float dist);
    VehicleControls readControls(float dt);
    void updateLap(float dt);
    void updateDrift(float dt, float impact);
    void loadSounds();
    void updateSmoke(float dt);
    void updateCamera(float dt);
    void feedAudio();
    void render();
    void drawHud();
    void text(float x, float y, const std::string& s, float scale, Vec4 c, bool shadow = true);
    void applyPaint();
    bool loadCarModel(int car, int lod = 0);
    void selectCar(int car, bool respawn);
    void loadTrack(int kind);
    int trackKind_ = TRACK_CITY;
    void applyDriveMode();
    int pbrMaterial(const GltfPart& p);
    // online & menus
    void loadSettings();
    void saveSettings();
    bool startOnline(bool host);
    void handleMenu(const InputState& in);
    void handlePause(const InputState& in);
    void handleGameKeys(const InputState& in);
    void drawMenu();
    void drawPause();
    void drawOnlineHud();
    CarNetState packLocal() const;
    void updateRemotes(double now, float dt);
    void drawCar(const Vehicle& v, int car, int paintMat, bool lights, bool braking, bool cockpit);
    bool project(Vec3 p, float& sx, float& sy) const;
    void emitSmoke(int slot, int wheel, Vec3 contact, float slip, int surface, bool front, Vec3 carVel, float dt);
    bool quit_ = false;
    void pushEvent(const std::string& e) { feed_.push_back({e, 6.0f}); if (feed_.size() > 5) feed_.erase(feed_.begin()); }

    Options opt_;
    Platform platform_;
    std::unique_ptr<Renderer> gfx_;
    AudioDevice audio_;
    CarSound sound_;
    CollisionWorld world_;
    Track track_;
    Vehicle car_;
    CarMeshes carMeshes_;
    Autopilot autopilot_;

    TrackMaterials tm_{};
    CarMaterials cm_{};
    std::vector<int> trackMeshes_;
    struct CarGfx { int body = -1, wheel = -1, head = -1, tail = -1; bool glb = false; std::string info; };
    CarGfx carGfx_[CAR_COUNT];
    CarGfx lodGfx_[CAR_COUNT][3];  // textured cars: one per detail level, loaded when first used
    int carId_ = 0;
    int interiorMesh_ = -1, steeringMesh_ = -1, needleMesh_ = -1;
    size_t trackTris_ = 0;

    // state
    int cam_ = CAM_CHASE, tod_ = 0, paint_ = 0;
    float hour_ = 13.0f;             // time of day
    float dayMinutes_ = 24.0f;       // real minutes per game day
    bool lightsManual_ = false;      // L pressed: don't switch headlights automatically
    enum DriveMode { MODE_NORMAL = 0, MODE_DRIFT = 1 };
    int driveMode_ = MODE_NORMAL;
    enum Weather { WEATHER_CLEAR = 0, WEATHER_RAIN = 1, WEATHER_SNOW = 2 };
    int weather_ = WEATHER_CLEAR;
    float rainAmt_ = 0, snowAmt_ = 0;   // falling precipitation, 0..1
    float wetness_ = 0, snowCover_ = 0; // on the ground: dries and melts slowly
    void updateWeather(float dt, bool instant);
    void applyWeatherToSky(SkyState& s) const;
    void setWeather(int w, bool notify);
    bool headlights_ = false, mouseSteer_ = false, showHud_ = true, showTelemetry_ = false, showHelp_ = true, autopilotOn_ = false;
    bool tc_ = false, abs_ = true, clutchOnHandbrake_ = true;
    float steerPos_ = 0, reverseHold_ = 0;
    Vec3 camPos_, camFwd_{0, 0, 1}, camUp_{0, 1, 0};
    float camYaw_ = 0, camFov_ = 1.05f, orbitYaw_ = 2.4f, orbitPitch_ = 0.18f, orbitDist_ = 6.5f;
    double accum_ = 0;
    float time_ = 0, frameImpact_ = 0, fps_ = 0, fpsTimer_ = 0, helpTimer_ = 18.0f;
    int fpsFrames_ = 0, frame_ = 0;

    // laps
    int lapHint_ = -1, lapCount_ = 0;
    float lastDist_ = 0, lapTime_ = 0, lastLap_ = 0, bestLap_ = 0;
    bool lapStarted_ = false, cp1_ = false, cp2_ = false;

    // drift scoring
    bool driftActive_ = false;
    float combo_ = 0, chain_ = 0, idle_ = 0, total_ = 0, bestCombo_ = 0;
    int mult_ = 1;
    std::string popup_;
    float popupTimer_ = 0;
    Vec4 popupColor_{1, 1, 1, 1};

    std::vector<Smoke> smoke_;
    float emitAcc_[4] = {};
    float sprayAcc_[4] = {};
    float remoteSpray_[8][4] = {};
    Rng rng_{77};
    std::string notice_;
    float noticeTimer_ = 0;
    GamepadState prevPad_;
    bool padPressed(bool now, bool before) const { return now && !before; }

    enum Screen { SCREEN_MENU, SCREEN_GAME, SCREEN_PAUSE };
    enum MenuItem { MI_NICK, MI_CAR, MI_MODE, MI_WEATHER, MI_TRACK, MI_SINGLE, MI_HOST, MI_JOIN, MI_EXIT, MI_COUNT };
    int screen_ = SCREEN_MENU, menuSel_ = MI_SINGLE, pauseSel_ = 0;
    std::string nick_ = "Игрок", ipText_, menuStatus_;
    int port_ = NET_DEFAULT_PORT;
    std::vector<std::string> localIps_;
    NetSession net_;
    struct RemoteView { bool valid = false; int car = -1; Vehicle vis; CarNetState st; float emit[4] = {}; };
    RemoteView remote_[NET_MAX_PLAYERS];
    int paintMats_[6] = {};
    std::vector<std::pair<std::string, float>> feed_;
    double now_ = 0;
    float caret_ = 0;
    std::map<std::string, int> pbrCache_;
    std::string modelInfo_;

    // ---- phone
    bool mobile_ = false;
    InputState vin_;                 // input of this frame incl. touch buttons
    TouchControls touch_;
    OnScreenKeyboard kbd_;
    std::string* kbdField_ = nullptr;
    enum SteerMode { STEER_BUTTONS = 0, STEER_TILT = 1 };
    int steerMode_ = STEER_BUTTONS, quality_ = -1;  // -1: default for the device
    float tilt_ = 0;
    int tbLeft_ = -1, tbRight_ = -1, tbGas_ = -1, tbBrake_ = -1, tbHand_ = -1, tbUp_ = -1, tbDown_ = -1;
    int tbPause_ = -1, tbCam_ = -1, tbLights_ = -1, tbReset_ = -1, tbCalib_ = -1;
    struct Rect { float x, y, w, h; bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; } };
    std::vector<Rect> menuRects_, pauseRects_;
    enum PauseItem { P_RESUME, P_CAR, P_STEER, P_GEARBOX, P_MODE, P_WEATHER, P_QUALITY, P_PAINT, P_MENU, P_EXIT };
    std::vector<int> pauseItems() const;
    std::string pauseLabel(int id) const;
    void activatePause(int id);
    void updateTouch(float dt);
    void drawTouch();
    void applyQuality();
    void resumeGame();
};

bool Game::init(const Options& o) {
    opt_ = o;
    logf("Drift Project start");
    if (!platform_.init(L"Drift Project — DriftEngine (DX11)", o.width, o.height)) { logf("window failed"); return false; }
    logf("window %dx%d", platform_.width(), platform_.height());
#ifdef _WIN32
    gfx_ = createRendererD3D11();
#else
    gfx_ = createRendererGLES3();
#endif
    if (!gfx_->init(platform_.nativeWindow(), platform_.width(), platform_.height(), o.msaa)) { logf("renderer failed"); return false; }
    logf("renderer: %s", gfx_->deviceName());
    mobile_ = o.mobile || platformIsMobile();
    if (mobile_) {
        // Phone: bigger UI (layout is designed for about 760 units of height).
        gfx_->setUIScale(std::max(0.8f, gfx_->height() / 760.0f));
        if (o.renderScale > 0) gfx_->setRenderScale(o.renderScale);
    }

    // Loading screen while the world is generated.
    FrameSettings fs;
    gfx_->beginFrame(fs);
    gfx_->drawRect(0, 0, gfx_->uiWidth(), gfx_->uiHeight(), {0.02f, 0.02f, 0.03f, 1});
    text(40, gfx_->uiHeight() - 80, "Загрузка трассы…", 1.6f, {1, 1, 1, 1});
    gfx_->endFrame(true);

    if (mobile_) track_.treeCount = 3800;
    createContent();
    logf("content: %zu track meshes, %zu triangles, %zu collision triangles", trackMeshes_.size(), trackTris_, world_.triangleCount());
    if (o.sound && o.shot.empty()) { audio_.initAsync(44100); logf("audio: opening device in background"); }
    loadSounds();
    netInit();
    loadSettings();
    if (!o.name.empty()) nick_ = o.name;
    if (o.port > 0) port_ = o.port;
    if (!o.join.empty()) ipText_ = o.join;
    localIps_ = netLocalAddresses();
    for (int k = 0; k < NET_MAX_PLAYERS; k++) remote_[k].vis.init();
    screen_ = (o.menu || o.shot.empty()) ? SCREEN_MENU : SCREEN_GAME;
    if (o.host || !o.join.empty()) { screen_ = SCREEN_GAME; startOnline(o.host); }
    cam_ = std::clamp(o.cam, 0, CAM_COUNT - 1);
    if (o.mode >= 0) driveMode_ = o.mode ? MODE_DRIFT : MODE_NORMAL;
    if (o.weather >= 0) weather_ = std::clamp(o.weather, 0, 2);
    if (o.car >= 0) carId_ = std::clamp(o.car, 0, CAR_COUNT - 1);
    if (o.track >= 0) trackKind_ = o.track;
    if (trackKind_ != track_.kind) loadTrack(trackKind_);
    tod_ = o.tod >= 0 ? std::clamp(o.tod, 0, 2) : (trackKind_ == TRACK_CITY ? 2 : 0);
    hour_ = tod_ == 0 ? 13.0f : (tod_ == 1 ? 18.6f : 23.0f);
    if (o.hour >= 0) hour_ = std::fmod(o.hour, 24.0f);
    selectCar(carId_, false);
    applyDriveMode();
    updateWeather(0, true);
    autopilotOn_ = o.demo || !o.script.empty();
    showHud_ = o.hud;
    orbitYaw_ = o.orbitYaw;
    if (!o.shot.empty() || mobile_) showHelp_ = false;
    applyQuality();
    if (o.testScreen == "pause") screen_ = SCREEN_PAUSE;
    if (o.testScreen == "kbd") { screen_ = SCREEN_MENU; menuSel_ = MI_NICK; kbdField_ = &nick_; kbd_.open = true; kbd_.cyrillic = true; }
    resetCar(o.startDist);
    camPos_ = car_.pos - car_.forward() * 6 + Vec3{0, 2, 0};
    camYaw_ = std::atan2(car_.forward().x, car_.forward().z);
    return true;
}

void Game::createContent() {
    Renderer& g = *gfx_;
    TextureImage road = makeRoadTexture(), asph = makeAsphaltTexture(), grass = makeGrassTexture(), gravel = makeGravelTexture(),
                 conc = makeConcreteTexture();
    int tRoad = g.createTexture(road.rgba.data(), road.w, road.h, true, true);
    int tAsph = g.createTexture(asph.rgba.data(), asph.w, asph.h, true, true);
    int tGrass = g.createTexture(grass.rgba.data(), grass.w, grass.h, true, true);
    int tGravel = g.createTexture(gravel.rgba.data(), gravel.w, gravel.h, true, true);
    int tConc = g.createTexture(conc.rgba.data(), conc.w, conc.h, true, true);

    auto mat = [&](Vec3 albedo, float rough, float metal = 0, float refl = 0, int tex = -1, float uv = 1, Vec3 emis = {0, 0, 0},
                   bool shadow = true) {
        Material m;
        m.albedo = albedo; m.roughness = rough; m.metallic = metal; m.reflect = refl; m.texture = tex; m.uvScale = uv;
        m.emissive = emis; m.castShadow = shadow;
        return g.createMaterial(m);
    };
    tm_.road = mat({1, 1, 1}, 0.82f, 0, 0.05f, tRoad);
    tm_.asphalt = mat({1, 1, 1}, 0.85f, 0, 0, tAsph);
    tm_.kerb = mat({1, 1, 1}, 0.55f, 0, 0.1f);
    tm_.grass = mat({1, 1, 1}, 0.95f, 0, 0, tGrass);
    tm_.gravel = mat({1, 1, 1}, 0.95f, 0, 0, tGravel);
    tm_.concrete = mat({0.95f, 0.95f, 0.95f}, 0.8f, 0, 0, tConc);
    tm_.armco = mat({0.62f, 0.63f, 0.65f}, 0.35f, 0.85f, 0.4f);
    tm_.tyreWall = mat({1, 1, 1}, 0.9f);
    tm_.terrain = mat({1, 1, 1}, 0.95f, 0, 0, tGrass);
    tm_.trunk = mat(srgb(0.30f, 0.22f, 0.15f), 0.9f);
    tm_.foliage = mat({1, 1, 1}, 0.85f);
    tm_.building = mat({0.75f, 0.75f, 0.78f}, 0.7f, 0, 0, tConc, 0.12f);
    tm_.glass = mat({0.02f, 0.03f, 0.04f}, 0.05f, 0, 1.0f);
    tm_.steel = mat({0.45f, 0.46f, 0.48f}, 0.5f, 0.7f);
    tm_.wire = mat({0.02f, 0.02f, 0.02f}, 0.6f, 0, 0, -1, 1, {0, 0, 0}, false);
    tm_.lampHead = mat({0.9f, 0.9f, 0.85f}, 0.3f);
    tm_.paint = mat({0.85f, 0.85f, 0.85f}, 0.5f);
    tm_.darkMetal = mat({0.05f, 0.05f, 0.055f}, 0.5f, 0.5f);
    tm_.seats = mat({1, 1, 1}, 0.7f);

    // Night city. Facades, shop fronts, signs and billboards glow where their
    // texture is bright (texture mode 3); the glow is scaled with the street lamps.
    {
        auto tex = [&](const TextureImage& t) { return g.createTexture(t.rgba.data(), t.w, t.h, true, true); };
        int tStreet = tex(makeStreetTexture()), tSide = tex(makeSidewalkTexture()), tRoof = tex(makeRoofTexture());
        int tFac[4];
        for (int k = 0; k < 4; k++) tFac[k] = tex(makeFacadeTexture(k, 11 + k * 7));
        int tStore = tex(makeStorefrontTexture()), tSign = tex(makeSignAtlas()), tBill = tex(makeBillboardTexture());
        tm_.street = mat({1, 1, 1}, 0.62f, 0, 0.18f, tStreet);
        tm_.sidewalk = mat({1, 1, 1}, 0.8f, 0, 0.04f, tSide);
        tm_.roof = mat({1, 1, 1}, 0.9f, 0, 0, tRoof);
        tm_.facade0 = mat({1, 1, 1}, 0.12f, 0.2f, 0.85f, tFac[0]);
        tm_.facade1 = mat({1, 1, 1}, 0.8f, 0, 0.05f, tFac[1]);
        tm_.facade2 = mat({1, 1, 1}, 0.85f, 0, 0.03f, tFac[2]);
        tm_.facade3 = mat({1, 1, 1}, 0.35f, 0.3f, 0.5f, tFac[3]);
        tm_.storefront = mat({1, 1, 1}, 0.2f, 0, 0.45f, tStore);
        tm_.sign = mat({1, 1, 1}, 0.4f, 0, 0.1f, tSign, 1, {0, 0, 0}, false);
        tm_.billboard = mat({1, 1, 1}, 0.35f, 0, 0.1f, tBill, 1, {0, 0, 0}, false);
        for (int id : {tm_.facade0, tm_.facade1, tm_.facade2, tm_.facade3, tm_.storefront, tm_.sign, tm_.billboard}) g.material(id).textureMode = 3;
        tm_.linePaint = mat(srgb(0.86f, 0.86f, 0.83f), 0.55f, 0, 0.1f);
        tm_.trafficRed = mat({0.3f, 0.02f, 0.02f}, 0.2f, 0, 0.3f, -1, 1, {22, 1.2f, 0.6f}, false);
        tm_.trafficGreen = mat({0.02f, 0.3f, 0.1f}, 0.2f, 0, 0.3f, -1, 1, {0.6f, 18, 6}, false);
        tm_.trafficAmber = mat({0.3f, 0.2f, 0.02f}, 0.2f, 0, 0.3f, -1, 1, {18, 9, 0.6f}, false);
        tm_.beacon = mat({0.3f, 0.01f, 0.01f}, 0.3f, 0, 0, -1, 1, {30, 0.8f, 0.4f}, false);
        tm_.lampHeadCool = mat({0.9f, 0.93f, 1.0f}, 0.3f);
        tm_.ground = mat({0.55f, 0.55f, 0.57f}, 0.9f, 0, 0, tAsph);
    }

    cm_.paint = mat(kPaints[0].color, 0.3f, 0.35f, 1.0f);
    for (int k = 0; k < 6; k++) paintMats_[k] = mat(kPaints[k].color, kPaints[k].roughness, kPaints[k].metallic, 1.0f);
    cm_.glass = mat({0.012f, 0.015f, 0.02f}, 0.04f, 0, 1.0f);
    cm_.trim = mat({0.03f, 0.03f, 0.035f}, 0.6f);
    cm_.chrome = mat({0.85f, 0.85f, 0.88f}, 0.15f, 1.0f, 1.0f);
    cm_.tyre = mat({0.035f, 0.035f, 0.035f}, 0.9f);
    cm_.rim = mat({0.6f, 0.6f, 0.62f}, 0.3f, 0.9f, 0.5f);
    cm_.headlight = mat({0.8f, 0.8f, 0.8f}, 0.1f, 0, 1.0f, -1, 1, {9, 9, 8});
    cm_.taillight = mat({0.35f, 0.02f, 0.02f}, 0.15f, 0, 0.6f, -1, 1, {7, 0.3f, 0.12f});
    cm_.interior = mat({0.035f, 0.035f, 0.04f}, 0.85f, 0, 0, -1, 1, {0, 0, 0}, false);
    cm_.dash = mat({0.03f, 0.03f, 0.035f}, 0.7f, 0, 0, -1, 1, {0, 0, 0}, false);
    cm_.gauge = mat({0.02f, 0.02f, 0.02f}, 0.4f, 0, 0, -1, 1, {0.12f, 0.12f, 0.12f}, false);
    cm_.needle = mat({1.0f, 0.4f, 0.1f}, 0.4f, 0, 0, -1, 1, {2.0f, 0.6f, 0.1f}, false);
    cm_.plate = mat({0.85f, 0.85f, 0.75f}, 0.5f);

    // How much snow and how many puddles each surface takes.
    auto cover = [&](int id, float c) { g.material(id).snowCover = c; };
    cover(tm_.road, 0.35f); cover(tm_.kerb, 0.3f); cover(tm_.asphalt, 0.5f); cover(tm_.armco, 0.3f);
    cover(tm_.trunk, 0.2f); cover(tm_.glass, 0.1f); cover(tm_.steel, 0.4f); cover(tm_.wire, 0.0f);
    cover(tm_.lampHead, 0.0f); cover(tm_.darkMetal, 0.4f);
    cover(tm_.street, 0.45f); cover(tm_.sidewalk, 0.35f); cover(tm_.ground, 0.4f); cover(tm_.linePaint, 0.3f);
    for (int id : {tm_.facade0, tm_.facade1, tm_.facade2, tm_.facade3, tm_.storefront, tm_.sign, tm_.billboard, tm_.trafficRed,
                   tm_.trafficGreen, tm_.trafficAmber, tm_.beacon, tm_.lampHeadCool})
        cover(id, 0.0f);
    for (int id : {cm_.paint, cm_.glass, cm_.trim, cm_.chrome, cm_.tyre, cm_.rim, cm_.headlight, cm_.taillight, cm_.interior, cm_.dash,
                   cm_.gauge, cm_.needle, cm_.plate})
        cover(id, 0.0f);
    for (int k = 0; k < 6; k++) cover(paintMats_[k], 0.0f);

    loadTrack(trackKind_);

    applyCarDef(car_.setup, carId_);
    car_.init();
    for (int c = 0; c < CAR_COUNT; c++)
        if (!kCars[c].texture) loadCarModel(c);
    buildCar(cm_, car_.setup.cgHeight, carMeshes_, !carGfx_[0].glb);
    if (!carGfx_[0].glb) {
        CarGfx& f = carGfx_[0];
        f.body = g.createMesh(carMeshes_.body);
        f.wheel = g.createMesh(carMeshes_.wheel);
        f.head = g.createMesh(carMeshes_.headlights);
        f.tail = g.createMesh(carMeshes_.taillights);
        f.info = "процедурная модель";
    }
    for (int c = 1; c < CAR_COUNT; c++)
        if (!carGfx_[c].glb && !kCars[c].texture) carGfx_[c] = carGfx_[0];  // missing model file: draw the first car
    interiorMesh_ = g.createMesh(carMeshes_.interior);
    steeringMesh_ = g.createMesh(carMeshes_.steering);
    needleMesh_ = g.createMesh(carMeshes_.needle);
}

int Game::pbrMaterial(const GltfPart& p) {
    char key[96];
    snprintf(key, sizeof(key), "%.3f %.3f %.3f %.2f %.2f %.2f", p.baseColor.x, p.baseColor.y, p.baseColor.z, p.metallic, p.roughness,
             p.emissive.x + p.emissive.y + p.emissive.z);
    auto it = pbrCache_.find(key);
    if (it != pbrCache_.end()) return it->second;
    Material m;
    m.albedo = {p.baseColor.x, p.baseColor.y, p.baseColor.z};
    m.metallic = p.metallic;
    m.roughness = std::max(p.roughness, 0.05f);
    m.reflect = p.roughness < 0.3f ? 0.6f : 0.0f;
    m.emissive = p.emissive;
    m.snowCover = 0.0f;  // car parts
    int id = gfx_->createMaterial(m);
    pbrCache_[key] = id;
    return id;
}

// High-detail car from models/car_body.glb + car_wheel.glb (built with sand3d,
// see art/car/car.py). Parts are routed to materials by the role in their name.
bool Game::loadCarModel(int car, int lod) {
    const CarDef& def = kCars[car];
    CarGfx& out = def.texture ? lodGfx_[car][lod] : carGfx_[car];
    GltfModel body, wheel;
    std::string err;
    std::vector<uint8_t> bodyFile, wheelFile;
    char bodyName[96], wheelName[96];
    snprintf(bodyName, sizeof(bodyName), def.body, kDetail[lod]);
    snprintf(wheelName, sizeof(wheelName), def.wheel, kDetail[lod]);
    if (!platformReadFile(bodyName, bodyFile) || !platformReadFile(wheelName, wheelFile)) err = std::string("нет файла ") + bodyName;
    if (!err.empty() || !loadGlbMemory(bodyFile, body, err) || !loadGlbMemory(wheelFile, wheel, err)) {
        logf("car model %s: %s", def.name, err.c_str());
        return false;
    }
    auto starts = [](const std::string& s, const char* p) { return s.compare(0, strlen(p), p) == 0; };
    float lift = -car_.setup.cgHeight;  // model ground is y = 0, the body origin is the centre of mass
    // Textured car (one baked colour map for everything): the texture at the size the
    // graphics setting asks for, and four materials that use it.
    int texMat[4] = {-1, -1, -1, -1};
    int texPixels = 0;
    if (def.texture) {
        std::vector<uint8_t> file, rgba;
        int w = 0, h = 0;
        if (!platformReadFile(def.texture, file) || !decodeImageRGBA(file, kTextureSize[lod], rgba, w, h)) {
            logf("car model %s: no texture %s", def.name, def.texture);
            return false;
        }
        int tex = gfx_->createTexture(rgba.data(), w, h, true, true);
        texPixels = w;
        Material m;
        m.texture = tex;
        m.snowCover = 0.0f;
        m.roughness = 0.38f; m.reflect = 0.35f;                       // body: paint and glass in one map
        texMat[0] = gfx_->createMaterial(m);
        m.roughness = 0.2f; m.reflect = 0.5f; m.textureMode = 2; m.emissive = {7, 0.3f, 0.12f};  // rear lamps
        texMat[1] = gfx_->createMaterial(m);
        m.textureMode = 3; m.emissive = {9, 9, 8};                    // front lamps
        texMat[2] = gfx_->createMaterial(m);
        m.textureMode = 1; m.emissive = {0, 0, 0}; m.roughness = 0.55f; m.reflect = 0.1f;  // wheels
        texMat[3] = gfx_->createMaterial(m);
    }
    MeshData bodyMesh, head, tail, wheelMesh;
    for (const GltfPart& p : body.parts) {
        std::string n = p.name;
        bool textured = def.texture && starts(n, "tex_");
        if (textured) n = n.substr(4);
        MeshData* dst = &bodyMesh;
        int mat;
        if (textured) {
            if (starts(n, "headlight")) { dst = &head; mat = texMat[2]; }
            else if (starts(n, "taillight")) { dst = &tail; mat = texMat[1]; }
            else mat = texMat[0];
        }
        else if (starts(n, "headlight")) { dst = &head; mat = cm_.headlight; }
        else if (starts(n, "taillight_indicator")) mat = pbrMaterial(p);
        else if (starts(n, "taillight")) { dst = &tail; mat = cm_.taillight; }
        else if (starts(n, "paint")) mat = cm_.paint;
        else if (starts(n, "glass")) mat = cm_.glass;
        else if (starts(n, "chrome")) mat = cm_.chrome;
        else if (starts(n, "plate")) mat = cm_.plate;
        else mat = pbrMaterial(p);
        MeshData part = p.mesh;
        part.sub[0].material = mat;
        dst->append(part, translation({0, lift, 0}));
    }
    for (const GltfPart& p : wheel.parts) {
        MeshData part = p.mesh;
        const std::string& n = p.name;
        part.sub[0].material = (def.texture && starts(n, "tex_")) ? texMat[3]
                               : starts(n, "tyre") ? cm_.tyre : (starts(n, "chrome") ? cm_.chrome : pbrMaterial(p));
        wheelMesh.append(part, identity());
    }
    out.body = gfx_->createMesh(bodyMesh);
    out.head = gfx_->createMesh(head);
    out.tail = gfx_->createMesh(tail);
    out.wheel = gfx_->createMesh(wheelMesh);
    out.glb = out.body >= 0 && out.wheel >= 0;
    char b[128];
    if (def.texture)
        snprintf(b, sizeof(b), "%s, %s: кузов %zu, колесо %zu треуг., текстура %d", def.name, kDetail[lod], body.triangles,
                 wheel.triangles, texPixels);
    else
        snprintf(b, sizeof(b), "%s, GLB: кузов %zu, колесо %zu треуг.", def.name, body.triangles, wheel.triangles);
    out.info = b;
    logf("car model: %s", b);
    return out.glb;
}

void Game::selectCar(int car, bool respawn) {
    carId_ = (car % CAR_COUNT + CAR_COUNT) % CAR_COUNT;
    applyCarDef(car_.setup, carId_);
    modelInfo_ = carGfx_[carId_].info;
    if (respawn) {
        int s = track_.nearestSample(car_.pos, lapHint_);
        resetCar(track_.samples[s].dist);
        lapStarted_ = false;
    } else {
        car_.init();
    }
}

// Two car setups: normal driving (grip) and drift.
void Game::applyDriveMode() {
    VehicleSetup& s = car_.setup;
    if (driveMode_ == MODE_DRIFT) {
        setupDrift(s);
        tc_ = false; clutchOnHandbrake_ = true;
    } else {
        setupGrip(s);
        tc_ = true; clutchOnHandbrake_ = false;
    }
    abs_ = true;
}

void Game::applyPaint() {
    Material& m = gfx_->material(cm_.paint);
    m.albedo = kPaints[paint_].color;
    m.metallic = kPaints[paint_].metallic;
    m.roughness = kPaints[paint_].roughness;
}

void Game::loadTrack(int kind) {
    for (int id : trackMeshes_) gfx_->destroyMesh(id);
    trackMeshes_.clear();
    trackTris_ = 0;
    track_.kind = kind;
    track_.build(tm_, world_);
    for (const MeshData& c : track_.chunks) {
        int id = gfx_->createMesh(c);
        if (id >= 0) trackMeshes_.push_back(id);
        trackTris_ += c.i.size() / 3;
    }
    track_.chunks.clear();
    track_.chunks.shrink_to_fit();
    logf("track %s: %zu meshes, %zu triangles, %zu lamps", trackName(kind), trackMeshes_.size(), trackTris_, track_.lamps.size());
    lapStarted_ = false;
    lapCount_ = 0;
    bestLap_ = lastLap_ = 0;
    autopilot_ = Autopilot{};
}

void Game::resetCar(float dist) {
    TrackSample s = track_.sampleAt(dist);
    car_.reset(s.pos, std::atan2(s.dir.x, s.dir.z));
    car_.automatic = true;
    steerPos_ = 0;
    lapHint_ = track_.nearestSample(car_.pos);
    lastDist_ = track_.samples[lapHint_].dist;
    autopilot_ = Autopilot{};
    driftActive_ = false;
    combo_ = 0;
    smoke_.clear();
}

VehicleControls Game::readControls(float dt) {
    const InputState& in = vin_;
    VehicleControls c;
    c.tractionControl = tc_;
    c.abs = abs_;
    c.clutchOnHandbrake = clutchOnHandbrake_;
    float thr = (in.down[KEY_W] || in.down[KEY_UP]) ? 1.0f : 0.0f;
    float brk = (in.down[KEY_S] || in.down[KEY_DOWN]) ? 1.0f : 0.0f;
    float steer = ((in.down[KEY_D] || in.down[KEY_RIGHT]) ? 1.0f : 0.0f) - ((in.down[KEY_A] || in.down[KEY_LEFT]) ? 1.0f : 0.0f);
    float hb = in.down[KEY_SPACE] ? 1.0f : 0.0f;
    if (in.pad.connected) {
        thr = std::max(thr, in.pad.rt);
        brk = std::max(brk, in.pad.lt);
        if (std::fabs(in.pad.lx) > std::fabs(steer)) steer = in.pad.lx;
        if (in.pad.a) hb = 1;
    }
    if (mobile_ && screen_ == SCREEN_GAME) {
        if (tbGas_ >= 0 && touch_[tbGas_].held) thr = 1;
        if (tbBrake_ >= 0 && touch_[tbBrake_].held) brk = 1;
        if (tbHand_ >= 0 && touch_[tbHand_].held) hb = 1;
        if (steerMode_ == STEER_BUTTONS && tbLeft_ >= 0)
            steer = (touch_[tbRight_].held ? 1.0f : 0.0f) - (touch_[tbLeft_].held ? 1.0f : 0.0f);
    }
    if (mobile_ && steerMode_ == STEER_TILT && in.hasAccel) {
        c.absoluteSteer = true;
        c.steer = tilt_;
    } else if (mouseSteer_) {
        steerPos_ = clampf(steerPos_ + in.mouseDX * 0.0022f, -1, 1);
        c.absoluteSteer = true;
        c.steer = steerPos_;
        if (in.mouseL) thr = 1;
        if (in.mouseR) brk = 1;
    } else {
        c.steer = steer;
    }
    c.handbrake = hb;
    c.shiftUp = in.pressed[KEY_E] || in.pressed[KEY_SHIFT] || padPressed(in.pad.rb, prevPad_.rb);
    c.shiftDown = in.pressed[KEY_Q] || in.pressed[KEY_CTRL] || padPressed(in.pad.lb, prevPad_.lb);

    // Automatic gearbox: hold brake at a standstill for reverse; W goes forward again.
    float vf = car_.forwardSpeed();
    if (car_.automatic) {
        if (car_.gear >= 1 && vf < 0.8f && brk > 0.5f && thr < 0.1f) {
            reverseHold_ += dt;
            if (reverseHold_ > 0.35f) c.requestGear = -1;
        } else {
            reverseHold_ = 0;
        }
        if (car_.gear == -1) {
            if (vf > -0.8f && thr > 0.5f && brk < 0.1f) c.requestGear = 1;
            else std::swap(thr, brk);
        }
        if (car_.gear == 0) c.requestGear = 1;
    }
    c.throttle = thr;
    c.brake = brk;
    return c;
}

void Game::run() {
    double last = platform_.time();
    while (platform_.pump()) {
        // Phone: the window goes away in the background and comes back later.
        if (platform_.surfaceLost()) {
            gfx_->releaseSurface();
            audio_.setPaused(true);
            if (screen_ == SCREEN_GAME) { screen_ = SCREEN_PAUSE; pauseSel_ = 0; }
            saveSettings();
        }
        if (platform_.surfaceReady()) {
            gfx_->setSurface(platform_.nativeWindow());
            audio_.setPaused(false);
            last = platform_.time();
        }
        if (platform_.consumeResize()) {
            gfx_->resize(platform_.width(), platform_.height());
            if (mobile_) gfx_->setUIScale(std::max(0.8f, gfx_->height() / 760.0f));
        }
        if (platform_.minimized()) { platformSleep(30); last = platform_.time(); continue; }

        double now = platform_.time();
        float dt = (float)std::min(0.1, now - last);
        last = now;
        vin_ = platform_.input();
        if (mobile_) updateTouch(dt);
        const InputState& in = vin_;
        bool shotMode = !opt_.shot.empty();
        if (shotMode) dt = 1.0f / 60.0f;
        time_ += dt;
        frame_++;

        now_ = now;
        caret_ += dt;
        if (in.pressed[KEY_F11]) platform_.toggleFullscreen();
        if (in.pressed[KEY_F12]) {
            char name[64];
            snprintf(name, sizeof(name), "screenshot_%s.bmp", platformTimestamp().c_str());
            gfx_->requestScreenshot(name);
            notice_ = std::string("Скриншот: ") + name;
            noticeTimer_ = 2;
        }
        if (screen_ == SCREEN_MENU) handleMenu(in);
        else if (screen_ == SCREEN_PAUSE) handlePause(in);
        else handleGameKeys(in);
        if (quit_) break;

        // ---------------------------------------------------------------- time of day
        {
            float rate = 24.0f / (dayMinutes_ * 60.0f);  // game hours per real second
            if (screen_ == SCREEN_GAME && in.down[KEY_N]) rate = 2.0f;   // hold N: fast forward
            if (shotMode) rate = 0;
            bool hostTime = net_.mode() == NetSession::CLIENT && net_.connected() && net_.players[0].active && !net_.players[0].snaps.empty();
            if (hostTime) {
                float target = net_.players[0].snaps.back().s.hour;
                float d = target - hour_;
                if (d > 12) d -= 24;
                if (d < -12) d += 24;
                hour_ += std::fabs(d) > 1.0f ? d : d * expApproach(2.0f, dt);
            } else {
                hour_ += rate * dt;
            }
            hour_ = std::fmod(hour_ + 24.0f, 24.0f);
            updateWeather(dt, shotMode);
            SkyState sk = skyAt(hour_);
            bool dark = sk.lamps > 0.5f || std::max(rainAmt_, snowAmt_) > 0.6f;
            static bool wasDark = dark;
            if (dark != wasDark) { lightsManual_ = false; wasDark = dark; }
            if (!lightsManual_) headlights_ = dark;
        }

        // ---------------------------------------------------------------- simulation
        VehicleControls ctl = readControls(dt);
        if (screen_ != SCREEN_GAME) {  // menus: hold the car still
            ctl = VehicleControls{};
            ctl.brake = 1;
            ctl.handbrake = 1;
        }
        if (autopilotOn_ && screen_ == SCREEN_GAME) {
            ctl = autopilot_.drive(car_, track_);
            if (opt_.script == "drift" && opt_.frames > 0) {
                float tShot = opt_.frames / 60.0f;
                if (time_ > tShot - 1.6f) {
                    float t = time_ - (tShot - 1.6f);
                    ctl.absoluteSteer = false;
                    ctl.steer = t < 0.5f ? 1.0f : -0.2f;
                    ctl.handbrake = t < 0.3f ? 1.0f : 0.0f;
                    ctl.throttle = t < 0.3f ? 0.0f : 1.0f;
                    ctl.tractionControl = false;
                    ctl.brake = 0;
                }
            }
        }
        accum_ += dt;
        frameImpact_ = 0;
        int steps = 0;
        while (accum_ >= PHYS_DT && steps < 60) {
            car_.step(ctl, world_, PHYS_DT);
            frameImpact_ = std::max(frameImpact_, car_.wallImpact);
            ctl.shiftUp = ctl.shiftDown = false;
            ctl.requestGear = 99;
            accum_ -= PHYS_DT;
            steps++;
        }
        if (steps >= 60) accum_ = 0;

        updateRemotes(now, dt);
        updateLap(dt);
        updateDrift(dt, frameImpact_);
        updateSmoke(dt);
        updateCamera(dt);
        feedAudio();

        fpsFrames_++;
        fpsTimer_ += (float)(platform_.time() - now) + 0.0f;
        static double fpsStart = now;
        if (now - fpsStart >= 0.5) { fps_ = (float)(fpsFrames_ / (now - fpsStart)); fpsFrames_ = 0; fpsStart = now; }
        helpTimer_ -= dt;
        popupTimer_ -= dt;
        noticeTimer_ -= dt;

        prevPad_ = in.pad;
        if (frame_ <= 3 || frame_ % 600 == 0) logf("frame %d  audio %s", frame_, audio_.ok() ? "ready" : "not ready");
        bool takeShot = shotMode && frame_ == opt_.frames;
        if (takeShot) gfx_->requestScreenshot(opt_.shot.c_str());
        render();
        if (takeShot) break;
    }
}

void Game::updateLap(float dt) {
    int s = track_.nearestSample(car_.pos, lapHint_);
    lapHint_ = s;
    float L = track_.totalLength;
    float d = track_.samples[s].dist;
    if (lapStarted_) lapTime_ += dt;
    if (lastDist_ > L - 80 && d < 80) {  // crossed the line going forward
        if (lapStarted_ && cp1_ && cp2_) {
            lastLap_ = lapTime_;
            if (bestLap_ <= 0 || lapTime_ < bestLap_) bestLap_ = lapTime_;
            lapCount_++;
            popup_ = "КРУГ " + fmtTime(lastLap_);
            popupTimer_ = 3;
            popupColor_ = {0.6f, 0.9f, 1.0f, 1};
        }
        lapStarted_ = true;
        lapTime_ = 0;
        cp1_ = cp2_ = false;
    }
    if (d > L / 3 && d < L / 3 + 80) cp1_ = true;
    if (cp1_ && d > 2 * L / 3 && d < 2 * L / 3 + 80) cp2_ = true;
    lastDist_ = d;
}

void Game::updateDrift(float dt, float impact) {
    if (driveMode_ != MODE_DRIFT) { driftActive_ = false; combo_ = 0; return; }
    float ang = std::fabs(car_.driftAngle()) * 180.0f / PI;
    float kmh = car_.speed() * 3.6f;
    int contacts = 0;
    for (const WheelState& w : car_.wheels) contacts += w.contact ? 1 : 0;
    bool sliding = kmh > 25 && ang > 12 && ang < 100 && contacts >= 3 && car_.forwardSpeed() > 0;
    auto lose = [&](const char* why) {
        popup_ = why;
        popupTimer_ = 2;
        popupColor_ = {1, 0.3f, 0.25f, 1};
        driftActive_ = false;
        combo_ = 0;
        chain_ = 0;
        mult_ = 1;
    };
    if (driftActive_ && impact > 3.0f) { lose("УДАР — комбо сгорело"); return; }
    if (driftActive_ && ang > 110 && kmh > 10) { lose("РАЗВОРОТ"); return; }
    if (sliding) {
        driftActive_ = true;
        idle_ = 0;
        combo_ += ang * kmh * dt * 0.05f;
        chain_ += dt;
        mult_ = std::min(5, 1 + (int)(chain_ / 2.5f));
    } else if (driftActive_) {
        idle_ += dt;
        if (idle_ > 1.5f) {
            float pts = combo_ * mult_;
            total_ += pts;
            bestCombo_ = std::max(bestCombo_, pts);
            char b[64];
            snprintf(b, sizeof(b), "+%d", (int)pts);
            popup_ = b;
            popupTimer_ = 2.2f;
            popupColor_ = {1.0f, 0.85f, 0.3f, 1};
            driftActive_ = false;
            combo_ = 0;
            chain_ = 0;
            mult_ = 1;
        }
    }
}

void Game::emitSmoke(int slot, int i, Vec3 contact, float slip, int surface, bool front, Vec3 carVel, float dt) {
    float& acc = slot < 0 ? emitAcc_[i] : remote_[slot].emit[i];
    bool paved = surface == SURF_ASPHALT || surface == SURF_KERB || surface == SURF_CONCRETE;
    float speed = length(carVel);
    float rate;
    Vec3 color;
    if (paved) {
        rate = clampf((slip - 4.0f) * 7.0f, 0, 70) * (front ? 0.4f : 1.0f) * (1.0f - 0.8f * wetness_) * (1.0f - 0.7f * snowCover_);
        color = {0.92f, 0.92f, 0.93f};
    } else {
        rate = speed > 4.0f ? clampf((speed - 4.0f) * 1.2f + slip * 3.0f, 0, 40) : 0.0f;
        color = surface == SURF_SAND ? Vec3{0.75f, 0.66f, 0.50f} : Vec3{0.50f, 0.46f, 0.32f};
    }
    acc += rate * dt;
    while (acc >= 1.0f && smoke_.size() < (mobile_ ? 1400u : 3500u)) {
        acc -= 1.0f;
        Smoke s;
        s.pos = contact + Vec3{rng_.range(-0.25f, 0.25f), 0.2f, rng_.range(-0.25f, 0.25f)};
        s.vel = carVel * 0.15f + Vec3{rng_.range(-0.6f, 0.6f), rng_.range(0.3f, 0.9f), rng_.range(-0.6f, 0.6f)};
        s.color = color * rng_.range(0.9f, 1.05f);
        s.size = paved ? 0.35f : 0.5f;
        s.grow = paved ? rng_.range(1.4f, 2.0f) : 1.0f;
        s.age = 0;
        s.life = paved ? rng_.range(2.2f, 3.4f) : 1.6f;
        s.alpha0 = paved ? 0.36f : 0.3f;
        s.rot = rng_.f() * TAU;
        s.spin = rng_.range(-0.6f, 0.6f);
        smoke_.push_back(s);
    }
    acc = std::min(acc, 1.0f);

    // Spray from wet roads and powder from snow, thrown up behind the wheels.
    float sprayRate = 0;
    Vec3 sprayCol;
    if (wetness_ > 0.2f && paved) { sprayRate = clampf((speed - 6.0f) * 2.5f, 0, 60) * wetness_ * (front ? 0.5f : 1.0f); sprayCol = {0.8f, 0.83f, 0.86f}; }
    if (snowCover_ > 0.2f) { sprayRate = std::max(sprayRate, clampf((speed - 3.0f) * 2.0f + slip * 4.0f, 0, 60) * snowCover_); sprayCol = {0.95f, 0.96f, 1.0f}; }
    float& sacc = slot < 0 ? sprayAcc_[i] : remoteSpray_[slot][i];
    sacc += sprayRate * dt;
    while (sacc >= 1.0f && smoke_.size() < (mobile_ ? 1400u : 3500u)) {
        sacc -= 1.0f;
        Smoke s;
        s.pos = contact + Vec3{rng_.range(-0.2f, 0.2f), 0.15f, rng_.range(-0.2f, 0.2f)};
        s.vel = carVel * 0.55f + Vec3{rng_.range(-0.8f, 0.8f), rng_.range(0.6f, 1.6f), rng_.range(-0.8f, 0.8f)};
        s.color = sprayCol;
        s.size = 0.3f;
        s.grow = 1.6f;
        s.age = 0;
        s.life = rng_.range(0.7f, 1.1f);
        s.alpha0 = snowCover_ > 0.2f ? 0.3f : 0.16f;
        s.rot = rng_.f() * TAU;
        s.spin = 0;
        smoke_.push_back(s);
    }
    sacc = std::min(sacc, 1.0f);
}

void Game::updateSmoke(float dt) {
    for (int i = 0; i < 4; i++) {
        const WheelState& w = car_.wheels[i];
        if (w.contact) emitSmoke(-1, i, w.contactPos, w.slipSpeed, w.surface, w.front, car_.vel, dt);
    }
    for (Smoke& s : smoke_) {
        s.age += dt;
        s.vel = s.vel * std::exp(-1.3f * dt) + Vec3{0, 0.25f * dt, 0};
        s.pos += s.vel * dt;
        float f = s.age / s.life;
        s.size += s.grow * dt * (1.0f - f);
        s.rot += s.spin * dt;
    }
    smoke_.erase(std::remove_if(smoke_.begin(), smoke_.end(), [](const Smoke& s) { return s.age >= s.life; }), smoke_.end());
}

void Game::updateCamera(float dt) {
    const InputState& in = platform_.input();
    Mat4 B = car_.bodyMatrix();
    Vec3 F = car_.forward(), U = car_.up();
    float speed = car_.speed();
    int mode = screen_ == SCREEN_MENU ? CAM_ORBIT : cam_;
    if (mode == CAM_CHASE) {
        Vec3 fwdH = normalize(Vec3{F.x, 0, F.z});
        Vec3 velH = normalize(Vec3{car_.vel.x, 0, car_.vel.z});
        Vec3 dir = speed > 4.0f && car_.forwardSpeed() > 0 ? normalize(lerp(fwdH, velH, 0.45f)) : fwdH;
        float yawT = std::atan2(dir.x, dir.z);
        camYaw_ += wrapAngle(yawT - camYaw_) * expApproach(4.5f, dt);
        Vec3 back{std::sin(camYaw_), 0, std::cos(camYaw_)};
        float dist = 5.4f + speed * 0.025f;
        Vec3 want = car_.pos - back * dist + Vec3{0, 1.65f, 0};
        RayHit hit;
        if (world_.raycast(want + Vec3{0, 3, 0}, {0, -1, 0}, 6, hit)) want.y = std::max(want.y, hit.pos.y + 0.6f);
        camPos_ = lerp(camPos_, want, expApproach(14.0f, dt));
        Vec3 look = car_.pos + Vec3{0, 0.75f, 0} + back * 1.5f;
        camFwd_ = normalize(look - camPos_);
        camUp_ = {0, 1, 0};
        camFov_ = (58.0f + std::min(speed * 3.6f, 200.0f) * 0.04f) * PI / 180.0f;
    } else if (mode == CAM_HOOD) {
        camPos_ = transformPoint(B, carMeshes_.hoodCam);
        camFwd_ = F;
        camUp_ = U;
        camFov_ = 62.0f * PI / 180.0f;
    } else if (mode == CAM_COCKPIT) {
        camPos_ = transformPoint(B, carMeshes_.driverEye + Vec3{0, 0, kCars[carId_].interiorShift});
        float look = car_.steerAngle * 0.25f;
        camFwd_ = normalize(F * std::cos(look) + car_.right() * std::sin(look) - U * 0.05f);
        camUp_ = U;
        camFov_ = 56.0f * PI / 180.0f;
    } else {
        if (!mouseSteer_ && (in.mouseL || in.mouseR)) {
            orbitYaw_ += in.mouseDX * 0.006f;
            orbitPitch_ = clampf(orbitPitch_ + in.mouseDY * 0.004f, -0.05f, 1.2f);
        } else if (opt_.shot.empty() || screen_ == SCREEN_MENU) {
            orbitYaw_ += dt * 0.15f;
        }
        orbitDist_ = clampf(orbitDist_ - in.wheel * 0.6f, 3.5f, 20.0f);
        Vec3 off{std::sin(orbitYaw_) * std::cos(orbitPitch_), std::sin(orbitPitch_), std::cos(orbitYaw_) * std::cos(orbitPitch_)};
        Vec3 target = car_.pos + Vec3{0, 0.25f, 0};
        camPos_ = target + off * orbitDist_;
        RayHit hit;
        if (world_.raycast(camPos_ + Vec3{0, 3, 0}, {0, -1, 0}, 6, hit)) camPos_.y = std::max(camPos_.y, hit.pos.y + 0.3f);
        camFwd_ = normalize(target - camPos_);
        camUp_ = {0, 1, 0};
        camFov_ = 45.0f * PI / 180.0f;
    }
}

void Game::feedAudio() {
    if (!audio_.ok()) return;
    int n = audio_.samplesWanted();
    if (n <= 0) return;
    CarSoundInput si;
    si.rpm = car_.rpm();
    si.throttle = car_.throttleApplied;
    si.speed = car_.speed();
    float squeal = 0, rumble = 0;
    for (const WheelState& w : car_.wheels) {
        if (!w.contact) continue;
        bool paved = w.surface == SURF_ASPHALT || w.surface == SURF_KERB || w.surface == SURF_CONCRETE;
        if (paved) squeal = std::max(squeal, smoothstepf(2.5f, 10.0f, w.slipSpeed) * clampf(w.load / 3000.0f, 0.3f, 1.2f));
        else rumble = std::max(rumble, clampf(car_.speed() / 25.0f, 0, 1));
        if (w.surface == SURF_KERB) rumble = std::max(rumble, clampf(car_.speed() / 40.0f, 0, 0.6f));
    }
    si.squeal = clampf(squeal, 0, 1);
    si.rumble = rumble;
    si.impact = frameImpact_;
    si.interior = cam_ == CAM_COCKPIT;
    si.rain = rainAmt_;
    si.squeal *= (1.0f - 0.7f * wetness_) * (1.0f - 0.9f * snowCover_);
    si.rumble = std::max(si.rumble, snowCover_ * clampf(car_.speed() / 30.0f, 0, 0.5f));
    std::vector<float> buf(n);
    sound_.generate(buf.data(), n, audio_.sampleRate(), si);
    audio_.submit(buf.data(), n);
}

// Recorded sounds (assets/sounds, CC0, see THIRD_PARTY_NOTICES.txt). Missing files fall back to synthesis.
void Game::loadSounds() {
    struct { const char* file; int clip; float baseRpm; int loopFade; } list[] = {
        {"sounds/engine.wav", CarSound::CLIP_ENGINE, 1800.0f, 4096},
        {"sounds/skid.wav", CarSound::CLIP_SKID, 0.0f, 4096},
        {"sounds/impact.wav", CarSound::CLIP_IMPACT, 0.0f, 0},
    };
    for (auto& e : list) {
        std::vector<uint8_t> bytes;
        SoundClip clip;
        if (!platformReadFile(e.file, bytes) || !decodeWav(bytes.data(), bytes.size(), clip)) {
            logf("sound %s: missing, using synthesis", e.file);
            continue;
        }
        if (e.loopFade > 0) makeLoop(clip, e.loopFade);
        logf("sound %s: %.2f s at %d Hz", e.file, clip.pcm.size() / (float)clip.rate, clip.rate);
        sound_.setClip(e.clip, std::move(clip), e.baseRpm);
    }
}

void Game::text(float x, float y, const std::string& s, float scale, Vec4 c, bool shadow) {
    if (shadow) gfx_->drawText(x + 2 * scale, y + 2 * scale, s.c_str(), scale, {0, 0, 0, c.w * 0.6f});
    gfx_->drawText(x, y, s.c_str(), scale, c);
}

void Game::render() {
    SkyState sky = skyAt(hour_);
    applyWeatherToSky(sky);
    struct { Vec3 sunDir, sunColor, ambSky, ambGround, zenith, horizon, fog; float fogDensity, clouds, stars, exposure; bool night; } p{
        sky.sunDir, sky.sunColor, sky.ambSky, sky.ambGround, sky.zenith, sky.horizon, sky.fog, sky.fogDensity,
        0.5f + 0.48f * std::max(rainAmt_, snowAmt_), sky.stars, sky.exposure,
        sky.lamps > 0.5f};
    FrameSettings fs;
    fs.camPos = camPos_;
    fs.camFwd = camFwd_;
    fs.camUp = camUp_;
    fs.fovY = camFov_;
    fs.zNear = (cam_ == CAM_COCKPIT && screen_ != SCREEN_MENU) ? 0.05f : 0.12f;
    fs.zFar = 4000.0f;
    fs.sunDir = p.sunDir;
    fs.sunColor = p.sunColor;
    fs.ambientSky = p.ambSky;
    fs.ambientGround = p.ambGround;
    fs.skyZenith = p.zenith;
    fs.skyHorizon = p.horizon;
    fs.fogColor = p.fog;
    fs.fogDensity = p.fogDensity;
    fs.cloudCover = p.clouds;
    fs.starBrightness = p.stars;
    fs.exposure = p.exposure;
    fs.bloomStrength = p.night ? 0.09f : 0.05f;
    fs.time = time_;
    fs.debugView = opt_.debugView;
    fs.wetness = wetness_;
    fs.snow = snowCover_;
    fs.precipitation = rainAmt_ >= snowAmt_ ? (rainAmt_ > 0.01f ? 1 : 0) : 2;
    fs.precipIntensity = std::max(rainAmt_, snowAmt_);
    Vec3 fh = normalize(Vec3{camFwd_.x, 0, camFwd_.z});
    fs.shadowFocus = car_.pos + fh * 30.0f;
    fs.shadowExtent = 60.0f;

    gfx_->material(tm_.lampHead).emissive = Vec3{14, 12, 8} * sky.lamps;
    {
        // City at night: windows, shops and neon light up as the street lamps do.
        float L = sky.lamps;
        gfx_->material(tm_.lampHeadCool).emissive = Vec3{12, 13, 15} * L;
        for (int id : {tm_.facade0, tm_.facade1, tm_.facade2, tm_.facade3}) gfx_->material(id).emissive = Vec3{1.3f, 1.3f, 1.3f} * L;
        gfx_->material(tm_.storefront).emissive = Vec3{1.35f, 1.35f, 1.35f} * std::max(L, 0.25f);
        gfx_->material(tm_.sign).emissive = Vec3{3.0f, 3.0f, 3.0f} * std::max(L, 0.35f);
        gfx_->material(tm_.billboard).emissive = Vec3{1.2f, 1.2f, 1.2f} * std::max(L, 0.3f);
    }
    // Speed: radial blur and a wider field of view are set up here for every track.
    float spd = car_.speed();
    fs.speedBlur = screen_ == SCREEN_GAME && cam_ != CAM_COCKPIT ? clampf((spd - 25.0f) / 45.0f, 0, 1) * 0.9f : 0.0f;
    fs.vignette = 0.38f;
    fs.chromatic = 0.012f;
    fs.grain = 0.018f;
    if (track_.kind == TRACK_CITY) {
        float L = sky.lamps, wet = std::max(rainAmt_, wetness_ * 0.6f);
        // Light pollution: the sky over a city never gets black.
        fs.skyHorizon = fs.skyHorizon + Vec3{0.055f, 0.035f, 0.05f} * L;
        fs.skyZenith = fs.skyZenith + Vec3{0.012f, 0.010f, 0.022f} * L;
        fs.fogColor = fs.fogColor + Vec3{0.04f, 0.028f, 0.042f} * L;
        fs.ambientSky = fs.ambientSky + Vec3{0.018f, 0.016f, 0.026f} * L;
        fs.ambientGround = fs.ambientGround + Vec3{0.03f, 0.02f, 0.012f} * L;
        fs.fogDensity = std::max(fs.fogDensity, 0.0011f + 0.0012f * wet);
        fs.heightFog = (0.0025f + 0.004f * wet) * L;
        fs.heightFogFalloff = 0.06f;
        fs.lightScatter = 0.0f * (0.012f + 0.03f * wet) * L;
        fs.bloomStrength = p.night ? 0.06f : 0.04f;
        // teal shadows, warm highlights
        fs.gradeShadows = lerp(Vec3{1, 1, 1}, Vec3{0.86f, 0.98f, 1.10f}, L);
        fs.gradeHighlights = lerp(Vec3{1, 1, 1}, Vec3{1.08f, 1.0f, 0.9f}, L);
        fs.saturation = 1.12f;
        fs.contrast = 1.08f;
        fs.vignette = 0.45f;
        fs.shadowExtent = 50.0f;
    }
    gfx_->material(cm_.gauge).emissive = p.night || headlights_ ? Vec3{0.5f, 0.5f, 0.5f} : Vec3{0.06f, 0.06f, 0.06f};

    bool braking = car_.brakeApplied > 0.1f;
    auto carLights = [&](const Vehicle& v, int car, bool lights, bool brk) {
        const CarDef& cd = kCars[std::clamp(car, 0, CAR_COUNT - 1)];
        Mat4 B = v.bodyMatrix();
        Vec3 F = v.forward(), U = v.up(), R = v.right();
        if (lights) {
            for (int side = -1; side <= 1; side += 2) {
                Light l;
                l.pos = transformPoint(B, carGfx_[car].glb ? Vec3{side * cd.headlamp.x, -0.48f + cd.headlamp.y, cd.headlamp.z}
                                                            : Vec3{side * 0.54f, -0.48f + 0.72f, 2.15f});
                l.dir = normalize(F - U * 0.06f + R * (side * 0.03f));
                l.color = {16, 15, 12.5f};
                l.range = 75;
                l.spotCosOuter = 0.86f;
                l.spotCosInner = 0.96f;
                fs.lights.push_back(l);
            }
        }
        if (lights || brk) {
            Light l;
            l.pos = transformPoint(B, {0, -0.48f + 0.75f, -2.5f});
            l.color = Vec3{2.2f, 0.06f, 0.03f} * (brk ? 1.6f : 0.5f);
            l.range = 5;
            fs.lights.push_back(l);
        }
    };
    carLights(car_, carId_, headlights_, braking);
    {
        // Headlights of the two nearest other players.
        std::vector<std::pair<float, int>> near2;
        for (int k = 0; k < NET_MAX_PLAYERS; k++)
            if (remote_[k].valid) near2.push_back({length2(remote_[k].vis.pos - camPos_), k});
        std::sort(near2.begin(), near2.end());
        for (size_t i = 0; i < near2.size() && i < 2; i++) {
            const RemoteView& r = remote_[near2[i].second];
            carLights(r.vis, r.car, (r.st.flags & 1) != 0, (r.st.flags & 2) != 0);
        }
    }
    if (sky.lamps > 0.01f) {
        std::vector<std::pair<float, int>> nearLamps;
        for (size_t i = 0; i < track_.lamps.size(); i++) {
            Vec3 d = track_.lamps[i].pos - camPos_;
            float d2 = length2(d);
            if (dot(d, camFwd_) < -12.0f) d2 *= 4.0f;  // lamps behind the camera matter less
            nearLamps.push_back({d2, (int)i});
        }
        std::sort(nearLamps.begin(), nearLamps.end());
        for (size_t k = 0; k < nearLamps.size() && fs.lights.size() < (size_t)(mobile_ ? 10 : MAX_LIGHTS); k++) {
            const TrackLamp& lamp = track_.lamps[nearLamps[k].second];
            Light l;
            l.pos = lamp.pos;
            l.dir = lamp.dir;
            l.color = lamp.color * sky.lamps;
            l.range = lamp.range;
            l.spotCosOuter = lamp.cosOuter;
            l.spotCosInner = lamp.cosInner;
            fs.lights.push_back(l);
        }
    }

    gfx_->beginFrame(fs);
    for (int id : trackMeshes_) gfx_->drawMesh(id, identity());

    drawCar(car_, carId_, -1, headlights_, braking, cam_ == CAM_COCKPIT && screen_ != SCREEN_MENU);
    for (int k = 0; k < NET_MAX_PLAYERS; k++)
        if (remote_[k].valid)
            drawCar(remote_[k].vis, std::max(remote_[k].car, 0), paintMats_[remote_[k].st.paint % 6], (remote_[k].st.flags & 1) != 0, (remote_[k].st.flags & 2) != 0, false);

    // Smoke, sorted far to near.
    std::vector<std::pair<float, int>> order;
    order.reserve(smoke_.size());
    for (size_t i = 0; i < smoke_.size(); i++) order.push_back({length2(smoke_[i].pos - camPos_), (int)i});
    std::sort(order.begin(), order.end(), [](auto& a, auto& b) { return a.first > b.first; });
    std::vector<Particle> parts;
    parts.reserve(order.size());
    for (auto& o : order) {
        const Smoke& s = smoke_[o.second];
        float f = s.age / s.life;
        Particle pt;
        pt.pos = s.pos;
        pt.size = s.size;
        pt.rot = s.rot;
        pt.color = s.color;
        pt.alpha = s.alpha0 * std::pow(1.0f - f, 1.5f) * std::min(1.0f, s.age * 8.0f);
        parts.push_back(pt);
    }
    gfx_->drawParticles(parts);

    if (screen_ == SCREEN_MENU) drawMenu();
    else {
        if (showHud_) drawHud();
        drawOnlineHud();
        if (screen_ == SCREEN_PAUSE) drawPause();
    }
    if (mobile_) drawTouch();
    gfx_->endFrame(true);
}

void Game::drawHud() {
    float W = gfx_->uiWidth(), H = gfx_->uiHeight();
    Vec4 white{1, 1, 1, 1}, dim{1, 1, 1, 0.7f}, accent{1.0f, 0.78f, 0.25f, 1};
    char b[256];

    // Speed, gear, rpm: bottom right (on phones: left, above the steering buttons).
    float px = mobile_ ? 20 : W - 330, py = mobile_ ? H - 420 : H - 160;
    gfx_->drawRect(px, py, 310, 140, {0, 0, 0, 0.35f});
    int kmh = (int)(car_.speed() * 3.6f + 0.5f);
    snprintf(b, sizeof(b), "%3d", kmh);
    text(px + 120, py + 10, b, 3.2f, white);
    text(px + 250, py + 62, "км/ч", 1.0f, dim);
    const char* g = car_.gear < 0 ? "R" : (car_.gear == 0 ? "N" : nullptr);
    if (!g) { snprintf(b, sizeof(b), "%d", car_.gear); g = b; }
    std::string gs = g;
    text(px + 18, py + 10, gs, 3.2f, accent);
    float rpm = car_.rpm(), maxR = 8500;
    int segs = 34;
    for (int i = 0; i < segs; i++) {
        float r0 = maxR * i / segs;
        bool lit = rpm > r0;
        Vec4 c = r0 > car_.setup.redline - 600 ? Vec4{1, 0.2f, 0.15f, 1} : (r0 > 5000 ? Vec4{1, 0.8f, 0.2f, 1} : Vec4{0.4f, 1, 0.5f, 1});
        if (!lit) c = {0.25f, 0.25f, 0.25f, 0.6f};
        gfx_->drawRect(px + 14 + i * 8.4f, py + 100, 6.5f, 14, c);
    }
    snprintf(b, sizeof(b), "%5.0f об/мин", rpm);
    text(px + 14, py + 118, b, 0.75f, dim, false);
    std::string flags = std::string(car_.automatic ? "АКПП" : "МКПП") + (tc_ ? "  TC" : "") + (abs_ ? "  ABS" : "");
    text(px + 300 - gfx_->textWidth(flags.c_str(), 0.75f), py + 118, flags, 0.75f, dim, false);

    // Laps: top left.
    gfx_->drawRect(14, 14, 300, 108, {0, 0, 0, 0.35f});
    snprintf(b, sizeof(b), "КРУГ %d", lapCount_ + (lapStarted_ ? 1 : 0));
    text(26, 22, b, 1.0f, accent);
    text(26, 46, lapStarted_ ? fmtTime(lapTime_) : "старт на линии", 1.4f, white);
    text(26, 84, "лучший " + fmtTime(bestLap_), 0.8f, dim, false);
    text(26, 100, "прошлый " + fmtTime(lastLap_), 0.8f, dim, false);

    // Drift score: top centre.
    snprintf(b, sizeof(b), "ОЧКИ %d", (int)total_);
    if (driveMode_ == MODE_DRIFT) text(W * 0.5f - gfx_->textWidth(b, 1.0f) * 0.5f, 18, b, 1.0f, dim);
    if (driftActive_) {
        snprintf(b, sizeof(b), "ДРИФТ %d  x%d", (int)combo_, mult_);
        text(W * 0.5f - gfx_->textWidth(b, 1.8f) * 0.5f, 44, b, 1.8f, accent);
        snprintf(b, sizeof(b), "%2.0f°", std::fabs(car_.driftAngle()) * 180 / PI);
        text(W * 0.5f - gfx_->textWidth(b, 1.0f) * 0.5f, 92, b, 1.0f, white);
    }
    if (popupTimer_ > 0) {
        Vec4 c = popupColor_;
        c.w = clampf(popupTimer_, 0, 1);
        text(W * 0.5f - gfx_->textWidth(popup_.c_str(), 1.6f) * 0.5f, H * 0.28f, popup_, 1.6f, c);
    }
    if (noticeTimer_ > 0) {
        Vec4 c = white;
        c.w = clampf(noticeTimer_, 0, 1);
        text(W * 0.5f - gfx_->textWidth(notice_.c_str(), 1.0f) * 0.5f, mobile_ ? H * 0.6f : H - 60, notice_, 1.0f, c);
    }

    // FPS and camera: top right.
    snprintf(b, sizeof(b), "%3.0f FPS  камера: %s  %s  %s  %s", fps_, kCamNames[cam_], clockText(hour_).c_str(), kWeatherNames[weather_],
             driveMode_ == MODE_DRIFT ? "ДРИФТ" : "ОБЫЧНЫЙ");
    text(W - gfx_->textWidth(b, 0.8f) - 16, mobile_ ? 88 : 16, b, 0.8f, dim, false);
    if (autopilotOn_) text(W - 230, 40, "АВТОПИЛОТ (F3)", 0.9f, accent, false);

    if (showHelp_) {
        const char* lines[] = {"W/S газ/тормоз  A/D руль  Пробел ручник",
                               "E/Q передача  T автомат/ручная  R на трассу",
                               "C камера  M руль мышью  N (держать) ускорить время",
                               "G режим: обычный/дрифт  F4 погода  L фары",
                               "P цвет  1 TC  2 ABS  3 сцепл. на ручнике",
                               "F1 телеметрия  F2 HUD  F3 автопилот  F11 экран",
                               "Геймпад: RT/LT газ/тормоз, A ручник, RB/LB передачи, Y камера",
                               "H скрыть подсказку"};
        float y = H - 190;
        gfx_->drawRect(14, y - 54, 600, 8 * 22 + 20, {0, 0, 0, 0.35f});
        y -= 22;
        y -= 22;
        for (const char* l : lines) { text(26, y, l, 0.8f, dim, false); y += 22; }
    }

    if (showTelemetry_) {
        float x = W - 520, y = 70;
        gfx_->drawRect(x - 12, y - 8, 510, 300, {0, 0, 0, 0.55f});
        const char* names[4] = {"ПЛ", "ПП", "ЗЛ", "ЗП"};
        text(x, y, "кол  нагр.Н  скольж  угол°  ω рад/с  покрытие", 0.75f, accent, false);
        y += 20;
        for (int i = 0; i < 4; i++) {
            const WheelState& w = car_.wheels[i];
            snprintf(b, sizeof(b), "%s  %6.0f  %+6.2f  %+5.1f  %7.1f  %s", names[i], w.load, w.slipRatio, w.slipAngle * 180 / PI, w.omega,
                     w.contact ? surfaceName(w.surface) : "в воздухе");
            text(x, y, b, 0.75f, white, false);
            y += 19;
        }
        y += 8;
        snprintf(b, sizeof(b), "двигатель %5.0f об/мин  момент %4.0f Н·м  газ %3.0f%%", car_.rpm(), car_.engineTorque(car_.rpm()),
                 car_.throttleApplied * 100);
        text(x, y, b, 0.75f, white, false); y += 19;
        snprintf(b, sizeof(b), "сцепление %s  передача %d  руль %+5.1f°", car_.clutchLocked ? "замкнуто" : "буксует", car_.gear,
                 car_.steerAngle * 180 / PI);
        text(x, y, b, 0.75f, white, false); y += 19;
        snprintf(b, sizeof(b), "угол дрифта %+5.1f°  скорость %5.1f м/с  TC %.2f", car_.driftAngle() * 180 / PI, car_.speed(), car_.tcFactor);
        text(x, y, b, 0.75f, white, false); y += 19;
        snprintf(b, sizeof(b), "физика 360 Гц  вызовов %d  треуг. трассы %zu", gfx_->drawCallsLastFrame(), trackTris_);
        text(x, y, b, 0.75f, white, false); y += 19;
        snprintf(b, sizeof(b), "рекорд комбо %d  дым %zu  %s", (int)bestCombo_, smoke_.size(), gfx_->deviceName());
        text(x, y, b, 0.75f, white, false); y += 19;
#ifdef _WIN32
        const char* audioName = "XAudio2";
#else
        const char* audioName = "AAudio";
#endif
        snprintf(b, sizeof(b), "звук: %s  модель: %s", audio_.ok() ? audioName : "нет устройства", modelInfo_.c_str());
        text(x, y, b, 0.75f, white, false);
    }
}

// ====================================================================== online

void Game::loadSettings() {
    FILE* f = fopen("settings.ini", "r");
    if (!f) {
        char b[32];
        snprintf(b, sizeof(b), "Игрок%d", 100 + (int)(platformTicks() % 900));
        nick_ = b;
        return;
    }
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        std::string l = line;
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        std::string k = l.substr(0, eq), v = l.substr(eq + 1);
        if (k == "name" && !v.empty()) nick_ = v;
        else if (k == "ip") ipText_ = v;
        else if (k == "port") port_ = std::clamp(atoi(v.c_str()), 1, 65535);
        else if (k == "paint") { paint_ = std::clamp(atoi(v.c_str()), 0, 5); applyPaint(); }
        else if (k == "mode") driveMode_ = atoi(v.c_str()) ? MODE_DRIFT : MODE_NORMAL;
        else if (k == "weather") weather_ = std::clamp(atoi(v.c_str()), 0, 2);
        else if (k == "day_minutes") dayMinutes_ = clampf((float)atof(v.c_str()), 1.0f, 600.0f);
        else if (k == "car") carId_ = std::clamp(atoi(v.c_str()), 0, CAR_COUNT - 1);
        else if (k == "track") trackKind_ = std::clamp(atoi(v.c_str()), 0, TRACK_COUNT - 1);
        else if (k == "steer") steerMode_ = atoi(v.c_str()) ? STEER_TILT : STEER_BUTTONS;
        else if (k == "quality") quality_ = std::clamp(atoi(v.c_str()), 0, 2);
        else if (k == "automatic") car_.automatic = atoi(v.c_str()) != 0;
    }
    fclose(f);
}

void Game::saveSettings() {
    FILE* f = fopen("settings.ini", "w");
    if (!f) return;
    fprintf(f, "name=%s\nip=%s\nport=%d\npaint=%d\nmode=%d\nweather=%d\nday_minutes=%g\nsteer=%d\nquality=%d\nautomatic=%d\ncar=%d\ntrack=%d\n", nick_.c_str(),
            ipText_.c_str(), port_, paint_, driveMode_, weather_, dayMinutes_, steerMode_, quality_, car_.automatic ? 1 : 0, carId_, trackKind_);
    fclose(f);
}

bool Game::startOnline(bool host) {
    std::string err;
    bool ok = host ? net_.startHost((uint16_t)port_, nick_, paint_, err)
                   : net_.startClient(ipText_, (uint16_t)port_, nick_, paint_, err);
    if (!ok) {
        menuStatus_ = err;
        logf("online failed: %s", err.c_str());
        return false;
    }
    logf("online: %s", host ? "host" : ("join " + ipText_).c_str());
    menuStatus_.clear();
    return true;
}

static void popUtf8(std::string& s) {
    if (s.empty()) return;
    size_t i = s.size() - 1;
    while (i > 0 && (s[i] & 0xC0) == 0x80) i--;
    s.erase(i);
}

void Game::handleMenu(const InputState& in) {
    if (in.pressed[KEY_UP]) menuSel_ = (menuSel_ + MI_COUNT - 1) % MI_COUNT;
    if (in.pressed[KEY_DOWN] || in.pressed[KEY_TAB]) menuSel_ = (menuSel_ + 1) % MI_COUNT;
    bool toggle = in.pressed[KEY_LEFT] || in.pressed[KEY_RIGHT] || in.pressed[KEY_ENTER];
    if (menuSel_ == MI_CAR && toggle) {
        selectCar(carId_ + (in.pressed[KEY_LEFT] ? -1 : 1), false);
        saveSettings();
        return;
    }
    if (menuSel_ == MI_MODE && toggle) {
        driveMode_ = driveMode_ == MODE_DRIFT ? MODE_NORMAL : MODE_DRIFT;
        applyDriveMode();
        return;
    }
    if (menuSel_ == MI_WEATHER && toggle) {
        setWeather((weather_ + (in.pressed[KEY_LEFT] ? 2 : 1)) % 3, false);
        return;
    }
    if (menuSel_ == MI_TRACK && toggle) {
        trackKind_ = (trackKind_ + 1) % TRACK_COUNT;
        FrameSettings fs;
        gfx_->beginFrame(fs);
        gfx_->drawRect(0, 0, gfx_->uiWidth(), gfx_->uiHeight(), {0.02f, 0.02f, 0.03f, 1});
        text(40, gfx_->uiHeight() - 80, std::string("Загрузка: ") + trackName(trackKind_) + "…", 1.6f, {1, 1, 1, 1});
        gfx_->endFrame(true);
        loadTrack(trackKind_);
        resetCar(opt_.startDist);
        saveSettings();
        return;
    }
    std::string* field = menuSel_ == MI_NICK ? &nick_ : (menuSel_ == MI_JOIN ? &ipText_ : nullptr);
    if (field) {
        if (in.pressed[KEY_BACKSPACE]) popUtf8(*field);
        for (char c : in.text)
            if (field->size() < (field == &nick_ ? 22u : 40u)) field->push_back(c);
        // Typing in the IP field: only characters that can appear in an address.
        if (field == &ipText_) {
            std::string clean;
            for (char c : ipText_)
                if ((c >= '0' && c <= '9') || c == '.' || c == ':' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-') clean += c;
            ipText_ = clean;
        }
    }
    if (in.pressed[KEY_ESCAPE]) quit_ = true;
    if (!in.pressed[KEY_ENTER]) return;
    if (nick_.empty()) nick_ = "Игрок";
    switch (menuSel_) {
        case MI_NICK: menuSel_ = MI_SINGLE; break;
        case MI_SINGLE:
            net_.stop();
            saveSettings();
            screen_ = SCREEN_GAME;
            break;
        case MI_HOST:
            saveSettings();
            if (startOnline(true)) { screen_ = SCREEN_GAME; pushEvent(net_.status()); }
            break;
        case MI_JOIN:
            if (ipText_.empty()) { menuStatus_ = mobile_ ? "Введите IP хоста, например 192.168.1.5" : "Введите IP хоста из Radmin VPN, например 26.123.45.67"; break; }
            saveSettings();
            if (startOnline(false)) screen_ = SCREEN_GAME;
            break;
        case MI_EXIT: quit_ = true; break;
    }
    if (screen_ == SCREEN_GAME) { resetCar(opt_.startDist); lapStarted_ = false; applyDriveMode(); }
}

void Game::setWeather(int w, bool notify) {
    weather_ = std::clamp(w, 0, 2);
    if (notify) {
        notice_ = std::string("Погода: ") + kWeatherNames[weather_];
        noticeTimer_ = 2;
    }
}

void Game::updateWeather(float dt, bool instant) {
    // Online: everybody follows the host's weather.
    if (net_.mode() == NetSession::CLIENT && net_.connected() && net_.players[0].active && !net_.players[0].snaps.empty()) {
        int w = net_.players[0].snaps.back().s.weather;
        weather_ = std::clamp(w & 15, 0, 2);
        int tk = (w >> 4) & 15;
        if (tk < TRACK_COUNT && tk != track_.kind) {
            trackKind_ = tk;
            loadTrack(tk);
            resetCar(opt_.startDist);
            pushEvent(std::string("Хост выбрал трассу: ") + trackName(tk));
        }
    }
    float rainT = weather_ == WEATHER_RAIN ? 1.0f : 0.0f, snowT = weather_ == WEATHER_SNOW ? 1.0f : 0.0f;
    if (instant) {
        rainAmt_ = wetness_ = rainT;
        snowAmt_ = snowCover_ = snowT;
    } else {
        auto approach = [&](float& v, float target, float upTime, float downTime) {
            float rate = dt / (target > v ? upTime : downTime);
            v = target > v ? std::min(target, v + rate) : std::max(target, v - rate);
        };
        approach(rainAmt_, rainT, 6.0f, 6.0f);
        approach(snowAmt_, snowT, 6.0f, 6.0f);
        approach(wetness_, std::max(rainAmt_, snowAmt_ * 0.3f), 12.0f, 45.0f);
        approach(snowCover_, snowAmt_, 30.0f, 60.0f);
    }
    car_.setup.weatherGrip = (1.0f - 0.28f * wetness_) * (1.0f - 0.5f * snowCover_);
}

void Game::applyWeatherToSky(SkyState& s) const {
    float oc = std::max(rainAmt_, snowAmt_ * 0.9f);  // overcast
    if (oc <= 0.001f) return;
    auto grey = [](Vec3 c, float k) { float l = c.x * 0.3f + c.y * 0.55f + c.z * 0.15f; return Vec3{l, l, l * 1.04f} * k; };
    float snowish = snowAmt_ > rainAmt_ ? 1.0f : 0.0f;
    s.sunColor = s.sunColor * (1.0f - 0.82f * oc);
    s.ambSky = lerp(s.ambSky, grey(s.ambSky, 1.0f + 0.25f * snowish), oc);
    s.zenith = lerp(s.zenith, grey(s.horizon, 0.75f + 0.25f * snowish), oc);
    s.horizon = lerp(s.horizon, grey(s.horizon, 0.85f + 0.2f * snowish), oc);
    s.fog = lerp(s.fog, grey(s.horizon, 0.8f + 0.25f * snowish), oc);
    s.fogDensity *= 1.0f + oc * (2.0f + 2.0f * snowish);
    s.stars *= 1.0f - oc;
    s.exposure *= 1.0f + 0.15f * oc;
}

std::vector<int> Game::pauseItems() const {
    if (!mobile_) return {P_RESUME, P_CAR, P_QUALITY, P_MENU, P_EXIT};
    return {P_RESUME, P_CAR, P_STEER, P_GEARBOX, P_MODE, P_WEATHER, P_QUALITY, P_PAINT, P_MENU, P_EXIT};
}

std::string Game::pauseLabel(int id) const {
    static const char* q[3] = {"низкая", "средняя", "высокая"};
    switch (id) {
        case P_RESUME: return "Продолжить";
        case P_CAR: return std::string("Машина:  « ") + kCars[carId_].name + " »";
        case P_STEER: return std::string("Руль:  « ") + (steerMode_ == STEER_TILT ? "наклон телефона" : "кнопки") + " »";
        case P_GEARBOX: return std::string("Коробка:  « ") + (car_.automatic ? "автомат" : "ручная") + " »";
        case P_MODE: return std::string("Режим езды:  « ") + (driveMode_ == MODE_DRIFT ? "дрифт" : "обычный") + " »";
        case P_WEATHER: return std::string("Погода:  « ") + kWeatherNames[weather_] + " »";
        case P_QUALITY: return std::string("Графика:  « ") + q[quality_] + " »";
        case P_PAINT: return std::string("Цвет машины:  « ") + kPaints[paint_].name + " »";
        case P_MENU: return net_.active() ? "Отключиться и выйти в меню" : "Главное меню";
        default: return "Выход из игры";
    }
}

void Game::resumeGame() {
    screen_ = SCREEN_GAME;
    if (mobile_ && steerMode_ == STEER_TILT) touch_.calibrateTilt(vin_);
}

void Game::activatePause(int id) {
    switch (id) {
        case P_RESUME: resumeGame(); break;
        case P_CAR: selectCar(carId_ + 1, true); saveSettings(); break;
        case P_STEER:
            steerMode_ = steerMode_ == STEER_TILT ? STEER_BUTTONS : STEER_TILT;
            if (steerMode_ == STEER_TILT && !vin_.hasAccel) { notice_ = "Нет датчика наклона: руль кнопками"; noticeTimer_ = 2.5f; steerMode_ = STEER_BUTTONS; }
            saveSettings();
            break;
        case P_GEARBOX: car_.automatic = !car_.automatic; saveSettings(); break;
        case P_MODE: driveMode_ = driveMode_ == MODE_DRIFT ? MODE_NORMAL : MODE_DRIFT; applyDriveMode(); saveSettings(); break;
        case P_WEATHER:
            if (net_.mode() == NetSession::CLIENT && net_.connected()) { notice_ = "Погоду меняет хост"; noticeTimer_ = 2; }
            else { setWeather((weather_ + 1) % 3, false); saveSettings(); }
            break;
        case P_QUALITY: quality_ = (quality_ + 1) % 3; applyQuality(); saveSettings(); break;
        case P_PAINT: paint_ = (paint_ + 1) % 6; applyPaint(); saveSettings(); break;
        case P_MENU: net_.stop(); screen_ = SCREEN_MENU; menuSel_ = MI_SINGLE; break;
        default: quit_ = true; break;
    }
}

void Game::handlePause(const InputState& in) {
    std::vector<int> items = pauseItems();
    const int n = (int)items.size();
    if (pauseSel_ >= n) pauseSel_ = 0;
    if (in.pressed[KEY_UP]) pauseSel_ = (pauseSel_ + n - 1) % n;
    if (in.pressed[KEY_DOWN]) pauseSel_ = (pauseSel_ + 1) % n;
    if (in.pressed[KEY_ESCAPE]) { resumeGame(); return; }
    if (!in.pressed[KEY_ENTER]) return;
    activatePause(items[pauseSel_]);
}

void Game::handleGameKeys(const InputState& in) {
    if (in.pressed[KEY_ESCAPE]) {
        if (platform_.mouseCaptured()) { platform_.setMouseCaptured(false); mouseSteer_ = false; }
        else { screen_ = SCREEN_PAUSE; pauseSel_ = 0; }
        return;
    }
    if (in.pressed[KEY_C] || padPressed(in.pad.y, prevPad_.y)) cam_ = (cam_ + 1) % CAM_COUNT;
    if (in.pressed[KEY_L]) { headlights_ = !headlights_; lightsManual_ = true; }
    if (in.pressed[KEY_F4]) {
        if (net_.mode() == NetSession::CLIENT && net_.connected()) { notice_ = "Погоду меняет хост"; noticeTimer_ = 2; }
        else { setWeather((weather_ + 1) % 3, true); saveSettings(); }
    }
    if (in.pressed[KEY_G]) {
        driveMode_ = driveMode_ == MODE_DRIFT ? MODE_NORMAL : MODE_DRIFT;
        applyDriveMode();
        notice_ = driveMode_ == MODE_DRIFT ? "Режим: ДРИФТ (руль 52°, блокировка, без TC)" : "Режим: ОБЫЧНАЯ ЕЗДА (больше сцепления, TC)";
        noticeTimer_ = 2.5f;
        saveSettings();
    }
    if (in.pressed[KEY_P]) { paint_ = (paint_ + 1) % 6; applyPaint(); notice_ = std::string("Цвет: ") + kPaints[paint_].name; noticeTimer_ = 2; }
    if (in.pressed[KEY_M]) {
        mouseSteer_ = !mouseSteer_;
        platform_.setMouseCaptured(mouseSteer_);
        steerPos_ = 0;
        notice_ = mouseSteer_ ? "Руление мышью: ВКЛ (ЛКМ газ, ПКМ тормоз)" : "Руление мышью: ВЫКЛ";
        noticeTimer_ = 2.5f;
    }
    if (in.pressed[KEY_T]) { car_.automatic = !car_.automatic; notice_ = car_.automatic ? "Коробка: автомат" : "Коробка: ручная (E/Q)"; noticeTimer_ = 2; }
    if (in.pressed[KEY_1]) { tc_ = !tc_; notice_ = tc_ ? "Трекшн-контроль: ВКЛ" : "Трекшн-контроль: ВЫКЛ"; noticeTimer_ = 2; }
    if (in.pressed[KEY_2]) { abs_ = !abs_; notice_ = abs_ ? "ABS: ВКЛ" : "ABS: ВЫКЛ"; noticeTimer_ = 2; }
    if (in.pressed[KEY_3]) { clutchOnHandbrake_ = !clutchOnHandbrake_; notice_ = clutchOnHandbrake_ ? "Сцепление на ручнике: ВКЛ" : "Сцепление на ручнике: ВЫКЛ"; noticeTimer_ = 2; }
    if (in.pressed[KEY_R] || padPressed(in.pad.back, prevPad_.back)) {
        int s = track_.nearestSample(car_.pos, lapHint_);
        resetCar(track_.samples[s].dist);
        lapStarted_ = false;
    }
    if (in.pressed[KEY_F1]) showTelemetry_ = !showTelemetry_;
    if (in.pressed[KEY_F2]) showHud_ = !showHud_;
    if (in.pressed[KEY_F3]) autopilotOn_ = !autopilotOn_;
    if (in.pressed[KEY_H]) showHelp_ = !showHelp_;
}

CarNetState Game::packLocal() const {
    CarNetState s;
    for (int k = 0; k < 3; k++) { s.pos[k] = (&car_.pos.x)[k]; s.vel[k] = (&car_.vel.x)[k]; }
    netPackRot(s, car_.rot);
    s.steer = car_.steerAngle;
    for (int i = 0; i < 4; i++) {
        const WheelState& w = car_.wheels[i];
        s.sus[i] = (uint8_t)clampf(w.susLength * 500.0f, 0, 255);   // 2 mm units
        s.omega[i] = (int16_t)clampf(w.omega * 10.0f, -32000, 32000);
        s.slip[i] = (uint8_t)(w.contact ? clampf(w.slipSpeed * 4.0f, 0, 255) : 0);
        s.surface |= (uint8_t)((w.surface & 3) << (i * 2));
    }
    s.rpm = (uint16_t)clampf(car_.rpm(), 0, 65000);
    s.throttle = (uint8_t)(car_.throttleApplied * 255);
    s.brake = (uint8_t)(clampf(car_.brakeApplied, 0, 1) * 255);
    s.gear = (int8_t)car_.gear;
    s.flags = (headlights_ ? 1 : 0) | (car_.brakeApplied > 0.1f ? 2 : 0);
    s.paint = (uint8_t)paint_;
    s.car = (uint8_t)carId_;
    s.points = (int32_t)total_;
    s.hour = hour_;
    s.mode = (uint8_t)driveMode_;
    s.weather = (uint8_t)(weather_ | (trackKind_ << 4));  // high bits: which track the host drives
    return s;
}

void Game::updateRemotes(double now, float dt) {
    if (net_.active()) {
        CarNetState mine = packLocal();
        net_.update(now, screen_ == SCREEN_MENU ? nullptr : &mine);
        for (const std::string& e : net_.takeEvents()) pushEvent(e);
        if (!net_.active() && screen_ != SCREEN_MENU && !net_.status().empty()) {
            // Connection failed or dropped: back to the menu with the reason.
            menuStatus_ = net_.status();
            screen_ = SCREEN_MENU;
            menuSel_ = MI_JOIN;
            platform_.setMouseCaptured(false);
            mouseSteer_ = false;
        }
    }
    for (auto& f : feed_) f.second -= dt;
    feed_.erase(std::remove_if(feed_.begin(), feed_.end(), [](auto& f) { return f.second <= 0; }), feed_.end());

    for (int k = 0; k < NET_MAX_PLAYERS; k++) {
        RemoteView& r = remote_[k];
        CarNetState st;
        r.valid = net_.active() && k != net_.localId() && net_.sample(k, now, st);
        if (!r.valid) continue;
        r.st = st;
        Vehicle& v = r.vis;
        if (r.car != st.car % CAR_COUNT) {  // their car: its wheel positions and size
            r.car = st.car % CAR_COUNT;
            applyCarDef(v.setup, r.car);
            v.init();
        }
        v.pos = {st.pos[0], st.pos[1], st.pos[2]};
        v.vel = {st.vel[0], st.vel[1], st.vel[2]};
        v.rot = netUnpackRot(st);
        v.steerAngle = st.steer;
        for (int i = 0; i < 4; i++) {
            WheelState& w = v.wheels[i];
            w.susLength = st.sus[i] / 500.0f;
            w.omega = st.omega[i] / 10.0f;
            w.spin += w.omega * dt;
            if (w.front) {
                bool inner = (st.steer > 0) != w.left;
                w.steer = st.steer * (inner ? 1.06f : 0.95f);
            }
            // Smoke from the other player's tyres.
            float slip = st.slip[i] / 4.0f;
            if (slip > 0) {
                Vec3 local = w.hardpoint - Vec3{0, w.susLength + v.setup.wheelRadius, 0};
                Vec3 contact = v.pos + rotate(v.rot, local);
                emitSmoke(k, i, contact, slip, (st.surface >> (i * 2)) & 3, w.front, v.vel, dt);
            }
        }
        // Collision between our car and theirs: three circles along each body.
        if (screen_ != SCREEN_GAME) continue;
        const float R = 0.95f, offs[3] = {-1.45f, 0.0f, 1.45f};
        for (float a : offs)
            for (float b : offs) {
                Vec3 pa = car_.pos + car_.forward() * a, pb = v.pos + v.forward() * b;
                if (std::fabs(pa.y - pb.y) > 1.6f) continue;
                Vec3 d{pa.x - pb.x, 0, pa.z - pb.z};
                float dist = length(d);
                if (dist >= 2 * R || dist < 1e-4f) continue;
                Vec3 n = d / dist;
                Vec3 point = pb + n * R + Vec3{0, 0.0f, 0};
                car_.externalContact(point, n, (2 * R - dist) * 0.5f, v.vel, 0.25f, 0.3f);
            }
    }
}

void Game::drawCar(const Vehicle& v, int car, int paintMat, bool lights, bool braking, bool cockpit) {
    const CarGfx& G = carGfx_[std::clamp(car, 0, CAR_COUNT - 1)];
    Mat4 B = v.bodyMatrix();
    DrawParams body;
    if (cockpit) body.skipMaterialId = cm_.glass;
    if (paintMat >= 0) { body.remapFrom = cm_.paint; body.remapTo = paintMat; }
    gfx_->drawMesh(G.body, B, body);
    DrawParams hl;
    hl.emissiveScale = lights ? 1.0f : 0.0f;
    gfx_->drawMesh(G.head, B, hl);
    DrawParams tl;
    tl.emissiveScale = clampf((braking ? 1.0f : 0.0f) + (lights ? 0.35f : 0.02f), 0, 1.3f);
    gfx_->drawMesh(G.tail, B, tl);
    for (int i = 0; i < 4; i++) gfx_->drawMesh(G.wheel, v.wheelMatrix(i));
    if (!cockpit) return;
    B = mul(translation({0, 0, kCars[std::clamp(car, 0, CAR_COUNT - 1)].interiorShift}), B);  // this car's cabin position
    DrawParams ip;
    ip.castShadow = false;
    gfx_->drawMesh(interiorMesh_, B, ip);
    Mat4 sw = mul(mul(rotationZ(-v.steerAngle * 14.0f), rotationX(carMeshes_.steeringTilt)), translation(carMeshes_.steeringPos));
    gfx_->drawMesh(steeringMesh_, mul(sw, B), ip);
    float tacho = clampf(v.rpm() / 9000.0f, 0, 1), speedo = clampf(v.speed() * 3.6f / 260.0f, 0, 1);
    Vec3 pos[2] = {carMeshes_.tachoPos, carMeshes_.speedoPos};
    float frac[2] = {tacho, speedo};
    for (int k = 0; k < 2; k++) {
        float a = 0.75f * PI - frac[k] * 1.5f * PI;
        Mat4 m = mul(mul(rotationZ(a), rotationX(carMeshes_.gaugeTilt)), translation(pos[k] + Vec3{0, 0, -0.006f}));
        gfx_->drawMesh(needleMesh_, mul(m, B), ip);
    }
}

bool Game::project(Vec3 p, float& sx, float& sy) const {
    Mat4 view = lookAtLH(camPos_, camPos_ + camFwd_, camUp_);
    Vec3 v = transformPoint(view, p);
    if (v.z < 0.3f) return false;
    float W = gfx_->uiWidth(), H = gfx_->uiHeight();
    float ty = std::tan(camFov_ * 0.5f), tx = ty * W / H;
    float nx = v.x / (v.z * tx), ny = v.y / (v.z * ty);
    if (std::fabs(nx) > 1.2f || std::fabs(ny) > 1.2f) return false;
    sx = (nx * 0.5f + 0.5f) * W;
    sy = (0.5f - ny * 0.5f) * H;
    return true;
}

void Game::drawOnlineHud() {
    float W = gfx_->uiWidth(), H = gfx_->uiHeight();
    char b[256];
    // Names above the other cars.
    for (int k = 0; k < NET_MAX_PLAYERS; k++) {
        const RemoteView& r = remote_[k];
        if (!r.valid) continue;
        float d = length(r.vis.pos - camPos_);
        if (d > 350) continue;
        float sx, sy;
        if (!project(r.vis.pos + Vec3{0, 1.35f, 0}, sx, sy)) continue;
        const std::string& nm = net_.players[k].name.empty() ? std::string("?") : net_.players[k].name;
        float sc = clampf(14.0f / std::max(d, 1.0f), 0.65f, 1.0f);
        float a = clampf(1.0f - (d - 200) / 150, 0.3f, 1.0f);
        float tw = gfx_->textWidth(nm.c_str(), sc);
        gfx_->drawRect(sx - tw * 0.5f - 6, sy - 26 * sc - 2, tw + 12, 26 * sc + 4, {0, 0, 0, 0.35f * a});
        text(sx - tw * 0.5f, sy - 26 * sc, nm, sc, {1, 1, 1, a}, false);
    }
    // Status line and events.
    if (net_.active()) {
        std::string st = net_.status();
        if (net_.mode() == NetSession::CLIENT && net_.connected()) st += "  пинг " + std::to_string(net_.pingMs()) + " мс";
        if (!net_.connected()) st += "  (Esc — отмена)";
        text(16, 132, "ОНЛАЙН: " + st, 0.75f, {0.6f, 1.0f, 0.7f, 1}, true);
    }
    float y = 156;
    for (auto& f : feed_) {
        text(16, y, f.first, 0.8f, {1, 1, 1, clampf(f.second, 0, 1)}, true);
        y += 22;
    }
    // Player list while Tab is held.
    if (net_.active() && platform_.input().down[KEY_TAB]) {
        float x = W * 0.5f - 260, yy = H * 0.2f;
        int rows = 1;
        for (int k = 0; k < NET_MAX_PLAYERS; k++) rows += net_.players[k].active ? 1 : 0;
        gfx_->drawRect(x - 16, yy - 16, 552, 60 + rows * 28.0f, {0, 0, 0, 0.6f});
        text(x, yy, "ИГРОК                     ОЧКИ     ПИНГ", 0.9f, {1.0f, 0.78f, 0.25f, 1}, false);
        yy += 34;
        auto row = [&](const std::string& n, int pts, int ping, bool me) {
            snprintf(b, sizeof(b), "%-22s %8d %6d мс", n.c_str(), pts, ping);
            text(x, yy, b, 0.9f, me ? Vec4{0.6f, 1, 0.7f, 1} : Vec4{1, 1, 1, 1}, false);
            yy += 28;
        };
        row(nick_ + " (вы)", (int)total_, net_.mode() == NetSession::HOST ? 0 : net_.pingMs(), true);
        for (int k = 0; k < NET_MAX_PLAYERS; k++)
            if (net_.players[k].active) row(net_.players[k].name, net_.players[k].points, net_.players[k].ping, false);
    }
}

void Game::drawMenu() {
    float W = gfx_->uiWidth(), H = gfx_->uiHeight();
    gfx_->drawRect(0, 0, W, H, {0, 0, 0, 0.35f});
    float x = 70, y = H * 0.14f;
    text(x, y, "DRIFT PROJECT", 2.6f, {1.0f, 0.78f, 0.25f, 1});
#ifdef _WIN32
    text(x + 4, y + 70, "движок DriftEngine · DX11", 0.9f, {1, 1, 1, 0.7f});
#else
    text(x + 4, y + 70, "движок DriftEngine · OpenGL ES 3", 0.9f, {1, 1, 1, 0.7f});
#endif
    y += 130;
    bool blink = std::fmod(caret_, 1.0f) < 0.55f;
    std::string items[MI_COUNT] = {
        "Ник: " + nick_ + (menuSel_ == MI_NICK && blink ? "_" : ""),
        std::string("Машина:  « ") + kCars[carId_].name + " »",
        std::string("Режим езды:  ") + (driveMode_ == MODE_DRIFT ? "« ДРИФТ »" : "« ОБЫЧНЫЙ »"),
        std::string("Погода:  « ") + kWeatherNames[weather_] + " »",
        std::string("Трасса:  « ") + trackName(trackKind_) + " »",
        "Одиночная игра",
        "Создать сервер  (порт " + std::to_string(port_) + ")",
        "Подключиться к:  " + (ipText_.empty() && menuSel_ != MI_JOIN ? std::string("<IP хоста>") : ipText_) + (menuSel_ == MI_JOIN && blink ? "_" : ""),
        "Выход"};
    float step = mobile_ ? 58.0f : 48.0f;
    if (mobile_) y -= 20;
    menuRects_.clear();
    for (int i = 0; i < MI_COUNT; i++) {
        bool sel = i == menuSel_;
        Rect r{x - 14, y - (mobile_ ? 10.0f : 6.0f), 660, mobile_ ? 50.0f : 40.0f};
        menuRects_.push_back(r);
        if (mobile_ && !sel) gfx_->drawRect(r.x, r.y, r.w, r.h, {1, 1, 1, 0.08f});
        if (sel) gfx_->drawRect(r.x, r.y, r.w, r.h, {1.0f, 0.78f, 0.25f, 0.22f});
        text(x, y, items[i], 1.15f, sel ? Vec4{1, 1, 1, 1} : Vec4{1, 1, 1, 0.65f});
        y += step;
    }
    y += 10;
    text(x, y, mobile_ ? "Нажмите на пункт меню. Ник и IP вводятся с экранной клавиатуры."
                       : "Стрелки: выбор   Enter: подтвердить   печатайте, чтобы ввести ник или IP", 0.8f, {1, 1, 1, 0.6f}, false);
    if (!menuStatus_.empty()) text(x, y + 30, menuStatus_, 0.85f, {1.0f, 0.45f, 0.35f, 1});

    // Online help on the right (or a compact line under the menu in small windows).
    std::string radmin, others;
    for (auto& ip : localIps_) {
        if (ip.rfind("26.", 0) == 0) radmin += (radmin.empty() ? "" : ", ") + ip;
        else others += (others.empty() ? "" : ", ") + ip;
    }
    if (mobile_) {
        float px = W - 560, py = H * 0.14f;
        if (px < 760) return;
        gfx_->drawRect(px - 20, py - 16, 540, 330, {0, 0, 0, 0.45f});
        text(px, py, "Игра по сети с телефона", 1.0f, {1.0f, 0.78f, 0.25f, 1}, false);
        py += 36;
        std::string all = radmin + (radmin.empty() || others.empty() ? "" : ", ") + others;
        text(px, py, "Ваш IP: " + (all.empty() ? std::string("нет сети") : all), 0.85f,
             all.empty() ? Vec4{1, 0.6f, 0.4f, 1} : Vec4{0.6f, 1, 0.7f, 1}, false);
        py += 32;
        const char* help[] = {
            "Radmin VPN для Android нет. Варианты:",
            "· одна Wi-Fi сеть (или точка доступа",
            "  с телефона) — вводите адрес 192.168.x.x;",
            "· ZeroTier или Tailscale на всех",
            "  устройствах (и на ПК) — их адреса.",
            "Хост: «Создать сервер», остальные —",
            "«Подключиться к» с IP хоста.",
            "Телефон и ПК играют вместе."};
        for (const char* l : help) { text(px, py, l, 0.75f, {1, 1, 1, 0.8f}, false); py += 25; }
        return;
    }
    if (W < 1320) {
        float cy = y + (menuStatus_.empty() ? 34 : 64);
        text(x, cy, "Ваш IP Radmin VPN: " + (radmin.empty() ? std::string("не найден") : radmin), 0.8f,
             radmin.empty() ? Vec4{1, 0.6f, 0.4f, 1} : Vec4{0.6f, 1, 0.7f, 1}, false);
        text(x, cy + 24, "Как играть по сети: файл «ПРОЧТИ МЕНЯ.txt»", 0.75f, {1, 1, 1, 0.6f}, false);
        return;
    }
    float px = W - 560, py = H * 0.14f;
    gfx_->drawRect(px - 20, py - 16, 540, 360, {0, 0, 0, 0.45f});
    text(px, py, "Игра по сети (Radmin VPN)", 1.0f, {1.0f, 0.78f, 0.25f, 1}, false);
    py += 36;
    text(px, py, "Ваш IP Radmin VPN: " + (radmin.empty() ? std::string("не найден") : radmin), 0.85f,
         radmin.empty() ? Vec4{1, 0.6f, 0.4f, 1} : Vec4{0.6f, 1, 0.7f, 1}, false);
    py += 24;
    if (!others.empty()) { text(px, py, "Другие адреса: " + others, 0.75f, {1, 1, 1, 0.6f}, false); py += 24; }
    const char* help[] = {
        "1. Все ставят Radmin VPN и входят в одну сеть",
        "   (Сеть → Присоединиться / Создать сеть).",
        "2. Хост выбирает «Создать сервер» и сообщает",
        "   друзьям свой IP Radmin (26.x.x.x).",
        "3. Остальные вводят этот IP в «Подключиться к»",
        "   и жмут Enter.",
        "Если Windows спросит про брандмауэр —",
        "разрешите доступ (отметьте и общественные сети).",
        "В игре: Tab — список игроков, Esc — меню."};
    py += 8;
    for (const char* l : help) { text(px, py, l, 0.75f, {1, 1, 1, 0.8f}, false); py += 23; }
}

void Game::drawPause() {
    float W = gfx_->uiWidth(), H = gfx_->uiHeight();
    gfx_->drawRect(0, 0, W, H, {0, 0, 0, 0.45f});
    std::vector<int> items = pauseItems();
    const int n = (int)items.size();
    float step = mobile_ ? 60.0f : 52.0f;
    float y = mobile_ ? std::max(110.0f, H * 0.5f - n * step * 0.5f + 20) : H * 0.38f;
    text(W * 0.5f - gfx_->textWidth("ПАУЗА", 1.8f) * 0.5f, y - 74, "ПАУЗА", 1.8f, {1.0f, 0.78f, 0.25f, 1});
    if (net_.active()) text(W * 0.5f - gfx_->textWidth("игра по сети продолжается", 0.8f) * 0.5f, y - 30, "игра по сети продолжается", 0.8f, {1, 1, 1, 0.6f}, false);
    pauseRects_.clear();
    float boxW = 0;
    for (int i = 0; i < n; i++) boxW = std::max(boxW, gfx_->textWidth(pauseLabel(items[i]).c_str(), 1.2f) + 48);
    if (mobile_) boxW = std::max(boxW, 560.0f);
    for (int i = 0; i < n; i++) {
        std::string label = pauseLabel(items[i]);
        float tw = gfx_->textWidth(label.c_str(), 1.2f);
        Rect r{W * 0.5f - boxW * 0.5f, y - 8, boxW, step - 8};
        pauseRects_.push_back(r);
        if (i == pauseSel_ && !mobile_) gfx_->drawRect(W * 0.5f - tw * 0.5f - 16, y - 6, tw + 32, 42, {1.0f, 0.78f, 0.25f, 0.22f});
        if (mobile_) gfx_->drawRect(r.x, r.y, r.w, r.h, i == 0 ? Vec4{1.0f, 0.78f, 0.25f, 0.30f} : Vec4{1, 1, 1, 0.10f});
        text(W * 0.5f - tw * 0.5f, y, label, 1.2f, (i == pauseSel_ || mobile_) ? Vec4{1, 1, 1, 1} : Vec4{1, 1, 1, 0.65f});
        y += step;
    }
}

// ====================================================================== phone

// Graphics level: model detail and texture size of the textured cars (all devices),
// and render resolution on phones.
void Game::applyQuality() {
    if (quality_ < 0) quality_ = mobile_ ? 1 : 2;
    if (mobile_) {
        const float scales[3] = {0.55f, 0.75f, 1.0f};
        gfx_->setRenderScale(opt_.renderScale > 0 ? opt_.renderScale : scales[quality_]);
    }
    for (int c = 0; c < CAR_COUNT; c++) {
        if (!kCars[c].texture) continue;
        if (!lodGfx_[c][quality_].glb) loadCarModel(c, quality_);
        carGfx_[c] = lodGfx_[c][quality_].glb ? lodGfx_[c][quality_] : carGfx_[0];
    }
    modelInfo_ = carGfx_[carId_].info;
}

// Builds this frame's touch layout, reads the fingers and turns taps into the
// same key presses the keyboard would give (vin_), so menus and game logic
// stay shared with the PC version. Pedals and steering are read in readControls.
void Game::updateTouch(float dt) {
    float W = gfx_->uiWidth(), H = gfx_->uiHeight();
    touch_.clear();
    tbLeft_ = tbRight_ = tbGas_ = tbBrake_ = tbHand_ = tbUp_ = tbDown_ = -1;
    tbPause_ = tbCam_ = tbLights_ = tbReset_ = tbCalib_ = -1;
    if (kbd_.open && screen_ == SCREEN_MENU) {
        kbd_.layout(touch_, W, H);
    } else if (screen_ == SCREEN_GAME) {
        tbGas_ = touch_.add(W - 170, H - 330, 150, 310, "ГАЗ");
        tbBrake_ = touch_.add(W - 340, H - 250, 150, 230, "ТОРМОЗ");
        tbHand_ = touch_.add(W - 340, H - 420, 150, 150, "РУЧНИК");
        if (!car_.automatic) {
            tbUp_ = touch_.add(W - 480, H - 250, 120, 108, "↑ ПЕР");
            tbDown_ = touch_.add(W - 480, H - 132, 120, 108, "↓ ПЕР");
        }
        if (steerMode_ == STEER_BUTTONS) {
            tbLeft_ = touch_.add(20, H - 250, 190, 230, "«");
            tbRight_ = touch_.add(225, H - 250, 190, 230, "»");
        } else {
            tbCalib_ = touch_.add(20, H - 190, 200, 70, "Руль = 0");
        }
        tbPause_ = touch_.add(W - 120, 14, 106, 62, "Пауза");
        tbCam_ = touch_.add(W - 236, 14, 106, 62, "Камера");
        tbLights_ = touch_.add(W - 352, 14, 106, 62, "Фары", headlights_);
        tbReset_ = touch_.add(W - 468, 14, 106, 62, "Сброс");
    }
    touch_.update(vin_, gfx_->uiScale());
    if (vin_.hasAccel) tilt_ = touch_.tiltSteer(vin_, dt);

    // The Android back button behaves like Esc.
    if (vin_.back) vin_.pressed[KEY_ESCAPE] = true;

    float tx = 0, ty = 0;
    bool tap = touch_.tapAt(tx, ty);
    if (screen_ == SCREEN_MENU) {
        if (kbd_.open) {
            std::string typed;
            bool bs = false, done = false;
            kbd_.read(touch_, typed, bs, done);
            vin_.text += typed;
            if (bs) vin_.pressed[KEY_BACKSPACE] = true;
            if (vin_.pressed[KEY_ESCAPE]) { vin_.pressed[KEY_ESCAPE] = false; kbd_.open = false; kbdField_ = nullptr; }
            if (done) { kbd_.open = false; kbdField_ = nullptr; vin_.pressed[KEY_ENTER] = true; }
            return;
        }
        if (!tap) return;
        for (int i = 0; i < (int)menuRects_.size(); i++) {
            if (!menuRects_[i].contains(tx, ty)) continue;
            menuSel_ = i;
            if (i == MI_NICK || i == MI_JOIN) {
                kbdField_ = i == MI_NICK ? &nick_ : &ipText_;
                kbd_.open = true;
                kbd_.shift = false;
                kbd_.cyrillic = i == MI_NICK && !nick_.empty() && (unsigned char)nick_[0] >= 0xC0;
            } else if (i == MI_CAR || i == MI_MODE || i == MI_WEATHER || i == MI_TRACK) {
                vin_.pressed[KEY_RIGHT] = true;
            } else {
                vin_.pressed[KEY_ENTER] = true;
                if (i == MI_SINGLE || i == MI_HOST) touch_.calibrateTilt(vin_);
            }
        }
        return;
    }
    if (screen_ == SCREEN_PAUSE) {
        if (!tap) return;
        for (int i = 0; i < (int)pauseRects_.size(); i++) {
            if (!pauseRects_[i].contains(tx, ty)) continue;
            pauseSel_ = i;
            vin_.pressed[KEY_ENTER] = true;
        }
        return;
    }
    // Game buttons -> the matching keys.
    if (tbPause_ >= 0 && touch_[tbPause_].tapped) vin_.pressed[KEY_ESCAPE] = true;
    if (tbCam_ >= 0 && touch_[tbCam_].tapped) vin_.pressed[KEY_C] = true;
    if (tbLights_ >= 0 && touch_[tbLights_].tapped) vin_.pressed[KEY_L] = true;
    if (tbReset_ >= 0 && touch_[tbReset_].tapped) vin_.pressed[KEY_R] = true;
    if (tbUp_ >= 0 && touch_[tbUp_].tapped) vin_.pressed[KEY_E] = true;
    if (tbDown_ >= 0 && touch_[tbDown_].tapped) vin_.pressed[KEY_Q] = true;
    if (tbCalib_ >= 0 && touch_[tbCalib_].tapped) {
        touch_.calibrateTilt(vin_);
        notice_ = "Руль откалиброван: так держать = прямо";
        noticeTimer_ = 2;
    }
}

void Game::drawTouch() {
    float W = gfx_->uiWidth(), H = gfx_->uiHeight();
    if (screen_ == SCREEN_MENU && kbd_.open) {
        bool ip = kbdField_ == &ipText_;
        kbd_.drawPanel(*gfx_, W, H, ip ? "IP адрес хоста (например 192.168.1.5)" : "Ваш ник",
                       kbdField_ ? *kbdField_ : std::string());
        touch_.draw(*gfx_, 1.4f);
        return;
    }
    if (screen_ != SCREEN_GAME) return;
    touch_.draw(*gfx_);
    if (steerMode_ == STEER_TILT) {
        // Tilt indicator: where the steering is right now.
        float x = 20, y = H - 100, w = 400;
        gfx_->drawRect(x, y, w, 22, {0, 0, 0, 0.35f});
        gfx_->drawRect(x + w * 0.5f - 1, y - 4, 2, 30, {1, 1, 1, 0.5f});
        float k = clampf(tilt_, -1, 1);
        gfx_->drawRect(x + w * 0.5f + std::min(0.0f, k) * w * 0.5f, y + 4, std::fabs(k) * w * 0.5f, 14, {1.0f, 0.78f, 0.25f, 0.85f});
        text(x, y + 28, "руль: наклон телефона", 0.75f, {1, 1, 1, 0.7f}, false);
    }
}

static int gameMain() {
    logOpen("drift_log.txt");
    Options o = parseArgs();
    if (platformIsMobile()) { o.msaa = std::min(o.msaa, 2); o.mobile = true; }
    std::unique_ptr<Game> game(new Game());
    if (!game->init(o)) return 1;
    game->run();
    logf("exit");
    netShutdown();
    return 0;
}

#if defined(_WIN32)
#include <windows.h>
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) { return gameMain(); }
#elif defined(__ANDROID__)
#include <android_native_app_glue.h>
#include <unistd.h>
void android_main(struct android_app* app) {
    platformSetAndroidApp(app);
    if (chdir(app->activity->internalDataPath) != 0) {}  // settings.ini, drift_log.txt live here
    gameMain();
    app->userData = nullptr;
    // "Выход" in the menu: close the activity and let Android tear it down.
    ANativeActivity_finish(app->activity);
    while (!app->destroyRequested) {
        int events = 0;
        android_poll_source* src = nullptr;
        if (ALooper_pollOnce(-1, nullptr, &events, (void**)&src) >= 0 && src) src->process(app, src);
    }
    exit(0);  // start fresh next time (no stale statics)
}
#else
int main() { return gameMain(); }
#endif
