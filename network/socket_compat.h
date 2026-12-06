#pragma once

#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace network {

#ifdef _WIN32
using SocketHandle = SOCKET;
constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
#else
using SocketHandle = int;
constexpr SocketHandle kInvalidSocket = -1;
#endif

inline void ensureNetworkInit() {
    static std::once_flag initFlag;
    std::call_once(initFlag, []() {
#ifdef _WIN32
        WSADATA wsaData{};
        if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
            throw std::runtime_error("WSAStartup failed");
        }
#else
        // Ignorar SIGPIPE evita que un cliente desconectado abruptamente mate al servidor
        std::signal(SIGPIPE, SIG_IGN);
#endif
    });
}

inline void closeSocket(SocketHandle sock) {
    if (sock == kInvalidSocket) {
        return;
    }
#ifdef _WIN32
    closesocket(sock);
#else
    close(sock);
#endif
}

inline void shutdownSocket(SocketHandle sock) {
    if (sock == kInvalidSocket) {
        return;
    }
#ifdef _WIN32
    shutdown(sock, SD_BOTH);
#else
    shutdown(sock, SHUT_RDWR);
#endif
}

inline bool isInterrupted() {
#ifdef _WIN32
    return WSAGetLastError() == WSAEINTR;
#else
    return errno == EINTR;
#endif
}

inline std::string lastSocketErrorString() {
#ifdef _WIN32
    int err = WSAGetLastError();
    return "WSA error " + std::to_string(err);
#else
    return std::strerror(errno);
#endif
}

inline long long rawSend(SocketHandle sock, const char* buf, std::size_t len) {
#ifdef _WIN32
    return static_cast<long long>(send(sock, buf, static_cast<int>(len), 0));
#else
    return static_cast<long long>(send(sock, buf, len, 0));
#endif
}

inline long long rawRecv(SocketHandle sock, char* buf, std::size_t len) {
#ifdef _WIN32
    return static_cast<long long>(recv(sock, buf, static_cast<int>(len), 0));
#else
    return static_cast<long long>(recv(sock, buf, len, 0));
#endif
}

} // namespace network
