#include "vehicle.h"

#include <algorithm>

namespace {
const float G = 9.81f;
const float AIR = 1.225f;
}

void setupGrip(VehicleSetup& s) {
    // Calm, planted road setup: progressive tyres that keep most of their grip past the peak,
    // a slight understeer balance, firmer dampers so the body settles quickly, smooth pedals
    // and steering, a touch more downforce and a gentle yaw stability aid at speed.
    s.tyreMu = 1.30f; s.tyreShape = 1.75f;
    s.peakSlipAngle = 9.0f * PI / 180.0f;
    s.frontGrip = 1.0f; s.rearGrip = 1.25f;
    s.lsdPreload = 40; s.lsdPowerRamp = 0.25f; s.lsdCoastRamp = 0.15f;
    s.maxSteer = 32.0f * PI / 180.0f;
    s.steerAssist = 0.6f;
    s.arbFront = 34000; s.arbRear = 13000;
    s.bumpFront = 3900; s.bumpRear = 3400; s.reboundFront = 5900; s.reboundRear = 5200;
    s.liftCoef = -0.40f;
    s.steerRate = 5.5f; s.steerReturn = 4.5f; s.steerSpeedFalloff = 7.0f;
    s.absSteerRate = 14.0f;
    s.pedalRise = 5.0f;
    s.yawDamping = 4000.0f;
}

void setupDrift(VehicleSetup& s) {
    s.tyreMu = 1.15f; s.tyreShape = 1.35f;
    s.peakSlipAngle = 8.0f * PI / 180.0f;
    s.frontGrip = 1.0f; s.rearGrip = 0.95f;
    s.lsdPreload = 150; s.lsdPowerRamp = 0.8f; s.lsdCoastRamp = 0.5f;
    s.maxSteer = 52.0f * PI / 180.0f;
    s.steerAssist = 0.9f;
    s.arbFront = 30000; s.arbRear = 16000;
    s.bumpFront = 3400; s.bumpRear = 3000; s.reboundFront = 5100; s.reboundRear = 4500;
    s.liftCoef = -0.25f;
    s.steerRate = 8.0f; s.steerReturn = 6.0f; s.steerSpeedFalloff = 22.0f;
    s.absSteerRate = 24.0f;
    s.pedalRise = 8.0f;
    s.yawDamping = 400.0f;
}

void Vehicle::init() {
    const VehicleSetup& s = setup;
    float frontShare = s.axleRear / (s.axleFront + s.axleRear);
    for (int i = 0; i < 4; i++) {
        WheelState& w = wheels[i];
        w = WheelState{};
        w.front = i < 2;
        w.left = (i % 2) == 0;
        w.driven = !w.front;
        float x = (w.front ? s.trackFront : s.trackRear) * 0.5f * (w.left ? -1.0f : 1.0f);
        float z = w.front ? s.axleFront : -s.axleRear;
        float k = w.front ? s.springFront : s.springRear;
        float staticLoad = s.mass * G * (w.front ? frontShare : 1.0f - frontShare) * 0.5f;
        float wheelCenterY = -s.cgHeight + s.wheelRadius;
        w.hardpoint = {x, wheelCenterY + s.restLength - staticLoad / k, z};
        w.susLength = s.restLength;
        w.inertia = s.wheelInertia;
    }
}

void Vehicle::reset(Vec3 groundPos, float heading) {
    init();
    rot = quatAxisAngle({0, 1, 0}, heading);
    pos = groundPos + Vec3{0, setup.cgHeight + 0.05f, 0};
    vel = angVel = Vec3{};
    gear = 1;
    throttleIn_ = brakeIn_ = 0;
    engineOmega = setup.idleRpm * TAU / 60.0f;
    clutchLocked = false;
    shiftTimer = 0;
    steerAngle = 0;
    for (WheelState& w : wheels) {
        float k = w.front ? setup.springFront : setup.springRear;
        float frontShare = setup.axleRear / (setup.axleFront + setup.axleRear);
        float staticLoad = setup.mass * G * (w.front ? frontShare : 1.0f - frontShare) * 0.5f;
        w.compression = w.prevCompression = staticLoad / k;
    }
}

float Vehicle::engineTorque(float r) const {
    const VehicleSetup& s = setup;
    if (r <= s.curveRpm[0]) return s.curveNm[0];
    for (int i = 1; i < VehicleSetup::CURVE_POINTS; i++)
        if (r < s.curveRpm[i]) {
            float t = (r - s.curveRpm[i - 1]) / (s.curveRpm[i] - s.curveRpm[i - 1]);
            return lerpf(s.curveNm[i - 1], s.curveNm[i], t);
        }
    return s.curveNm[VehicleSetup::CURVE_POINTS - 1];
}

float Vehicle::driftAngle() const {
    Vec3 f = forward(), r = right();
    float vx = dot(vel, f), vy = dot(vel, r);
    if (vx * vx + vy * vy < 4.0f) return 0;
    return std::atan2(vy, std::fabs(vx));
}

Mat4 Vehicle::wheelMatrix(int i) const {
    const WheelState& w = wheels[i];
    Vec3 local = w.hardpoint - Vec3{0, w.susLength, 0};
    // Spin about X, steer about Y, then the body transform. Left wheels are
    // turned 180 degrees so the rim faces outward.
    float spin = w.left ? -w.spin : w.spin;
    Mat4 m = rotationX(spin);
    if (w.left) m = mul(m, rotationY(PI));
    m = mul(m, rotationY(w.steer));
    m = mul(m, translation(local));
    return mul(m, bodyMatrix());
}

Vec3 Vehicle::invInertiaWorld(Vec3 v) const {
    Vec3 l = rotateInv(rot, v);
    l = {l.x / setup.inertia.x, l.y / setup.inertia.y, l.z / setup.inertia.z};
    return rotate(rot, l);
}

void Vehicle::applyImpulse(Vec3 point, Vec3 j) {
    vel += j / setup.mass;
    angVel += invInertiaWorld(cross(point - pos, j));
}

void Vehicle::shift(int g) {
    g = std::max(-1, std::min(setup.topGear, g));
    if (g == gear) return;
    gear = g;
    shiftTimer = setup.shiftTime;
    clutchLocked = false;
}

// Combined-slip tyre: slip ratio and slip angle are normalised by their peak
// values, combined into one slip magnitude and fed through a Pacejka-style
// curve. The force is then split back along the slip direction.
void Vehicle::tyreForce(const WheelState& w, float omega, float vx, float vy, float mu, float& fx, float& fy) const {
    const VehicleSetup& s = setup;
    float denom = std::max(std::fabs(vx), 1.0f);
    float kappa = (omega * s.wheelRadius - vx) / denom;
    float tanA = vy / denom;
    float sx = kappa / s.peakSlipRatio;
    float sy = tanA / std::tan(s.peakSlipAngle);
    float rho = std::sqrt(sx * sx + sy * sy);
    if (rho < 1e-6f || w.load <= 0) { fx = fy = 0; return; }
    float C = s.tyreShape;
    float B = std::tan(PI / (2.0f * C));
    float f = mu * w.load * std::sin(C * std::atan(B * rho));
    fx = f * sx / rho;
    fy = -f * sy / rho;
}

void Vehicle::step(const VehicleControls& c, const CollisionWorld& world, float dt) {
    VehicleSetup& s = setup;
    Vec3 R = right(), U = up(), F = forward();
    Vec3 force{0, -G * s.mass, 0};
    Vec3 torque{0, 0, 0};
    wallImpact = 0;

    // ---------------------------------------------------------------- steering
    float vlong = dot(vel, F);
    float target;
    if (c.absoluteSteer) {
        target = clampf(c.steer, -1, 1) * s.maxSteer;
        steerAngle += (target - steerAngle) * expApproach(s.absSteerRate, dt);
    } else {
        // Self-aligning: with no input the front wheels follow the direction of
        // travel, which makes drifts holdable on a keyboard or gamepad.
        Vec3 vFront = vel + cross(angVel, F * s.axleFront);
        float vxF = dot(vFront, F), vyF = dot(vFront, R);
        float neutral = vxF > 2.0f ? clampf(std::atan2(vyF, vxF), -s.maxSteer, s.maxSteer) : 0.0f;
        float speedScale = 1.0f / (1.0f + std::max(0.0f, vlong - 12.0f) / s.steerSpeedFalloff);
        target = clampf(neutral * s.steerAssist + c.steer * s.maxSteer * speedScale, -s.maxSteer, s.maxSteer);
        float rate = std::fabs(c.steer) > 0.01f ? s.steerRate : s.steerReturn;
        steerAngle += (target - steerAngle) * expApproach(rate, dt);
    }

    // ---------------------------------------------------------------- suspension
    for (int i = 0; i < 4; i++) {
        WheelState& w = wheels[i];
        Vec3 hp = pos + rotate(rot, w.hardpoint);
        RayHit hit;
        float maxLen = s.restLength + s.wheelRadius;
        w.prevCompression = w.compression;
        if (world.raycast(hp, -U, maxLen, hit)) {
            w.contact = true;
            w.contactPos = hit.pos;
            w.contactNormal = hit.normal;
            w.surface = hit.surface;
            w.susLength = std::max(hit.t - s.wheelRadius, 0.0f);
            w.compression = s.restLength - w.susLength;
        } else {
            w.contact = false;
            w.susLength = std::min(w.susLength + 2.0f * dt, s.restLength);
            w.compression = 0;
        }
    }
    float load[4];
    for (int i = 0; i < 4; i++) {
        WheelState& w = wheels[i];
        if (!w.contact) { load[i] = 0; continue; }
        float k = w.front ? s.springFront : s.springRear;
        float compVel = (w.compression - w.prevCompression) / dt;
        float damp = compVel > 0 ? (w.front ? s.bumpFront : s.bumpRear) : (w.front ? s.reboundFront : s.reboundRear);
        float f = k * w.compression + damp * compVel;
        float stop = s.restLength * 0.9f;
        if (w.compression > stop) f += 400000.0f * (w.compression - stop);
        load[i] = f;
    }
    for (int axle = 0; axle < 2; axle++) {
        WheelState& l = wheels[axle * 2];
        WheelState& r = wheels[axle * 2 + 1];
        if (!l.contact || !r.contact) continue;
        float arb = (axle == 0 ? s.arbFront : s.arbRear) * (l.compression - r.compression);
        load[axle * 2] += arb;
        load[axle * 2 + 1] -= arb;
    }

    // ---------------------------------------------------------------- engine & clutch
    shiftTimer = std::max(0.0f, shiftTimer - dt);
    // Pedals: a short ramp instead of an on/off switch (keyboards), so the car does not lurch.
    {
        float tIn = clampf(c.throttle, 0, 1), bIn = clampf(c.brake, 0, 1);
        if (s.pedalRise > 0) {
            throttleIn_ += clampf(tIn - throttleIn_, -2.0f * s.pedalRise * dt, s.pedalRise * dt);
            brakeIn_ += clampf(bIn - brakeIn_, -3.0f * s.pedalRise * dt, 1.5f * s.pedalRise * dt);
        } else {
            throttleIn_ = tIn;
            brakeIn_ = bIn;
        }
    }
    const float brakeIn = brakeIn_;
    float throttle = throttleIn_;
    float rpmNow = rpm();
    if (rpmNow > s.limiter) limiterCut = true;
    if (rpmNow < s.limiter - 250) limiterCut = false;
    if (limiterCut || shiftTimer > 0) throttle = 0;
    // Traction control: cut throttle while the driven wheels spin.
    {
        float slip = std::max(wheels[2].slipRatio, wheels[3].slipRatio);
        float target = 1.0f;
        if (c.tractionControl && length(vel) > 0.5f && slip > 0.07f) target = clampf(1.0f - (slip - 0.07f) * 8.0f, 0.05f, 1.0f);
        // Stability control (part of the assist): back off when the car starts to slide.
        float slide = std::fabs(driftAngle());
        if (c.tractionControl && length(vel) > 5.0f && slide > 0.07f) target = std::min(target, clampf(1.0f - (slide - 0.07f) * 8.0f, 0.1f, 1.0f));
        tcFactor += (target - tcFactor) * expApproach(target < tcFactor ? 60.0f : 8.0f, dt);
        throttle *= tcFactor;
    }
    throttleApplied = throttle;
    float engineT = engineTorque(rpmNow) * throttle - (15.0f + 0.0065f * rpmNow) * (1.0f - throttle);
    if (rpmNow < s.idleRpm) engineT += (s.idleRpm - rpmNow) * 0.25f;  // idle controller

    float ratio = s.gears[gear + 1] * s.finalDrive;
    bool clutchOpen = gear == 0 || shiftTimer > 0 || (c.clutchOnHandbrake && c.handbrake > 0.5f);
    float wheelDriveOmega = (wheels[2].omega + wheels[3].omega) * 0.5f;
    float coupledOmega = wheelDriveOmega * ratio;
    float driveTotal = 0;   // torque at the differential input, already multiplied by ratio
    float extraInertia = 0; // engine inertia reflected onto each driven wheel
    bool handbrakeClutch = c.clutchOnHandbrake && c.handbrake > 0.5f;
    bool clutchKick = false;
    if (clutchOpen) {
        clutchLocked = false;
        clutchEngage = 0;
        engineOmega += engineT / s.engineInertia * dt;
    } else {
        float rpmCoupled = coupledOmega * 60.0f / TAU;
        if (clutchLocked && rpmCoupled < s.idleRpm * 1.05f) clutchLocked = false;  // anti-stall
        if (!clutchLocked && rpmCoupled > s.idleRpm + 350.0f) {
            clutchLocked = true;
            clutchKick = wasHandbrakeClutch_;
        }
        if (clutchLocked) {
            clutchEngage = 1;
            driveTotal = engineT * ratio * s.drivetrainEff;
            extraInertia = s.engineInertia * ratio * ratio * 0.5f;
        } else {
            // Launch: the slipping clutch holds the engine near a launch rpm
            // and passes its torque to the wheels (plus a little idle creep).
            clutchEngage = 0.5f;
            float targetOmega = (s.idleRpm + throttle * 2600.0f) * TAU / 60.0f;
            engineOmega += (targetOmega - engineOmega) * expApproach(8.0f, dt);
            float tc = (engineTorque(rpm()) * throttle + (throttle > 0.02f ? 25.0f : 0.0f)) * (engineOmega >= coupledOmega ? 1.0f : -1.0f);
            driveTotal = tc * ratio * s.drivetrainEff;
        }
    }
    // Clutch kick: releasing the handbrake dumps the free-revving engine's
    // momentum into the rear wheels.
    if (clutchKick && std::fabs(ratio) > 0.01f) {
        float iw = 2.0f * s.wheelInertia / (ratio * ratio);
        float common = (s.engineInertia * engineOmega + iw * coupledOmega) / (s.engineInertia + iw);
        float wheelOmega = common / ratio;
        wheels[2].omega = wheels[3].omega = wheelOmega;
        engineOmega = common;
    }
    wasHandbrakeClutch_ = handbrakeClutch;

    // ---------------------------------------------------------------- tyres & wheels
    float speedNow = length(vel);
    for (int i = 0; i < 4; i++) {
        WheelState& w = wheels[i];
        // Steering with a little Ackermann.
        if (w.front) {
            bool inner = (steerAngle > 0) != w.left;
            w.steer = steerAngle * (inner ? 1.06f : 0.95f);
        } else {
            w.steer = 0;
        }
        w.driveTorque = w.driven ? driveTotal * 0.5f : 0;
        w.inertia = s.wheelInertia + (w.driven ? extraInertia : 0);
        // ABS: back off the brake on a wheel that starts to lock.
        float absTarget = 1.0f;
        if (c.abs && brakeIn > 0.05f && w.contact && length(vel) > 2.0f && w.slipRatio < -0.12f)
            absTarget = clampf(1.0f + (w.slipRatio + 0.12f) * 6.0f, 0.2f, 1.0f);
        absFactor[i] += (absTarget - absFactor[i]) * expApproach(absTarget < absFactor[i] ? 80.0f : 15.0f, dt);
        float brakeT = brakeIn * (w.front ? s.brakeFront : s.brakeRear) * absFactor[i];
        // Stability control: brake the outer front wheel against an oversteer slide.
        if (c.tractionControl && w.front && speedNow > 5.0f) {
            float da = driftAngle();
            bool outer = da < 0 ? w.left : !w.left;
            if (outer && std::fabs(da) > 0.05f) brakeT += clampf((std::fabs(da) - 0.05f) * 6000.0f, 0, 1400.0f);
        }
        if (!w.front) brakeT += clampf(c.handbrake, 0, 1) * s.handbrake;

        if (!w.contact || load[i] <= 0) {
            w.load = 0;
            w.fx = w.fy = 0;
            w.slipRatio = w.slipAngle = w.slipSpeed = 0;
            w.omega += w.driveTorque / w.inertia * dt;
            float dec = (brakeT + 5.0f) / w.inertia * dt;
            w.omega = std::fabs(w.omega) <= dec ? 0 : w.omega - signf(w.omega) * dec;
            w.spin += w.omega * dt;
            continue;
        }
        w.load = std::min(load[i], s.mass * G * 2.0f);
        const SurfaceInfo& surf = surfaceInfo(w.surface);
        float nominal = s.mass * G * 0.25f;
        float mu = s.tyreMu * surf.grip * (1.0f - s.loadSensitivity * (w.load / nominal - 1.0f)) * (w.front ? s.frontGrip : s.rearGrip) * s.weatherGrip;

        Vec3 n = w.contactNormal;
        Vec3 fw = F * std::cos(w.steer) + R * std::sin(w.steer);
        Vec3 fdir = normalize(fw - n * dot(fw, n));
        Vec3 rdir = normalize(cross(n, fdir));
        Vec3 r = w.contactPos - pos;
        Vec3 vc = vel + cross(angVel, r);
        float vx = dot(vc, fdir), vy = dot(vc, rdir);

        // Semi-implicit wheel spin update, linearised around the current slip,
        // so stiff tyres stay stable at any frame rate.
        float fx0, fy0, fx1, fy1;
        tyreForce(w, w.omega, vx, vy, mu, fx0, fy0);
        float d = std::max(0.05f, std::fabs(w.omega) * 0.002f);
        tyreForce(w, w.omega + d, vx, vy, mu, fx1, fy1);
        float k = std::max(0.0f, (fx1 - fx0) / d);
        float rr = surf.rolling * w.load * s.wheelRadius * (std::fabs(w.omega) > 0.5f ? signf(w.omega) : w.omega * 2.0f);
        float Rw = s.wheelRadius;
        float om = (w.omega + dt / w.inertia * (w.driveTorque - Rw * (fx0 - k * w.omega) - rr)) / (1.0f + dt * Rw * k / w.inertia);
        float dec = brakeT / w.inertia * dt;
        if (dec > 0) om = std::fabs(om) <= dec ? 0 : om - signf(om) * dec;
        w.omega = om;
        tyreForce(w, w.omega, vx, vy, mu, w.fx, w.fy);

        float denom = std::max(std::fabs(vx), 1.0f);
        w.slipRatio = (w.omega * Rw - vx) / denom;
        w.slipAngle = std::atan2(vy, std::max(std::fabs(vx), 0.5f));
        w.slipSpeed = std::sqrt((w.omega * Rw - vx) * (w.omega * Rw - vx) + vy * vy);

        // Hold the car still when it is practically stopped on the brakes.
        if (speedNow < 0.4f && brakeT > 200.0f) {
            w.fx = clampf(-vx * w.load * 2.0f, -mu * w.load, mu * w.load);
            w.fy = clampf(-vy * w.load * 2.0f, -mu * w.load, mu * w.load);
        }

        Vec3 tyre = fdir * w.fx + rdir * w.fy;
        Vec3 sus = U * w.load;
        Vec3 total = tyre + sus;
        force += total;
        torque += cross(r, total);
        w.spin += w.omega * dt;
        if (w.spin > TAU * 100) w.spin -= TAU * 100;
        if (w.spin < -TAU * 100) w.spin += TAU * 100;
    }

    // Limited-slip differential: pull the driven wheels toward the same speed,
    // limited by the locking torque available this step.
    {
        WheelState& l = wheels[2];
        WheelState& r = wheels[3];
        float lockT = s.lsdPreload + std::fabs(driveTotal) * (driveTotal >= 0 ? s.lsdPowerRamp : s.lsdCoastRamp);
        float half = (l.omega - r.omega) * 0.5f;
        float maxCorr = lockT * dt / std::max(l.inertia, 0.1f);
        float corr = clampf(half, -maxCorr, maxCorr);
        l.omega -= corr;
        r.omega += corr;
    }
    if (!clutchOpen && clutchLocked) engineOmega = (wheels[2].omega + wheels[3].omega) * 0.5f * ratio;
    engineOmega = clampf(engineOmega, 0.0f, 9200.0f * TAU / 60.0f);

    // ---------------------------------------------------------------- aero
    float v2 = dot(vel, vel);
    force -= vel * (0.5f * AIR * s.dragCoef * s.frontalArea * std::sqrt(v2));
    force += U * (0.5f * AIR * (-s.liftCoef) * s.frontalArea * v2);

    // Yaw stability aid: damps the yaw rate that the tyres are not asking for (the part beyond
    // what the car's travel and steering would give), stronger with speed. Keeps the car calm
    // over bumps and when lifting mid-corner without stopping it from turning.
    if (s.yawDamping > 0 && speedNow > 3.0f) {
        float yaw = dot(angVel, U);
        float wheelbase = s.axleFront + s.axleRear;
        float natural = vlong * std::tan(steerAngle) / wheelbase;  // kinematic yaw rate for this lock
        float gripYaw = 0.9f * s.tyreMu * s.weatherGrip * G / speedNow;  // the most the tyres can hold
        natural = clampf(natural, -gripYaw, gripYaw);
        float excess = yaw - natural;
        float k = s.yawDamping * clampf((speedNow - 3.0f) / 25.0f, 0.0f, 1.0f);
        torque -= U * (excess * k);
    }

    // ---------------------------------------------------------------- integrate
    vel += force / s.mass * dt;
    angVel += invInertiaWorld(torque) * dt;
    angVel *= (1.0f - 0.05f * dt);
    pos += vel * dt;
    rot = integrate(rot, angVel, dt);

    bodyContacts(world);

    // ---------------------------------------------------------------- automatic gearbox
    if (automatic && shiftTimer <= 0) {
        float r2 = rpm();
        bool sliding = std::fabs(driftAngle()) > 0.35f;
        if (gear >= 1 && gear < s.topGear && r2 > s.redline - 150 && clutchLocked) shift(gear + 1);
        else if (gear > 1 && clutchLocked && !sliding) {
            float down = r2 * s.gears[gear] / s.gears[gear + 1];  // rpm after a downshift
            if (r2 < 3000 && down < s.redline - 1200) shift(gear - 1);
        }
    }
    if (c.requestGear != 99) shift(c.requestGear);
    if (c.shiftUp) shift(gear + 1);
    if (c.shiftDown) shift(gear - 1);
    brakeApplied = brakeIn;

    if (!isFinite(pos) || !isFinite(vel) || !isFinite(angVel)) {  // never leave the sim broken
        vel = angVel = Vec3{};
        pos = isFinite(pos) ? pos : Vec3{0, 5, 0};
        rot = Quat{};
    }
}

// Walls and ground contacts for the body itself (not the tyres).
void Vehicle::bodyContacts(const CollisionWorld& world) {
    const VehicleSetup& s = setup;
    const float e = 0.15f, friction = 0.35f;
    // Spheres along the sides at bumper height.
    const float probeR = 0.36f;
    const Vec3 probes[10] = {{-0.55f, -0.08f, 1.85f}, {0.55f, -0.08f, 1.85f}, {-0.55f, -0.08f, 0.62f}, {0.55f, -0.08f, 0.62f},
                             {-0.55f, -0.08f, -0.62f}, {0.55f, -0.08f, -0.62f}, {-0.55f, -0.08f, -1.9f}, {0.55f, -0.08f, -1.9f},
                             {0.0f, -0.08f, 1.98f}, {0.0f, -0.08f, -2.02f}};
    for (const Vec3& lp : probes) {
        Vec3 c = pos + rotate(rot, lp);
        WallContact wc[4];
        int n = world.sphereVsWalls(c, probeR, wc, 4);
        for (int k = 0; k < n; k++) {
            Vec3 nrm = wc[k].normal;
            pos += nrm * (wc[k].depth * 0.9f);
            Vec3 cp = c - nrm * probeR;
            Vec3 r = cp - pos;
            Vec3 vr = vel + cross(angVel, r);
            float vn = dot(vr, nrm);
            if (vn >= 0) continue;
            Vec3 rn = cross(r, nrm);
            float denom = 1.0f / s.mass + dot(nrm, cross(invInertiaWorld(rn), r));
            float j = -(1.0f + e) * vn / denom;
            Vec3 vt = vr - nrm * vn;
            float vtl = length(vt);
            Vec3 jt{0, 0, 0};
            if (vtl > 1e-4f) {
                Vec3 t = vt / vtl;
                Vec3 rt = cross(r, t);
                float dt2 = 1.0f / s.mass + dot(t, cross(invInertiaWorld(rt), r));
                jt = t * -std::min(friction * j, vtl / dt2);
            }
            applyImpulse(cp, nrm * j + jt);
            if (-vn > wallImpact) { wallImpact = -vn; wallHitPos = cp; }
        }
    }
    // Body corners against the ground (roll-overs, big landings).
    const Vec3 corners[8] = {{-0.82f, -0.25f, 2.1f}, {0.82f, -0.25f, 2.1f}, {-0.82f, -0.25f, -2.1f}, {0.82f, -0.25f, -2.1f},
                             {-0.6f, 0.82f, 0.4f},   {0.6f, 0.82f, 0.4f},   {-0.6f, 0.82f, -1.0f},  {0.6f, 0.82f, -1.0f}};
    for (const Vec3& lp : corners) {
        Vec3 c = pos + rotate(rot, lp);
        RayHit hit;
        if (!world.raycast(c + Vec3{0, 2.0f, 0}, {0, -1, 0}, 2.0f, hit)) continue;
        float depth = hit.pos.y - c.y;
        if (depth <= 0) continue;
        pos.y += depth * 0.8f;
        Vec3 r = c - pos;
        Vec3 vr = vel + cross(angVel, r);
        float vn = vr.y;
        if (vn >= 0) continue;
        Vec3 nrm{0, 1, 0};
        float denom = 1.0f / s.mass + dot(nrm, cross(invInertiaWorld(cross(r, nrm)), r));
        float j = -(1.0f + 0.1f) * vn / denom;
        Vec3 vt = vr - nrm * vn;
        Vec3 jt = length(vt) > 1e-3f ? normalize(vt) * -std::min(0.5f * j, length(vt) * s.mass * 0.25f) : Vec3{};
        applyImpulse(c, nrm * j + jt);
    }
}

void Vehicle::externalContact(Vec3 point, Vec3 nrm, float depth, Vec3 otherVel, float e, float friction) {
    pos += nrm * depth;
    Vec3 r = point - pos;
    Vec3 vr = vel + cross(angVel, r) - otherVel;
    float vn = dot(vr, nrm);
    if (vn >= 0) return;
    float denom = 1.0f / setup.mass + dot(nrm, cross(invInertiaWorld(cross(r, nrm)), r));
    float j = -(1.0f + e) * vn / denom;
    Vec3 vt = vr - nrm * vn;
    float vtl = length(vt);
    Vec3 jt{0, 0, 0};
    if (vtl > 1e-4f) jt = (vt / vtl) * -std::min(friction * j, vtl * setup.mass * 0.5f);
    applyImpulse(point, nrm * j + jt);
    if (-vn > wallImpact) { wallImpact = -vn; wallHitPos = point; }
}
