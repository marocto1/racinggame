#pragma once
// Vehicle simulation: 6-DOF rigid body on four ray-cast suspensions, a
// combined-slip tyre model, engine with torque curve, clutch, gearbox and a
// limited-slip differential. Tuned for rear-wheel-drive drifting.
#include "../engine/core/math.h"
#include "../engine/physics/collision.h"

struct VehicleSetup {
    float mass = 1250.0f;
    Vec3 inertia{2000.0f, 2250.0f, 520.0f};  // pitch (X), yaw (Y), roll (Z)
    float cgHeight = 0.48f;                  // above the ground at rest
    float axleFront = 1.16f, axleRear = 1.315f;  // distance from the CoM
    float trackFront = 1.48f, trackRear = 1.47f;
    float wheelRadius = 0.31f, wheelWidth = 0.215f, wheelInertia = 1.1f;

    float restLength = 0.28f;
    float springFront = 60000.0f, springRear = 52000.0f;
    float bumpFront = 3200.0f, bumpRear = 2800.0f;
    float reboundFront = 4800.0f, reboundRear = 4200.0f;
    float arbFront = 30000.0f, arbRear = 16000.0f;

    float tyreMu = 1.15f;
    float peakSlipRatio = 0.10f;
    float peakSlipAngle = 8.0f * PI / 180.0f;
    float tyreShape = 1.35f;     // Pacejka C: lower = less grip loss when sliding
    float loadSensitivity = 0.08f;
    float frontGrip = 1.0f, rearGrip = 1.0f;  // per-axle grip balance
    float weatherGrip = 1.0f;                 // wet / snowy roads
    float steerAssist = 0.9f;                 // how strongly free front wheels follow the travel direction

    float maxSteer = 42.0f * PI / 180.0f;
    float brakeFront = 1800.0f, brakeRear = 1100.0f, handbrake = 3200.0f;  // Nm per wheel

    // Engine torque curve: rpm -> Nm.
    static const int CURVE_POINTS = 9;
    float curveRpm[CURVE_POINTS] = {0, 1000, 2000, 3000, 4000, 5000, 6000, 7000, 8000};
    float curveNm[CURVE_POINTS] = {120, 190, 250, 310, 360, 390, 375, 335, 270};
    float idleRpm = 900, redline = 7600, limiter = 7900;
    float engineInertia = 0.22f;
    float clutchCapacity = 700.0f;  // Nm
    float gears[8] = {-3.38f, 0.0f, 3.32f, 1.90f, 1.31f, 1.00f, 0.80f, 0.0f};  // R, N, 1..5
    int topGear = 5;
    float finalDrive = 4.1f;
    float drivetrainEff = 0.9f;
    float shiftTime = 0.14f;

    float lsdPreload = 150.0f, lsdPowerRamp = 0.8f, lsdCoastRamp = 0.5f;

    float dragCoef = 0.36f, frontalArea = 1.9f, liftCoef = -0.25f;  // negative lift = downforce

    // Driver feel (v0.7). How fast the front wheels follow the keyboard/pad (1/s), how fast they
    // come back to centre, and how quickly the steering range shrinks with speed (m/s).
    float steerRate = 9.0f, steerReturn = 6.0f, steerSpeedFalloff = 22.0f;
    float absSteerRate = 30.0f;    // mouse / tilt steering smoothing (1/s)
    float pedalRise = 0.0f;        // throttle/brake ramp (1/s); 0 = instant
    float yawDamping = 0.0f;       // stability aid: Nm per rad/s of yaw, scaled up with speed
};

// Ready-made setups for the two driving modes (used by the game and the tests).
void setupGrip(VehicleSetup& s);   // calm road car: planted, progressive, forgiving
void setupDrift(VehicleSetup& s);  // loose rear, big steering lock

struct VehicleControls {
    float throttle = 0, brake = 0, handbrake = 0;
    float steer = 0;            // -1..1 (left..right)
    bool absoluteSteer = false; // true: steer is the wheel position (mouse); false: keyboard with self-aligning assist
    bool shiftUp = false, shiftDown = false;
    int requestGear = 99;       // 99 = no request; -1 = reverse, 0 = neutral, 1.. = gear
    bool clutchOnHandbrake = true;
    bool tractionControl = false;  // driver assists (toggle in game)
    bool abs = true;
};

struct WheelState {
    Vec3 hardpoint;         // body space
    bool front = false, left = false, driven = false;
    float compression = 0, prevCompression = 0;
    float susLength = 0;
    float omega = 0, spin = 0, steer = 0;
    bool contact = false;
    Vec3 contactPos, contactNormal{0, 1, 0};
    int surface = 0;
    float load = 0, slipRatio = 0, slipAngle = 0, fx = 0, fy = 0, slipSpeed = 0;
    float driveTorque = 0, inertia = 1;
};

class Vehicle {
public:
    VehicleSetup setup;
    Vec3 pos, vel, angVel;
    Quat rot;
    WheelState wheels[4];  // FL, FR, RL, RR

    int gear = 1;           // -1 = R, 0 = N, 1..topGear
    bool automatic = true;
    float engineOmega = 0;  // rad/s
    bool clutchLocked = false;
    float clutchEngage = 0;
    float shiftTimer = 0;
    float steerAngle = 0;
    float throttleApplied = 0, brakeApplied = 0;
    bool limiterCut = false;
    float tcFactor = 1;     // throttle multiplier from traction control
    float absFactor[4] = {1, 1, 1, 1};
    float wallImpact = 0;   // strongest wall hit this step (m/s)
    Vec3 wallHitPos;

    void init();
    void reset(Vec3 groundPos, float heading);
    void step(const VehicleControls& c, const CollisionWorld& world, float dt);
    void shift(int newGear);

    Vec3 right() const { return rotate(rot, {1, 0, 0}); }
    Vec3 up() const { return rotate(rot, {0, 1, 0}); }
    Vec3 forward() const { return rotate(rot, {0, 0, 1}); }
    float rpm() const { return engineOmega * 60.0f / TAU; }
    float speed() const { return length(vel); }
    float forwardSpeed() const { return dot(vel, forward()); }
    float driftAngle() const;  // radians between heading and travel direction
    Mat4 bodyMatrix() const { return fromQuat(rot, pos); }
    Mat4 wheelMatrix(int i) const;
    float engineTorque(float rpm) const;
    // Contact with something this car cannot move (another player's car):
    // pushes out by `depth` along `normal` and applies a bounce + friction impulse.
    void externalContact(Vec3 point, Vec3 normal, float depth, Vec3 otherVel, float restitution, float friction);

private:
    void tyreForce(const WheelState& w, float omega, float vx, float vy, float mu, float& fx, float& fy) const;
    void bodyContacts(const CollisionWorld& world);
    void applyImpulse(Vec3 point, Vec3 impulse);
    Vec3 invInertiaWorld(Vec3 v) const;
    bool wasHandbrakeClutch_ = false;
    float throttleIn_ = 0, brakeIn_ = 0;  // smoothed pedals
};
