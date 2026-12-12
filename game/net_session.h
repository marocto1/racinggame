#pragma once
// Online play over UDP: one player hosts, the others connect by IP (works over
// Radmin VPN, Hamachi, ZeroTier or a LAN). The host relays every car's state
// to everybody; each player simulates only their own car.
#include <cstdint>
#include <string>
#include <vector>

#include "../engine/core/math.h"
#include "../engine/net/socket.h"

constexpr uint16_t NET_DEFAULT_PORT = 27015;
constexpr int NET_MAX_PLAYERS = 8;
constexpr uint16_t NET_PROTOCOL = 4;

#pragma pack(push, 1)
struct CarNetState {
    float time = 0;           // sender clock, seconds
    float pos[3] = {};
    int16_t rot[4] = {0, 0, 0, 32767};  // quaternion * 32767
    float vel[3] = {};
    float steer = 0;          // front wheel angle, rad
    uint8_t sus[4] = {};      // suspension length, mm
    int16_t omega[4] = {};    // wheel spin * 10, rad/s
    uint8_t slip[4] = {};     // tyre slip speed * 4, m/s (smoke)
    uint8_t surface = 0;      // 2 bits per wheel
    uint16_t rpm = 0;
    uint8_t throttle = 0, brake = 0;
    int8_t gear = 1;
    uint8_t flags = 0;        // 1 headlights, 2 braking
    uint8_t paint = 0;
    uint16_t ping = 0;        // sender's ping to host, ms
    int32_t points = 0;       // drift score
    float hour = 12;          // time of day (the host's is used by everyone)
    uint8_t mode = 0;         // 0 normal, 1 drift
    uint8_t weather = 0;      // 0 clear, 1 rain, 2 snow (the host's is used by everyone)
    uint8_t car = 0;          // which car (kCars)
};
#pragma pack(pop)

struct RemotePlayer {
    bool active = false;
    uint8_t id = 0;
    std::string name;
    int paint = 0, points = 0, ping = 0;
    NetAddr addr;            // host side: where this client lives
    double lastHeard = 0;
    // Snapshot buffer for interpolation (receiver clock).
    struct Snap { double senderTime; CarNetState s; };
    std::vector<Snap> snaps;
    double clockOffset = 0;  // receiverTime - senderTime (smoothed minimum)
    bool haveOffset = false;
    float spin[4] = {};      // wheel spin angle, integrated locally for rendering
};

class NetSession {
public:
    enum Mode { OFF, HOST, CLIENT };

    bool startHost(uint16_t port, const std::string& name, int paint, std::string& error);
    bool startClient(const std::string& address, uint16_t defaultPort, const std::string& name, int paint, std::string& error);
    void stop();

    // Call once per frame. `local` is this player's car (null while in menus).
    void update(double now, const CarNetState* local);

    Mode mode() const { return mode_; }
    bool active() const { return mode_ != OFF; }
    bool connected() const { return mode_ == HOST || (mode_ == CLIENT && welcomed_); }
    int localId() const { return localId_; }
    const std::string& status() const { return status_; }
    int pingMs() const { return ping_; }
    uint16_t port() const { return sock_.localPort(); }
    std::string localName() const { return name_; }

    // Remote players (everybody except us), index = player id.
    RemotePlayer players[NET_MAX_PLAYERS];
    // Interpolated state of a remote player at `now` (~100 ms behind).
    bool sample(int id, double now, CarNetState& out) const;
    // Events to show in the HUD ("Игрок X подключился").
    std::vector<std::string> takeEvents();

private:
    enum Type : uint8_t { HELLO = 1, WELCOME, REJECT, STATE, INFO, PING, PONG, BYE };
    struct Header { uint32_t magic; uint8_t type; uint8_t sender; uint16_t protocol; };

    void send(const NetAddr& to, Type t, uint8_t sender, const void* payload, int size);
    void handle(const NetAddr& from, const uint8_t* data, int size, double now);
    void storeState(int id, const CarNetState& s, double now);
    void broadcastInfo();
    int findClient(const NetAddr& a) const;
    void event(const std::string& e) { events_.push_back(e); }

    Mode mode_ = OFF;
    UdpSocket sock_;
    NetAddr server_;
    std::string name_, status_;
    int paint_ = 0;
    int localId_ = 0;
    bool welcomed_ = false;
    double startTime_ = 0, lastSend_ = 0, lastHello_ = 0, lastPing_ = 0, lastInfo_ = 0, lastFromServer_ = 0;
    double helloStart_ = 0;
    int ping_ = 0;
    int hostPoints_ = 0;
    bool started_ = false;
    std::vector<std::string> events_;
};

// Packs and unpacks the parts of a CarNetState that need conversion.
void netPackRot(CarNetState& s, Quat q);
Quat netUnpackRot(const CarNetState& s);
