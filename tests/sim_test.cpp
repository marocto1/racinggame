// Headless checks: builds the track, drives laps with the autopilot and runs
// acceleration, braking and drift scenarios. Prints numbers; exits 1 on failure.
#include <chrono>
#include <cstdio>

#include "../game/autopilot.h"
#include "../game/car_model.h"
#include "../game/track.h"
#include "../game/vehicle.h"

static int failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); failures++; } } while (0)

int main() {
    auto t0 = std::chrono::steady_clock::now();
    TrackMaterials tm{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18};
    CollisionWorld world;
    Track track;
    track.build(tm, world);
    size_t tris = 0;
    for (auto& c : track.chunks) tris += c.i.size() / 3;
    double buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    printf("track: length %.0f m, %zu samples, %zu chunks, %zu render tris, %zu collision tris, %zu walls, %zu lamps, build %.0f ms\n",
           track.totalLength, track.samples.size(), track.chunks.size(), tris, world.triangleCount(), world.wallCount(),
           track.lamps.size(), buildMs);

    CarMaterials cm{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    CarMeshes car;
    buildCar(cm, 0.48f, car);
    printf("car: body %zu tris, wheel %zu, interior %zu\n", car.body.i.size() / 3, car.wheel.i.size() / 3, car.interior.i.size() / 3);

    const float dt = 1.0f / 360.0f;
    TrackSample start = track.sampleAt(track.totalLength - 30);
    float heading = std::atan2(start.dir.x, start.dir.z);

    // 1) Settle at rest.
    Vehicle v;
    v.reset(start.pos, heading);
    VehicleControls idle;
    idle.brake = 0;
    for (int i = 0; i < 360 * 2; i++) v.step(idle, world, dt);
    float rideH = v.pos.y - start.pos.y;
    printf("rest: CoM height %.3f m, speed %.3f m/s, loads %.0f %.0f %.0f %.0f N, rpm %.0f\n", rideH, v.speed(),
           v.wheels[0].load, v.wheels[1].load, v.wheels[2].load, v.wheels[3].load, v.rpm());
    CHECK(rideH > 0.35f && rideH < 0.6f, "ride height %.3f", rideH);
    CHECK(v.speed() < 0.3f, "car creeping at rest %.3f", v.speed());

    // 2) 0-100 km/h on the main straight.
    v.reset(track.sampleAt(-60).pos, heading);
    VehicleControls full;
    full.throttle = 1;
    full.absoluteSteer = true;
    full.tractionControl = true;
    float t100 = -1, tmax = 0, vmax = 0;
    for (int i = 0; i < 360 * 12; i++) {
        v.step(full, world, dt);
        float kmh = v.speed() * 3.6f;
        vmax = std::max(vmax, kmh);
        if (t100 < 0 && kmh >= 100) t100 = i * dt;
        tmax = i * dt;
    }
    printf("accel: 0-100 km/h %.2f s, after %.0f s: %.0f km/h, gear %d, rpm %.0f\n", t100, tmax, vmax, v.gear, v.rpm());
    CHECK(t100 > 3.5f && t100 < 9.0f, "0-100 time %.2f", t100);

    // 3) Braking 100-0.
    {
        Vehicle b;
        b.reset(track.sampleAt(-60).pos, heading);
        for (int i = 0; i < 360 * 20 && b.speed() * 3.6f < 100; i++) b.step(full, world, dt);
        Vec3 p0 = b.pos;
        VehicleControls br;
        br.brake = 1;
        br.absoluteSteer = true;
        int steps = 0;
        while (b.speed() > 0.5f && steps < 360 * 10) { b.step(br, world, dt); steps++; }
        printf("brake: 100-0 in %.1f m, %.2f s\n", length(b.pos - p0), steps * dt);
        CHECK(length(b.pos - p0) < 55.0f && length(b.pos - p0) > 25.0f, "braking distance %.1f", length(b.pos - p0));
    }

    // 3b) Weather: braking from 100 km/h on wet and snowy roads.
    {
        const char* names[3] = {"сухо", "дождь", "снег"};
        float grips[3] = {1.0f, 0.72f, 0.5f};
        float dists[3];
        for (int k = 0; k < 3; k++) {
            Vehicle b;
            b.setup.weatherGrip = grips[k];
            setupGrip(b.setup);  // normal-driving setup
            b.reset(track.sampleAt(-60).pos, heading);
            for (int i = 0; i < 360 * 30 && b.speed() * 3.6f < 100; i++) b.step(full, world, dt);
            Vec3 p0 = b.pos;
            VehicleControls br;
            br.brake = 1;
            br.absoluteSteer = true;
            for (int i = 0; i < 360 * 15 && b.speed() > 0.5f; i++) b.step(br, world, dt);
            dists[k] = length(b.pos - p0);
            printf("weather %s: 100-0 in %.1f m\n", names[k], dists[k]);
        }
        CHECK(dists[0] > 20 && dists[1] > dists[0] * 1.2f && dists[2] > dists[1] * 1.2f, "weather does not change braking");
    }

    // 4) Autopilot laps.
    {
        Vehicle a;
        a.reset(start.pos, heading);
        Autopilot ap;
        int lastSample = track.nearestSample(a.pos);
        float lapTime = 0, dist = 0, maxOff = 0;
        int laps = 0, wallHits = 0;
        float minY = 1e9f;
        for (int i = 0; i < 360 * 400 && laps < 2; i++) {
            VehicleControls c = ap.drive(a, track);
            a.step(c, world, dt);
            lapTime += dt;
            int s = track.nearestSample(a.pos, lastSample);
            int N = (int)track.samples.size();
            int ds = s - lastSample;
            if (ds < -N / 2) ds += N;
            if (ds > N / 2) ds -= N;
            dist += ds * 2.0f;
            lastSample = s;
            float off = std::fabs(dot(a.pos - track.samples[s].pos, track.samples[s].right));
            maxOff = std::max(maxOff, off);
            if (a.wallImpact > 1.0f) wallHits++;
            minY = std::min(minY, a.pos.y - track.samples[s].pos.y);
            if (dist >= track.totalLength * (laps + 1)) {
                laps++;
                printf("lap %d: %.2f s (avg %.0f km/h), max offset %.1f m, wall hits %d, min CoM-road %.2f\n", laps, lapTime,
                       track.totalLength / lapTime * 3.6f, maxOff, wallHits, minY);
                lapTime = 0;
                maxOff = 0;
            }
            if (!isFinite(a.pos)) { printf("NaN!\n"); failures++; break; }
        }
        CHECK(laps == 2, "autopilot completed %d laps", laps);
        CHECK(minY > 0.2f, "car sank into the road (%.2f)", minY);
    }

    // 4b) Normal-driving setup (more grip, open-ish diff, TC): a faster, clean lap.
    {
        Vehicle a;
        setupGrip(a.setup);
        a.reset(start.pos, heading);
        Autopilot ap;
        int last = track.nearestSample(a.pos);
        float t = 0, dist = 0, maxDrift = 0;
        int hits = 0;
        bool done = false;
        for (int i = 0; i < 360 * 200 && !done; i++) {
            a.step(ap.drive(a, track), world, dt);
            t += dt;
            int s = track.nearestSample(a.pos, last);
            int N = (int)track.samples.size(), ds = s - last;
            if (ds < -N / 2) ds += N;
            if (ds > N / 2) ds -= N;
            dist += ds * 2.0f;
            last = s;
            if (a.wallImpact > 1.0f) hits++;
            maxDrift = std::max(maxDrift, std::fabs(a.driftAngle()) * 180 / PI);
            if (dist >= track.totalLength) done = true;
        }
        printf("normal mode lap: %.2f s, wall hits %d, max slide angle %.1f deg\n", t, hits, maxDrift);
        CHECK(done && hits == 0, "normal-mode lap failed");
        CHECK(maxDrift < 12, "normal mode slides too much (%.1f deg)", maxDrift);
    }

    // 4c) Calm handling (v0.7 grip setup vs the old v0.6 normal setup) on a flat skid pad:
    //     a keyboard lane change at 110 km/h and a lift-off in a fast corner.
    {
        CollisionWorld pad;
        const float E = 2000;
        pad.addTriangle({-E, 0, -E}, {-E, 0, E}, {E, 0, E}, 0);
        pad.addTriangle({-E, 0, -E}, {E, 0, E}, {E, 0, -E}, 0);
        pad.build(16);
        auto oldSetup = [](VehicleSetup& s) {
            s.tyreMu = 1.30f; s.tyreShape = 1.6f; s.rearGrip = 1.10f;
            s.lsdPreload = 40; s.lsdPowerRamp = 0.25f; s.lsdCoastRamp = 0.15f;
            s.maxSteer = 34.0f * PI / 180.0f; s.steerAssist = 0.6f; s.arbRear = 13000;
        };
        struct Calm { float slide, yawPeak, overshoot, settle, liftSlide, liftYawJump; };
        auto measure = [&](bool calmSetup) {
            Calm r{};
            Vehicle a;
            if (calmSetup) setupGrip(a.setup); else oldSetup(a.setup);
            a.reset({0, 0, -1500}, 0);
            a.vel = {0, 0, 110 / 3.6f};
            VehicleControls c;
            c.tractionControl = true;
            // hold 110 km/h, wheels straight
            for (int i = 0; i < 360 * 3; i++) {
                c.throttle = a.speed() * 3.6f < 110 ? 0.6f : 0.25f;
                a.step(c, pad, dt);
            }
            // lane change: 0.35 s right, 0.35 s left, then let go
            float t = 0, lastBig = 0;
            int sign0 = 0;
            for (int i = 0; i < 360 * 5; i++, t += dt) {
                c.steer = t < 0.35f ? 1.0f : (t < 0.7f ? -1.0f : 0.0f);
                c.throttle = 0.3f;
                a.step(c, pad, dt);
                float yaw = dot(a.angVel, a.up());
                r.slide = std::max(r.slide, std::fabs(a.driftAngle()) * 180 / PI);
                if (t < 0.7f) r.yawPeak = std::max(r.yawPeak, std::fabs(yaw));
                if (t >= 0.7f) {
                    int sg = yaw > 0.01f ? 1 : (yaw < -0.01f ? -1 : 0);
                    if (!sign0 && sg) sign0 = sg;
                    if (sign0 && sg == -sign0) r.overshoot = std::max(r.overshoot, std::fabs(yaw));
                    if (std::fabs(yaw) > 0.02f) lastBig = t;
                }
            }
            r.settle = lastBig - 0.7f;
            // lift-off in a 0.5 g corner at 90 km/h: steer until steady, then close the throttle
            a.reset({0, 0, -1500}, 0);
            a.vel = {0, 0, 90 / 3.6f};
            c = VehicleControls{};
            c.absoluteSteer = true;
            float steady = 0;
            for (int i = 0; i < 360 * 6; i++) {
                c.steer = 0.18f;
                c.throttle = a.speed() * 3.6f < 90 ? 0.7f : 0.35f;
                a.step(c, pad, dt);
                steady = std::fabs(dot(a.angVel, a.up()));
            }
            float base = std::fabs(a.driftAngle()) * 180 / PI;
            for (int i = 0; i < 360 * 2; i++) {
                c.throttle = 0;
                a.step(c, pad, dt);
                r.liftSlide = std::max(r.liftSlide, std::fabs(a.driftAngle()) * 180 / PI - base);
                r.liftYawJump = std::max(r.liftYawJump, std::fabs(dot(a.angVel, a.up())) / std::max(steady, 0.01f) - 1);
            }
            return r;
        };
        Calm o = measure(false), n = measure(true);
        printf("calm  old: lane change slide %.1f deg, yaw peak %.2f, overshoot %.3f rad/s, settles %.2f s; lift-off +%.1f deg, yaw +%.0f%%\n",
               o.slide, o.yawPeak, o.overshoot, o.settle, o.liftSlide, o.liftYawJump * 100);
        printf("calm  new: lane change slide %.1f deg, yaw peak %.2f, overshoot %.3f rad/s, settles %.2f s; lift-off +%.1f deg, yaw +%.0f%%\n",
               n.slide, n.yawPeak, n.overshoot, n.settle, n.liftSlide, n.liftYawJump * 100);
        CHECK(n.slide < 4.5f && n.slide < o.slide, "grip setup slides in a lane change (%.1f deg)", n.slide);
        CHECK(n.yawPeak < o.yawPeak, "grip setup is as twitchy as before (%.2f rad/s)", n.yawPeak);
        CHECK(n.settle < 1.25f && n.settle <= o.settle + 0.05f, "car keeps wobbling after a lane change (%.2f s)", n.settle);
        CHECK(n.liftSlide < 1.5f, "lift-off in a corner makes the rear step out (%.1f deg)", n.liftSlide);
    }

    // 5) Drift: handbrake + power in a constant-radius turn (default setup, then the game's drift mode).
    for (int mode = 0; mode < 2; mode++) {
        Vehicle d;
        if (mode == 1) setupDrift(d.setup);
        d.reset(track.sampleAt(-60).pos, heading);
        VehicleControls c;
        c.absoluteSteer = true;
        c.throttle = 1;
        c.tractionControl = true;
        for (int i = 0; i < 360 * 20 && d.speed() < 19.5f; i++) d.step(c, world, dt);  // ~70 km/h
        c.tractionControl = false;
        float maxAngle = 0, sumAngle = 0;
        int n = 0;
        for (int i = 0; i < 360 * 3; i++) {
            float t = i * dt;
            c.steer = t < 0.6f ? 0.6f : -0.15f;  // turn in, then countersteer
            c.handbrake = t < 0.35f ? 1.0f : 0.0f;
            c.throttle = t < 0.35f ? 0.0f : 0.85f;
            d.step(c, world, dt);
            float a = std::fabs(d.driftAngle()) * 180 / PI;
            maxAngle = std::max(maxAngle, a);
            if (t > 1.0f) { sumAngle += a; n++; }
        }
        printf("drift%s: max angle %.0f deg, mean after 1 s %.0f deg, speed %.0f km/h, rear slip %.1f m/s\n", mode ? " (drift mode)" : "", maxAngle,
               n ? sumAngle / n : 0, d.speed() * 3.6f, d.wheels[2].slipSpeed);
        CHECK(maxAngle > 15, "car does not slide (max %.0f)", maxAngle);
    }

    // 6) Wall hit: drive straight into the barrier.
    {
        Vehicle w;
        TrackSample s = track.sampleAt(200);
        w.reset(s.pos, std::atan2(s.dir.x, s.dir.z) + 1.2f);
        VehicleControls c;
        c.throttle = 1;
        c.absoluteSteer = true;
        float maxImpact = 0;
        for (int i = 0; i < 360 * 4; i++) { w.step(c, world, dt); maxImpact = std::max(maxImpact, w.wallImpact); }
        float off = std::fabs(dot(w.pos - track.samples[track.nearestSample(w.pos)].pos, track.samples[track.nearestSample(w.pos)].right));
        printf("wall: impact %.1f m/s, final offset from centre %.1f m (barrier at %.1f)\n", maxImpact, off,
               track.halfWidth + track.vergeWidth);
        CHECK(maxImpact > 2.0f, "never hit the wall");
        CHECK(off < track.halfWidth + track.vergeWidth + 0.5f, "went through the wall (%.1f m)", off);
    }

    // 7) Night city: build it, drive a lap on the route (incl. the elevated deck), hit a curb wall.
    {
        auto c0 = std::chrono::steady_clock::now();
        CollisionWorld cw;
        Track city;
        city.kind = TRACK_CITY;
        city.build(tm, cw);
        size_t ctris = 0;
        for (auto& c : city.chunks) ctris += c.i.size() / 3;
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        float maxY = 0;
        for (auto& sm : city.samples) maxY = std::max(maxY, sm.pos.y);
        printf("city: route %.0f m, %zu chunks, %zu render tris, %zu collision tris, %zu walls, %zu lamps, deck %.1f m high, build %.0f ms\n",
               city.totalLength, city.chunks.size(), ctris, cw.triangleCount(), cw.wallCount(), city.lamps.size(), maxY, ms);
        CHECK(city.totalLength > 2500 && city.totalLength < 3500, "city route length %.0f", city.totalLength);
        CHECK(maxY > 7.5f, "no elevated section (%.1f m)", maxY);

        TrackSample cs = city.sampleAt(city.totalLength - 30);
        Vehicle a;
        a.reset(cs.pos, std::atan2(cs.dir.x, cs.dir.z));
        Autopilot ap;
        int last = city.nearestSample(a.pos);
        float t = 0, dist = 0, maxOff = 0, minY = 1e9f, topY = -1e9f;
        int hits = 0;
        bool done = false;
        for (int i = 0; i < 360 * 400 && !done; i++) {
            a.step(ap.drive(a, city), cw, dt);
            t += dt;
            int sI = city.nearestSample(a.pos, last);
            int N = (int)city.samples.size(), ds = sI - last;
            if (ds < -N / 2) ds += N;
            if (ds > N / 2) ds -= N;
            dist += ds * 2.0f;
            last = sI;
            if (a.wallImpact > 1.0f) hits++;
            maxOff = std::max(maxOff, std::fabs(dot(a.pos - city.samples[sI].pos, city.samples[sI].right)));
            minY = std::min(minY, a.pos.y - city.samples[sI].pos.y);
            topY = std::max(topY, a.pos.y);
            if (dist >= city.totalLength) done = true;
            if (!isFinite(a.pos)) { printf("NaN!\n"); failures++; break; }
        }
        printf("city lap: %.2f s (avg %.0f km/h), max offset %.1f m, wall hits %d, min CoM-road %.2f, highest %.1f m\n", t,
               city.totalLength / std::max(t, 1.0f) * 3.6f, maxOff, hits, minY, topY);
        CHECK(done, "autopilot did not finish a city lap");
        CHECK(minY > 0.2f, "car sank into the city road (%.2f)", minY);
        CHECK(topY > 7.5f, "car never drove over the deck (%.1f)", topY);

        // Drive across the street into the curb: the wall has to stop the car.
        TrackSample ws = city.sampleAt(200);
        Vehicle w;
        w.reset(ws.pos, std::atan2(ws.dir.x, ws.dir.z) + 1.3f);
        VehicleControls c;
        c.throttle = 1;
        c.absoluteSteer = true;
        float imp = 0;
        for (int i = 0; i < 360 * 4; i++) { w.step(c, cw, dt); imp = std::max(imp, w.wallImpact); }
        float off = std::fabs(dot(w.pos - ws.pos, ws.right));
        printf("city wall: impact %.1f m/s, final offset %.1f m (curb at %.1f)\n", imp, off, city.halfWidth);
        CHECK(imp > 2.0f && off < city.halfWidth + 0.5f, "car left the street (%.1f m)", off);
    }

    // Dump the layout for a top-down picture.
    FILE* f = fopen("/tmp/track_layout.txt", "w");
    if (f) {
        for (auto& s : track.samples) fprintf(f, "%.1f %.1f %.1f %d\n", s.pos.x, s.pos.z, s.pos.y, s.corner ? 1 : 0);
        fclose(f);
    }
    printf("%s (%d failures)\n", failures ? "FAILED" : "ALL OK", failures);
    return failures ? 1 : 0;
}
