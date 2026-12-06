#include "protocol.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

namespace network {
namespace {

constexpr std::uint8_t kMsgQueryRequest = 0x01;
constexpr std::uint8_t kMsgQueryResponse = 0x02;

void appendUInt8(std::string& out, std::uint8_t value) {
    out.push_back(static_cast<char>(value));
}

void appendUInt32(std::string& out, std::uint32_t value) {
    std::uint32_t net = htonl(value);
    out.append(reinterpret_cast<const char*>(&net), sizeof(net));
}

void appendUInt64(std::string& out, std::uint64_t value) {
    for (int shift = 56; shift >= 0; shift -= 8) {
        out.push_back(static_cast<char>((value >> shift) & 0xFFu));
    }
}

void appendDouble(std::string& out, double value) {
    std::uint64_t bits = 0;
    static_assert(sizeof(double) == sizeof(std::uint64_t), "double must be 64-bit");
    std::memcpy(&bits, &value, sizeof(bits));
    appendUInt64(out, bits);
}

bool appendString(std::string& out, const std::string& str) {
    if (str.size() > std::numeric_limits<std::uint32_t>::max()) {
        return false;
    }
    appendUInt32(out, static_cast<std::uint32_t>(str.size()));
    out.append(str);
    return true;
}

class ByteReader {
public:
    explicit ByteReader(const std::string& buf) : data_(buf) {}

    bool readUInt8(std::uint8_t& out) {
        if (offset_ + 1 > data_.size()) {
            return false;
        }
        out = static_cast<std::uint8_t>(data_[offset_]);
        offset_ += 1;
        return true;
    }

    bool readUInt32(std::uint32_t& out) {
        if (offset_ + sizeof(std::uint32_t) > data_.size()) {
            return false;
        }
        std::uint32_t net = 0;
        std::memcpy(&net, data_.data() + offset_, sizeof(net));
        offset_ += sizeof(net);
        out = ntohl(net);
        return true;
    }

    bool readUInt64(std::uint64_t& out) {
        if (offset_ + sizeof(std::uint64_t) > data_.size()) {
            return false;
        }
        std::uint64_t value = 0;
        for (int i = 0; i < 8; ++i) {
            value = (value << 8) | static_cast<std::uint8_t>(data_[offset_ + i]);
        }
        offset_ += sizeof(std::uint64_t);
        out = value;
        return true;
    }

    bool readDouble(double& out) {
        std::uint64_t bits = 0;
        if (!readUInt64(bits)) {
            return false;
        }
        std::memcpy(&out, &bits, sizeof(out));
        return true;
    }

    bool readString(std::string& out) {
        std::uint32_t len = 0;
        if (!readUInt32(len)) {
            return false;
        }
        if (offset_ + len > data_.size()) {
            return false;
        }
        out.assign(data_.data() + offset_, len);
        offset_ += len;
        return true;
    }

    bool atEnd() const {
        return offset_ == data_.size();
    }

private:
    const std::string& data_;
    std::size_t offset_ = 0;
};

} // namespace

bool sendAll(SocketHandle sock, const void* data, std::size_t length) {
    if (sock == kInvalidSocket) {
        return false;
    }
    const char* ptr = static_cast<const char*>(data);
    std::size_t sentTotal = 0;
    while (sentTotal < length) {
        std::size_t chunk = std::min<std::size_t>(length - sentTotal, 1024u * 1024u);
        long long n = rawSend(sock, ptr + sentTotal, chunk);
        if (n < 0) {
            if (isInterrupted()) {
                continue;
            }
            return false;
        }
        if (n == 0) {
            return false;
        }
        sentTotal += static_cast<std::size_t>(n);
    }
    return true;
}

RecvStatus recvAll(SocketHandle sock, void* data, std::size_t length,
                   std::size_t* outBytesRead) {
    if (outBytesRead) {
        *outBytesRead = 0;
    }
    if (sock == kInvalidSocket) {
        return RecvStatus::Error;
    }
    char* ptr = static_cast<char*>(data);
    std::size_t receivedTotal = 0;
    while (receivedTotal < length) {
        std::size_t chunk = std::min<std::size_t>(length - receivedTotal, 1024u * 1024u);
        long long n = rawRecv(sock, ptr + receivedTotal, chunk);
        if (n < 0) {
            if (isInterrupted()) {
                continue;
            }
            if (outBytesRead) {
                *outBytesRead = receivedTotal;
            }
            return RecvStatus::Error;
        }
        if (n == 0) {
            if (outBytesRead) {
                *outBytesRead = receivedTotal;
            }
            return receivedTotal == 0 ? RecvStatus::Closed : RecvStatus::Error;
        }
        receivedTotal += static_cast<std::size_t>(n);
    }
    if (outBytesRead) {
        *outBytesRead = receivedTotal;
    }
    return RecvStatus::Ok;
}

bool sendFrame(SocketHandle sock, const std::string& payload) {
    if (payload.size() > kMaxFrameSize) {
        return false;
    }
    std::uint32_t netLen = htonl(static_cast<std::uint32_t>(payload.size()));
    if (!sendAll(sock, &netLen, sizeof(netLen))) {
        return false;
    }
    if (payload.empty()) {
        return true;
    }
    return sendAll(sock, payload.data(), payload.size());
}

RecvStatus recvFrame(SocketHandle sock, std::string& payload,
                     std::size_t maxPayloadBytes) {
    payload.clear();
    std::uint32_t netLen = 0;
    std::size_t headerBytes = 0;
    RecvStatus headerStatus = recvAll(sock, &netLen, sizeof(netLen), &headerBytes);
    if (headerStatus != RecvStatus::Ok) {
        return headerStatus;
    }

    std::uint32_t len = ntohl(netLen);
    if (len > maxPayloadBytes) {
        return RecvStatus::Error;
    }
    if (len == 0) {
        return RecvStatus::Ok;
    }

    payload.resize(len);
    RecvStatus bodyStatus = recvAll(sock, &payload[0], len);
    if (bodyStatus != RecvStatus::Ok) {
        payload.clear();
        return RecvStatus::Error;
    }
    return RecvStatus::Ok;
}

std::string encodeQueryRequest(const std::string& sql) {
    std::string out;
    out.reserve(1 + sizeof(std::uint32_t) + sql.size());
    appendUInt8(out, kMsgQueryRequest);
    appendString(out, sql);
    return out;
}

bool decodeQueryRequest(const std::string& payload, std::string& outSql) {
    ByteReader reader(payload);
    std::uint8_t msgType = 0;
    if (!reader.readUInt8(msgType) || msgType != kMsgQueryRequest) {
        return false;
    }
    if (!reader.readString(outSql)) {
        return false;
    }
    return reader.atEnd();
}

std::string encodeQueryResponse(const engine::QueryResult& result) {
    std::string out;
    out.reserve(64);
    appendUInt8(out, kMsgQueryResponse);
    appendUInt8(out, result.ok ? 1 : 0);
    appendDouble(out, result.elapsedMs);

    if (!result.ok) {
        appendString(out, result.errorStage);
        appendString(out, result.errorMessage);
        return out;
    }

    appendUInt32(out, static_cast<std::uint32_t>(result.columns.size()));
    for (const auto& col : result.columns) {
        appendString(out, col);
    }

    appendUInt32(out, static_cast<std::uint32_t>(result.rows.size()));
    for (const auto& row : result.rows) {
        appendUInt32(out, static_cast<std::uint32_t>(row.size()));
        for (const auto& cell : row) {
            appendString(out, cell);
        }
    }
    return out;
}

bool decodeQueryResponse(const std::string& payload, engine::QueryResult& outResult) {
    outResult = engine::QueryResult{};
    ByteReader reader(payload);

    std::uint8_t msgType = 0;
    std::uint8_t okFlag = 0;
    if (!reader.readUInt8(msgType) || msgType != kMsgQueryResponse) {
        return false;
    }
    if (!reader.readUInt8(okFlag)) {
        return false;
    }
    if (!reader.readDouble(outResult.elapsedMs)) {
        return false;
    }

    outResult.ok = (okFlag != 0);
    if (!outResult.ok) {
        if (!reader.readString(outResult.errorStage) ||
            !reader.readString(outResult.errorMessage)) {
            return false;
        }
        return reader.atEnd();
    }

    std::uint32_t numCols = 0;
    if (!reader.readUInt32(numCols)) {
        return false;
    }
    outResult.columns.resize(numCols);
    for (std::uint32_t i = 0; i < numCols; ++i) {
        if (!reader.readString(outResult.columns[i])) {
            return false;
        }
    }

    std::uint32_t numRows = 0;
    if (!reader.readUInt32(numRows)) {
        return false;
    }
    outResult.rows.resize(numRows);
    for (std::uint32_t r = 0; r < numRows; ++r) {
        std::uint32_t rowLen = 0;
        if (!reader.readUInt32(rowLen)) {
            return false;
        }
        outResult.rows[r].resize(rowLen);
        for (std::uint32_t c = 0; c < rowLen; ++c) {
            if (!reader.readString(outResult.rows[r][c])) {
                return false;
            }
        }
    }

    return reader.atEnd();
}

bool sendQueryRequest(SocketHandle sock, const std::string& sql) {
    return sendFrame(sock, encodeQueryRequest(sql));
}

RecvStatus recvQueryRequest(SocketHandle sock, std::string& outSql) {
    std::string payload;
    RecvStatus status = recvFrame(sock, payload);
    if (status != RecvStatus::Ok) {
        return status;
    }
    if (!decodeQueryRequest(payload, outSql)) {
        return RecvStatus::Error;
    }
    return RecvStatus::Ok;
}

bool sendQueryResponse(SocketHandle sock, const engine::QueryResult& result) {
    return sendFrame(sock, encodeQueryResponse(result));
}

RecvStatus recvQueryResponse(SocketHandle sock, engine::QueryResult& outResult) {
    std::string payload;
    RecvStatus status = recvFrame(sock, payload);
    if (status != RecvStatus::Ok) {
        return status;
    }
    if (!decodeQueryResponse(payload, outResult)) {
        return RecvStatus::Error;
    }
    return RecvStatus::Ok;
}

} // namespace network
