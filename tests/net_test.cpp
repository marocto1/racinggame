// Loopback test of the online protocol: a host car driven by the autopilot,
// two clients receiving it. Checks join, names, ping, interpolation accuracy,
// relaying between clients and timeouts.
#include <chrono>
#include <cstdio>
#include <thread>

#include "../game/autopilot.h"
#include "../game/net_session.h"

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); failures++; } } while (0)

static CarNetState pack(const Vehicle& v, int points) {
    CarNetState s;
    for (int k = 0; k < 3; k++) { s.pos[k] = (&v.pos.x)[k]; s.vel[k] = (&v.vel.x)[k]; }
    netPackRot(s, v.rot);
    s.rpm = (uint16_t)v.rpm();
    s.points = points;
    return s;
}

int main() {
    netInit();
    TrackMaterials tm{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18};
    CollisionWorld world;
    Track track;
    track.build(tm, world);

    NetSession host, c1, c2;
    std::string err;
    CHECK(host.startHost(27999, "Хост", 0, err), "host: %s", err.c_str());
    CHECK(c1.startClient("127.0.0.1:27999", NET_DEFAULT_PORT, "mega_jopa", 3, err), "c1: %s", err.c_str());
    CHECK(c2.startClient("127.0.0.1", 27999, "Второй", 4, err), "c2: %s", err.c_str());

    Vehicle car;
    TrackSample st = track.sampleAt(track.totalLength - 30);
    car.reset(st.pos, std::atan2(st.dir.x, st.dir.z));
    Autopilot ap;
    Vehicle car2;
    car2.reset(track.sampleAt(100).pos, 0);

    auto t0 = std::chrono::steady_clock::now();
    auto clock = [&]() { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    struct Hist { double t; Vec3 p; };
    std::vector<Hist> hist;
    double maxErr = 0, sumErr = 0;
    int errN = 0;
    double simT = 0;
    while (clock() < 8.0) {
        double now = clock();
        while (simT < now) { car.step(ap.drive(car, track), world, 1.0f / 360.0f); simT += 1.0 / 360.0; }
        hist.push_back({now, car.pos});
        CarNetState hs = pack(car, 1234), cs = pack(car2, 77);
        host.update(now, &hs);
        c1.update(now, &cs);
        c2.update(now, &cs);
        // Compare c1's interpolated view of the host with where the host was ~INTERP_DELAY ago.
        CarNetState out;
        if (now > 2.0 && c1.sample(0, now, out)) {
            Vec3 p{out.pos[0], out.pos[1], out.pos[2]};
            double best = 1e9;
            for (auto& h : hist)
                if (now - h.t > 0.05 && now - h.t < 0.25) best = std::min(best, (double)length(h.p - p));
            maxErr = std::max(maxErr, best);
            sumErr += best;
            errN++;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
    printf("host status: %s\n", host.status().c_str());
    printf("c1 status: %s, id %d, ping %d ms\n", c1.status().c_str(), c1.localId(), c1.pingMs());
    printf("c1 sees host '%s' points %d, c2 '%s'\n", c1.players[0].name.c_str(), c1.players[0].points,
           c1.players[c2.localId()].name.c_str());
    printf("host sees '%s' and '%s'\n", host.players[1].name.c_str(), host.players[2].name.c_str());
    printf("interpolation: host car %.0f km/h, mean deviation from its recent path %.3f m, max %.3f m\n", car.speed() * 3.6,
           sumErr / std::max(errN, 1), maxErr);
    for (auto& e : host.takeEvents()) printf("host event: %s\n", e.c_str());
    for (auto& e : c1.takeEvents()) printf("c1 event: %s\n", e.c_str());
    CHECK(c1.connected() && c2.connected(), "clients not connected");
    CHECK(c1.players[0].name == "Хост", "host name not received");
    CHECK(c1.players[0].points == 1234, "points not received");
    CHECK(c1.players[c2.localId()].active && c1.players[c2.localId()].name == "Второй", "client-to-client relay missing");
    CHECK(host.players[1].name == "mega_jopa", "host does not know client name");
    CHECK(errN > 100 && maxErr < 0.6, "interpolation error too large (%.2f m)", maxErr);
    CarNetState o;
    CHECK(c2.sample(c1.localId(), clock(), o), "c2 has no state of c1");

    // Client leaves cleanly; then the host vanishes and the client must notice.
    c2.stop();
    for (int i = 0; i < 50; i++) { double now = clock(); host.update(now, nullptr); c1.update(now, nullptr); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    CHECK(!host.players[2].active, "host still lists departed client");
    CHECK(!c1.players[2].active, "client still lists departed client");
    host.stop();
    for (int i = 0; i < 50; i++) { c1.update(clock(), nullptr); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
    printf("after host stop: c1 mode %d, status '%s'\n", (int)c1.mode(), c1.status().c_str());
    CHECK(c1.mode() == NetSession::OFF, "client did not notice the host leaving");

    // Joining a server that does not exist must time out with a helpful message.
    NetSession c3;
    c3.startClient("127.0.0.1:27998", NET_DEFAULT_PORT, "никто", 0, err);
    double s3 = clock();
    while (c3.active() && clock() - s3 < 14) { c3.update(clock(), nullptr); std::this_thread::sleep_for(std::chrono::milliseconds(20)); }
    printf("no server: %s\n", c3.status().c_str());
    CHECK(!c3.active(), "no timeout when the server is missing");

    printf("%s (%d failures)\n", failures ? "FAILED" : "ALL OK", failures);
    netShutdown();
    return failures ? 1 : 0;
}
