#include "socket.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef int socklen_t;
#define CLOSESOCK closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <errno.h>
#define CLOSESOCK ::close
#endif

bool netInit() {
#ifdef _WIN32
    WSADATA d;
    return WSAStartup(MAKEWORD(2, 2), &d) == 0;
#else
    return true;
#endif
}

void netShutdown() {
#ifdef _WIN32
    WSACleanup();
#endif
}

bool netParseAddr(const std::string& text, uint16_t defaultPort, NetAddr& out) {
    std::string host = text, port;
    size_t colon = text.rfind(':');
    if (colon != std::string::npos) {
        host = text.substr(0, colon);
        port = text.substr(colon + 1);
    }
    while (!host.empty() && host.back() == ' ') host.pop_back();
    while (!host.empty() && host.front() == ' ') host.erase(host.begin());
    if (host.empty()) return false;
    out.port = port.empty() ? defaultPort : (uint16_t)atoi(port.c_str());
    if (out.port == 0) return false;
    in_addr a;
    if (inet_pton(AF_INET, host.c_str(), &a) == 1) {
        out.ip = ntohl(a.s_addr);
        return true;
    }
    addrinfo hints = {}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) return false;
    out.ip = ntohl(((sockaddr_in*)res->ai_addr)->sin_addr.s_addr);
    freeaddrinfo(res);
    return true;
}

std::string netAddrToString(const NetAddr& a, bool withPort) {
    char b[32];
    if (withPort)
        snprintf(b, sizeof(b), "%u.%u.%u.%u:%u", (a.ip >> 24) & 255, (a.ip >> 16) & 255, (a.ip >> 8) & 255, a.ip & 255, a.port);
    else
        snprintf(b, sizeof(b), "%u.%u.%u.%u", (a.ip >> 24) & 255, (a.ip >> 16) & 255, (a.ip >> 8) & 255, a.ip & 255);
    return b;
}

std::vector<std::string> netLocalAddresses() {
    std::vector<std::string> out;
    char name[256] = {};
    if (gethostname(name, sizeof(name) - 1) != 0) return out;
    addrinfo hints = {}, *res = nullptr;
    hints.ai_family = AF_INET;
    if (getaddrinfo(name, nullptr, &hints, &res) != 0) return out;
    for (addrinfo* p = res; p; p = p->ai_next) {
        NetAddr a;
        a.ip = ntohl(((sockaddr_in*)p->ai_addr)->sin_addr.s_addr);
        std::string s = netAddrToString(a, false);
        if ((a.ip >> 24) == 127) continue;
        bool dup = false;
        for (auto& e : out) dup |= e == s;
        if (!dup) out.push_back(s);
    }
    freeaddrinfo(res);
    return out;
}

bool UdpSocket::open(uint16_t port) {
    close();
    intptr_t s = (intptr_t)socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
    if ((SOCKET)s == INVALID_SOCKET) return false;
#else
    if (s < 0) return false;
#endif
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(port);
    if (bind(s, (sockaddr*)&a, sizeof(a)) != 0) {
        CLOSESOCK(s);
        return false;
    }
#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket((SOCKET)s, FIONBIO, &nb);
    // Don't report ICMP "port unreachable" as a socket error on later reads.
    BOOL bNewBehavior = FALSE;
    DWORD ret = 0;
    WSAIoctl((SOCKET)s, _WSAIOW(IOC_VENDOR, 12), &bNewBehavior, sizeof(bNewBehavior), nullptr, 0, &ret, nullptr, nullptr);
#else
    fcntl((int)s, F_SETFL, fcntl((int)s, F_GETFL, 0) | O_NONBLOCK);
#endif
    socklen_t len = sizeof(a);
    getsockname(s, (sockaddr*)&a, &len);
    port_ = ntohs(a.sin_port);
    handle_ = s;
    return true;
}

void UdpSocket::close() {
    if (handle_ != INVALID) CLOSESOCK(handle_);
    handle_ = INVALID;
}

bool UdpSocket::send(const NetAddr& to, const void* data, int size) {
    if (handle_ == INVALID) return false;
    sockaddr_in a = {};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(to.ip);
    a.sin_port = htons(to.port);
    return sendto(handle_, (const char*)data, size, 0, (sockaddr*)&a, sizeof(a)) == size;
}

int UdpSocket::receive(NetAddr& from, void* buf, int cap) {
    if (handle_ == INVALID) return -1;
    sockaddr_in a = {};
    socklen_t len = sizeof(a);
    int n = (int)recvfrom(handle_, (char*)buf, cap, 0, (sockaddr*)&a, &len);
    if (n < 0) {
#ifdef _WIN32
        int e = WSAGetLastError();
        if (e == WSAEWOULDBLOCK || e == WSAECONNRESET || e == WSAEMSGSIZE) return 0;
#else
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ECONNREFUSED) return 0;
#endif
        return -1;
    }
    from.ip = ntohl(a.sin_addr.s_addr);
    from.port = ntohs(a.sin_port);
    return n;
}
