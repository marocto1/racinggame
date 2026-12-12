#include "net_session.h"

#include <algorithm>
#include <cstring>

namespace {
const uint32_t MAGIC = 0x54465244;  // "DRFT"
const double SEND_INTERVAL = 1.0 / 30.0;
const double TIMEOUT = 6.0;
const double INTERP_DELAY = 0.10;
const int NAME_LEN = 24;

struct HelloMsg { char name[NAME_LEN]; uint8_t paint; };
struct WelcomeMsg { uint8_t yourId; uint8_t maxPlayers; };
struct RejectMsg { uint8_t reason; };  // 1 full, 2 version
struct InfoEntry { uint8_t id; char name[NAME_LEN]; uint8_t paint; int32_t points; uint16_t ping; };
struct PingMsg { double t; };

void copyName(char* dst, const std::string& s) {
    memset(dst, 0, NAME_LEN);
    // Cut at a UTF-8 character boundary.
    size_t n = std::min(s.size(), (size_t)NAME_LEN - 1);
    while (n > 0 && n < s.size() && (s[n] & 0xC0) == 0x80) n--;
    memcpy(dst, s.data(), n);
}
std::string readName(const char* src) { return std::string(src, strnlen(src, NAME_LEN)); }
}  // namespace

void netPackRot(CarNetState& s, Quat q) {
    q = normalize(q);
    s.rot[0] = (int16_t)std::lround(clampf(q.x, -1, 1) * 32767);
    s.rot[1] = (int16_t)std::lround(clampf(q.y, -1, 1) * 32767);
    s.rot[2] = (int16_t)std::lround(clampf(q.z, -1, 1) * 32767);
    s.rot[3] = (int16_t)std::lround(clampf(q.w, -1, 1) * 32767);
}
Quat netUnpackRot(const CarNetState& s) {
    return normalize(Quat{s.rot[0] / 32767.0f, s.rot[1] / 32767.0f, s.rot[2] / 32767.0f, s.rot[3] / 32767.0f});
}

bool NetSession::startHost(uint16_t port, const std::string& name, int paint, std::string& error) {
    stop();
    if (!sock_.open(port)) {
        error = "Порт " + std::to_string(port) + " занят (игра уже запущена?)";
        return false;
    }
    mode_ = HOST;
    name_ = name;
    paint_ = paint;
    localId_ = 0;
    welcomed_ = true;
    started_ = false;
    status_ = "Сервер запущен, порт " + std::to_string(sock_.localPort());
    return true;
}

bool NetSession::startClient(const std::string& address, uint16_t defaultPort, const std::string& name, int paint, std::string& error) {
    stop();
    if (!netParseAddr(address, defaultPort, server_)) {
        error = "Не понял адрес: " + address;
        return false;
    }
    if (!sock_.open(0)) {
        error = "Не удалось открыть сетевой сокет";
        return false;
    }
    mode_ = CLIENT;
    name_ = name;
    paint_ = paint;
    welcomed_ = false;
    started_ = false;
    status_ = "Подключение к " + netAddrToString(server_) + "…";
    return true;
}

void NetSession::stop() {
    if (mode_ == CLIENT && welcomed_) send(server_, BYE, (uint8_t)localId_, nullptr, 0);
    if (mode_ == HOST)
        for (auto& p : players)
            if (p.active && p.id != 0) send(p.addr, BYE, 0, nullptr, 0);
    sock_.close();
    mode_ = OFF;
    welcomed_ = false;
    for (auto& p : players) p = RemotePlayer{};
    status_.clear();
}

std::vector<std::string> NetSession::takeEvents() {
    std::vector<std::string> e;
    e.swap(events_);
    return e;
}

void NetSession::send(const NetAddr& to, Type t, uint8_t sender, const void* payload, int size) {
    uint8_t buf[1200];
    Header h{MAGIC, t, sender, NET_PROTOCOL};
    memcpy(buf, &h, sizeof(h));
    if (size > 0) memcpy(buf + sizeof(h), payload, size);
    sock_.send(to, buf, (int)sizeof(h) + size);
}

int NetSession::findClient(const NetAddr& a) const {
    for (int i = 1; i < NET_MAX_PLAYERS; i++)
        if (players[i].active && players[i].addr == a) return i;
    return -1;
}

void NetSession::storeState(int id, const CarNetState& s, double now) {
    if (id < 0 || id >= NET_MAX_PLAYERS) return;
    RemotePlayer& p = players[id];
    p.lastHeard = now;
    p.paint = s.paint;
    p.points = s.points;
    if (mode_ == HOST) p.ping = s.ping;
    // Clock offset: the smallest observed (receive - send) gives the least delayed estimate.
    double off = now - s.time;
    if (!p.haveOffset || off < p.clockOffset) { p.clockOffset = off; p.haveOffset = true; }
    else p.clockOffset += (off - p.clockOffset) * 0.002;  // follow slow drift
    if (!p.snaps.empty() && s.time <= p.snaps.back().senderTime) return;  // old or duplicate
    p.snaps.push_back({s.time, s});
    if (p.snaps.size() > 32) p.snaps.erase(p.snaps.begin());
}

void NetSession::handle(const NetAddr& from, const uint8_t* data, int size, double now) {
    if (size < (int)sizeof(Header)) return;
    Header h;
    memcpy(&h, data, sizeof(h));
    if (h.magic != MAGIC) return;
    const uint8_t* body = data + sizeof(h);
    int len = size - (int)sizeof(h);

    if (mode_ == HOST) {
        int id = findClient(from);
        if (h.type == HELLO && len >= (int)sizeof(HelloMsg)) {
            if (h.protocol != NET_PROTOCOL) {
                RejectMsg r{2};
                send(from, REJECT, 0, &r, sizeof(r));
                return;
            }
            HelloMsg m;
            memcpy(&m, body, sizeof(m));
            if (id < 0) {
                for (int i = 1; i < NET_MAX_PLAYERS && id < 0; i++)
                    if (!players[i].active) id = i;
                if (id < 0) {
                    RejectMsg r{1};
                    send(from, REJECT, 0, &r, sizeof(r));
                    return;
                }
                players[id] = RemotePlayer{};
                players[id].active = true;
                players[id].id = (uint8_t)id;
                players[id].addr = from;
                players[id].name = readName(m.name);
                players[id].paint = m.paint;
                event(players[id].name + " подключился");
            }
            players[id].lastHeard = now;
            WelcomeMsg w{(uint8_t)id, NET_MAX_PLAYERS};
            send(from, WELCOME, 0, &w, sizeof(w));
            broadcastInfo();
            return;
        }
        if (id < 0) return;
        players[id].lastHeard = now;
        if (h.type == STATE && len >= (int)sizeof(CarNetState)) {
            CarNetState s;
            memcpy(&s, body, sizeof(s));
            storeState(id, s, now);
            // Relay to every other client.
            for (int i = 1; i < NET_MAX_PLAYERS; i++)
                if (i != id && players[i].active) send(players[i].addr, STATE, (uint8_t)id, &s, sizeof(s));
        } else if (h.type == PING && len >= (int)sizeof(PingMsg)) {
            send(from, PONG, 0, body, sizeof(PingMsg));
        } else if (h.type == BYE) {
            event(players[id].name + " отключился");
            players[id] = RemotePlayer{};
            broadcastInfo();
        }
        return;
    }

    // ---------------------------------------------------------------- client
    if (from != server_) return;
    lastFromServer_ = now;
    if (h.type == WELCOME && len >= (int)sizeof(WelcomeMsg)) {
        WelcomeMsg w;
        memcpy(&w, body, sizeof(w));
        if (!welcomed_) event("Подключено к " + netAddrToString(server_));
        welcomed_ = true;
        localId_ = w.yourId;
        status_ = "В сети: " + netAddrToString(server_);
    } else if (h.type == REJECT && len >= 1) {
        status_ = body[0] == 1 ? "Сервер заполнен" : "Другая версия игры — обновитесь у всех";
        event(status_);
        sock_.close();
        mode_ = OFF;
    } else if (h.type == STATE && len >= (int)sizeof(CarNetState)) {
        CarNetState s;
        memcpy(&s, body, sizeof(s));
        int id = h.sender;
        if (id != localId_ && id < NET_MAX_PLAYERS) {
            if (!players[id].active) { players[id].active = true; players[id].id = (uint8_t)id; }
            storeState(id, s, now);
        }
    } else if (h.type == INFO && len >= 1) {
        int n = body[0];
        bool seen[NET_MAX_PLAYERS] = {};
        for (int k = 0; k < n && 1 + (k + 1) * (int)sizeof(InfoEntry) <= len; k++) {
            InfoEntry e;
            memcpy(&e, body + 1 + k * sizeof(InfoEntry), sizeof(e));
            if (e.id >= NET_MAX_PLAYERS || e.id == localId_) continue;
            RemotePlayer& p = players[e.id];
            std::string nm = readName(e.name);
            if (!p.active || p.name != nm) {
                if (!p.active) p = RemotePlayer{};
                if (p.name.empty() && welcomed_) event(nm + " в игре");
                p.active = true;
                p.id = e.id;
                p.name = nm;
                p.lastHeard = now;
            }
            p.paint = e.paint;
            p.points = e.points;
            p.ping = e.ping;
            seen[e.id] = true;
        }
        for (int i = 0; i < NET_MAX_PLAYERS; i++)
            if (players[i].active && !seen[i] && i != localId_) {
                event(players[i].name + " вышел");
                players[i] = RemotePlayer{};
            }
    } else if (h.type == PONG && len >= (int)sizeof(PingMsg)) {
        PingMsg m;
        memcpy(&m, body, sizeof(m));
        int rtt = (int)((now - m.t) * 1000.0);
        ping_ = ping_ == 0 ? rtt : (ping_ * 3 + rtt) / 4;
    } else if (h.type == BYE) {
        status_ = "Сервер закрыт";
        event(status_);
        sock_.close();
        mode_ = OFF;
        for (auto& p : players) p = RemotePlayer{};
    }
}

void NetSession::broadcastInfo() {
    uint8_t buf[1 + NET_MAX_PLAYERS * sizeof(InfoEntry)];
    int n = 0;
    auto add = [&](int id, const std::string& name, int paint, int points, int ping) {
        InfoEntry e;
        e.id = (uint8_t)id;
        copyName(e.name, name);
        e.paint = (uint8_t)paint;
        e.points = points;
        e.ping = (uint16_t)ping;
        memcpy(buf + 1 + n * sizeof(InfoEntry), &e, sizeof(e));
        n++;
    };
    add(0, name_, paint_, hostPoints_, 0);
    for (int i = 1; i < NET_MAX_PLAYERS; i++)
        if (players[i].active) add(i, players[i].name, players[i].paint, players[i].points, players[i].ping);
    buf[0] = (uint8_t)n;
    for (int i = 1; i < NET_MAX_PLAYERS; i++)
        if (players[i].active) send(players[i].addr, INFO, 0, buf, 1 + n * (int)sizeof(InfoEntry));
}

void NetSession::update(double now, const CarNetState* local) {
    if (mode_ == OFF) return;
    if (!started_) { started_ = true; startTime_ = now; helloStart_ = now; lastFromServer_ = now; }

    uint8_t buf[1500];
    NetAddr from;
    for (int guard = 0; guard < 512; guard++) {
        int n = sock_.receive(from, buf, sizeof(buf));
        if (n <= 0) break;
        handle(from, buf, n, now);
        if (mode_ == OFF) return;
    }

    if (local) { paint_ = local->paint; hostPoints_ = local->points; }

    if (mode_ == CLIENT) {
        if (!welcomed_) {
            if (now - lastHello_ > 0.5) {
                HelloMsg m;
                copyName(m.name, name_);
                m.paint = (uint8_t)paint_;
                send(server_, HELLO, 0, &m, sizeof(m));
                lastHello_ = now;
            }
            if (now - helloStart_ > 12.0) {
                status_ = "Нет ответа от " + netAddrToString(server_) +
                          ". Проверьте: сервер запущен, вы в одной сети Radmin VPN, игра разрешена в брандмауэре.";
                event("Нет ответа от сервера");
                sock_.close();
                mode_ = OFF;
            }
            return;
        }
        if (now - lastFromServer_ > TIMEOUT) {
            status_ = "Связь с сервером потеряна";
            event(status_);
            sock_.close();
            mode_ = OFF;
            for (auto& p : players) p = RemotePlayer{};
            return;
        }
        if (now - lastPing_ > 1.0) {
            PingMsg m{now};
            send(server_, PING, (uint8_t)localId_, &m, sizeof(m));
            lastPing_ = now;
        }
    } else {  // HOST
        for (int i = 1; i < NET_MAX_PLAYERS; i++)
            if (players[i].active && now - players[i].lastHeard > TIMEOUT) {
                event(players[i].name + " отвалился (таймаут)");
                players[i] = RemotePlayer{};
                broadcastInfo();
            }
        if (now - lastInfo_ > 1.0) { broadcastInfo(); lastInfo_ = now; }
        int count = 1;
        for (int i = 1; i < NET_MAX_PLAYERS; i++) count += players[i].active ? 1 : 0;
        status_ = "Сервер: игроков " + std::to_string(count) + "/" + std::to_string(NET_MAX_PLAYERS) + ", порт " +
                  std::to_string(sock_.localPort());
    }

    if (local && now - lastSend_ >= SEND_INTERVAL) {
        lastSend_ = now;
        CarNetState s = *local;
        s.time = (float)(now - startTime_);
        s.ping = (uint16_t)std::min(ping_, 65535);
        if (mode_ == CLIENT) send(server_, STATE, (uint8_t)localId_, &s, sizeof(s));
        else
            for (int i = 1; i < NET_MAX_PLAYERS; i++)
                if (players[i].active) send(players[i].addr, STATE, 0, &s, sizeof(s));
    }
}

bool NetSession::sample(int id, double now, CarNetState& out) const {
    if (id < 0 || id >= NET_MAX_PLAYERS) return false;
    const RemotePlayer& p = players[id];
    if (!p.active || p.snaps.empty() || !p.haveOffset) return false;
    double t = now - p.clockOffset - INTERP_DELAY;  // in sender time
    const auto& sn = p.snaps;
    if (t <= sn.front().senderTime) { out = sn.front().s; return true; }
    for (size_t i = 1; i < sn.size(); i++) {
        if (t <= sn[i].senderTime) {
            const CarNetState& a = sn[i - 1].s;
            const CarNetState& b = sn[i].s;
            double span = sn[i].senderTime - sn[i - 1].senderTime;
            float f = span > 1e-6 ? (float)((t - sn[i - 1].senderTime) / span) : 1.0f;
            // Hermite interpolation of position using the velocities.
            float T = (float)span;
            float f2 = f * f, f3 = f2 * f;
            float h00 = 2 * f3 - 3 * f2 + 1, h10 = f3 - 2 * f2 + f, h01 = -2 * f3 + 3 * f2, h11 = f3 - f2;
            out = b;
            for (int k = 0; k < 3; k++) {
                out.pos[k] = h00 * a.pos[k] + h10 * T * a.vel[k] + h01 * b.pos[k] + h11 * T * b.vel[k];
                out.vel[k] = lerpf(a.vel[k], b.vel[k], f);
            }
            Quat qa = netUnpackRot(a), qb = netUnpackRot(b);
            if (qa.x * qb.x + qa.y * qb.y + qa.z * qb.z + qa.w * qb.w < 0) qb = Quat{-qb.x, -qb.y, -qb.z, -qb.w};
            Quat q = normalize(Quat{lerpf(qa.x, qb.x, f), lerpf(qa.y, qb.y, f), lerpf(qa.z, qb.z, f), lerpf(qa.w, qb.w, f)});
            netPackRot(out, q);
            out.steer = lerpf(a.steer, b.steer, f);
            for (int k = 0; k < 4; k++) out.sus[k] = (uint8_t)std::lround(lerpf(a.sus[k], b.sus[k], f));
            out.rpm = (uint16_t)std::lround(lerpf(a.rpm, b.rpm, f));
            return true;
        }
    }
    // Past the newest snapshot: extrapolate for up to 0.3 s.
    out = sn.back().s;
    float ex = (float)std::min(t - sn.back().senderTime, 0.3);
    for (int k = 0; k < 3; k++) out.pos[k] += out.vel[k] * ex;
    return true;
}
