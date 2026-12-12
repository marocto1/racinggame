#pragma once
// Non-blocking UDP sockets (Winsock on Windows, BSD sockets elsewhere).
#include <cstdint>
#include <string>
#include <vector>

struct NetAddr {
    uint32_t ip = 0;    // host byte order
    uint16_t port = 0;  // host byte order
    bool operator==(const NetAddr& o) const { return ip == o.ip && port == o.port; }
    bool operator!=(const NetAddr& o) const { return !(*this == o); }
};

bool netInit();
void netShutdown();
// Accepts "26.12.34.56", "26.12.34.56:27015" or a host name.
bool netParseAddr(const std::string& text, uint16_t defaultPort, NetAddr& out);
std::string netAddrToString(const NetAddr& a, bool withPort = true);
// IPv4 addresses of this computer (Radmin VPN adapters use 26.x.x.x).
std::vector<std::string> netLocalAddresses();

class UdpSocket {
public:
    ~UdpSocket() { close(); }
    bool open(uint16_t port);  // 0 = any free port
    void close();
    bool isOpen() const { return handle_ != INVALID; }
    bool send(const NetAddr& to, const void* data, int size);
    // Returns bytes received, 0 if nothing is waiting, -1 on error.
    int receive(NetAddr& from, void* buffer, int capacity);
    uint16_t localPort() const { return port_; }

private:
    static constexpr intptr_t INVALID = -1;
    intptr_t handle_ = INVALID;
    uint16_t port_ = 0;
};
