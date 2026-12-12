#pragma once
// Simple driver that follows the track centre line (pure pursuit + speed from
// curvature). Used for tests, screenshots and as a base for AI opponents.
#include "track.h"
#include "vehicle.h"

struct Autopilot {
    int hint = -1;
    float speedScale = 0.82f;  // fraction of the estimated corner limit
    float laneOffset = 0.0f;   // metres to the right of the centre line
    float stuckTime = 0, reverseTime = 0;

    VehicleControls drive(const Vehicle& car, const Track& track) {
        VehicleControls c;
        c.absoluteSteer = true;
        c.tractionControl = true;
        hint = track.nearestSample(car.pos, hint);
        float v = car.speed();
        float look = 7.0f + v * 0.42f;
        TrackSample t = track.sampleAt(track.samples[hint].dist + look);
        Vec3 target = t.pos + t.right * laneOffset;
        Vec3 to = target - car.pos;
        float x = dot(to, car.right()), z = dot(to, car.forward());
        float wheelbase = car.setup.axleFront + car.setup.axleRear;
        float ld2 = std::max(x * x + z * z, 1.0f);
        float steer = std::atan(2.0f * wheelbase * x / ld2);
        // Countersteer: point the front wheels along the slide.
        float drift = car.driftAngle();
        steer += drift * 0.9f;
        c.steer = clampf(steer / car.setup.maxSteer, -1, 1);

        // Target speed: the tightest curvature within the braking distance.
        float maxK = 0;
        for (float d = 0; d < 40.0f + v * v / 14.0f; d += 4.0f)
            maxK = std::max(maxK, std::fabs(track.sampleAt(track.samples[hint].dist + d).curvature));
        float mu = car.setup.tyreMu * std::min(car.setup.frontGrip, car.setup.rearGrip) * car.setup.weatherGrip;
        float vt = maxK > 1e-4f ? std::sqrt(mu * 9.81f / maxK) * speedScale : 70.0f;
        vt = std::min(vt, 62.0f);
        float err = vt - v;
        c.throttle = clampf(err * 0.25f, 0, 1);
        c.brake = clampf(-err * 0.18f, 0, 1);
        if (std::fabs(drift) > 0.10f) c.throttle *= 0.3f;

        // Stuck against a wall: back out for a moment.
        const float dt = 1.0f / 360.0f;
        if (reverseTime > 0) {
            reverseTime -= dt;
            c.throttle = 0;
            c.brake = 0;
            c.steer = -c.steer;
            VehicleControls r = c;
            r.throttle = 0.6f;
            r.requestGear = reverseTime > 0 ? -1 : 1;
            return r;
        }
        stuckTime = (v < 1.0f && c.throttle > 0.3f) ? stuckTime + dt : 0;
        if (stuckTime > 2.0f) { reverseTime = 1.6f; stuckTime = 0; }
        return c;
    }
};
