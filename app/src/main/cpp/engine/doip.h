// DoIP (ISO 13400-2) message framing: the 8-byte header (version, its inverse, payload type, length) and the payload
// types OPIS uses. Shared by the DoIP bus and the simulated car's DoIP entity.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace opis {

namespace doip {
enum : uint16_t { NACK = 0x0000, VID_REQ = 0x0001, VID_RESP = 0x0004, RA_REQ = 0x0005, RA_RESP = 0x0006, ALIVE_REQ = 0x0007,
                  ALIVE_RESP = 0x0008, DIAG = 0x8001, DIAG_ACK = 0x8002, DIAG_NACK = 0x8003 };
inline std::vector<uint8_t> frame(uint16_t type, const std::vector<uint8_t> &payload, uint8_t ver = 0x02) {
    std::vector<uint8_t> f = {ver, (uint8_t)~ver, (uint8_t)(type >> 8), (uint8_t)type};
    uint32_t n = (uint32_t)payload.size();
    f.push_back((uint8_t)(n >> 24)); f.push_back((uint8_t)(n >> 16)); f.push_back((uint8_t)(n >> 8)); f.push_back((uint8_t)n);
    f.insert(f.end(), payload.begin(), payload.end());
    return f;
}
// Takes one whole message off the front of buf: true with its type and payload, false when it is not complete yet.
// A broken header (version byte and its inverse do not match) clears the buffer: the stream cannot be resynchronized.
inline bool take(std::vector<uint8_t> &buf, uint16_t &type, std::vector<uint8_t> &payload, bool &broken) {
    broken = false;
    if (buf.size() < 8) return false;
    if ((uint8_t)(buf[0] ^ buf[1]) != 0xFF) { broken = true; buf.clear(); return false; }
    uint32_t n = (uint32_t)buf[4] << 24 | (uint32_t)buf[5] << 16 | (uint32_t)buf[6] << 8 | buf[7];
    if (n > 0x400000) { broken = true; buf.clear(); return false; }
    if (buf.size() < 8 + (size_t)n) return false;
    type = (uint16_t)(buf[2] << 8 | buf[3]);
    payload.assign(buf.begin() + 8, buf.begin() + 8 + n);
    buf.erase(buf.begin(), buf.begin() + 8 + n);
    return true;
}
inline std::string nackText(uint8_t c) {
    switch (c) {
    case 0x02: return "unknown source address"; case 0x03: return "unknown target address (no such unit on this car)";
    case 0x04: return "message too large"; case 0x05: return "out of memory"; case 0x06: return "target unit not reachable";
    case 0x07: return "unknown network"; case 0x08: return "transport protocol error";
    default: { char b[24]; snprintf(b, sizeof b, "code 0x%02X", c); return b; } }
}
inline std::string activationText(uint8_t c) {
    switch (c) {
    case 0x00: return "unknown tester address"; case 0x01: return "all connections in use"; case 0x02: return "another tester is connected";
    case 0x03: return "this tester is already connected"; case 0x04: return "authentication missing"; case 0x05: return "confirmation refused";
    case 0x06: return "unsupported activation type"; case 0x07: return "TLS connection required";
    case 0x10: return "accepted"; case 0x11: return "accepted, confirmation pending";
    default: { char b[24]; snprintf(b, sizeof b, "code 0x%02X", c); return b; } }
}
} // namespace doip

} // namespace opis
