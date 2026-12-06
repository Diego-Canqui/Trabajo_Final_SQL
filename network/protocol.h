#pragma once

#include "../execution_engine/engine_interface.h"
#include "socket_compat.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace network {

constexpr std::size_t kMaxFrameSize = 64u * 1024u * 1024u; // 64 MiB

enum class RecvStatus {
    Ok,
    Closed,
    Error
};

// Envia exactamente `length` bytes manejando envios parciales e interrupciones EINTR.
bool sendAll(SocketHandle sock, const void* data, std::size_t length);

// Recibe exactamente `length` bytes.
// Si `outBytesRead` no es null, almacena cuantos bytes se leyeron antes de cerrar/fallar.
RecvStatus recvAll(SocketHandle sock, void* data, std::size_t length,
                   std::size_t* outBytesRead = nullptr);

// Framing TCP basado en prefijo de longitud de 4 bytes (uint32_t en network byte order).
bool sendFrame(SocketHandle sock, const std::string& payload);
RecvStatus recvFrame(SocketHandle sock, std::string& payload,
                     std::size_t maxPayloadBytes = kMaxFrameSize);

// Serializacion / deserializacion de mensajes del protocolo SQL.
std::string encodeQueryRequest(const std::string& sql);
bool decodeQueryRequest(const std::string& payload, std::string& outSql);

std::string encodeQueryResponse(const engine::QueryResult& result);
bool decodeQueryResponse(const std::string& payload, engine::QueryResult& outResult);

// Helpers de alto nivel sobre socket.
bool sendQueryRequest(SocketHandle sock, const std::string& sql);
RecvStatus recvQueryRequest(SocketHandle sock, std::string& outSql);

bool sendQueryResponse(SocketHandle sock, const engine::QueryResult& result);
RecvStatus recvQueryResponse(SocketHandle sock, engine::QueryResult& outResult);

} // namespace network
