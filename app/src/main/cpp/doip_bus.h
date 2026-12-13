// DoIP (ISO 13400-2, diagnostics over Ethernet) as an OPIS bus. Newer VW Group cars (MEB, MQB evo, MLB evo ...)
// reach every unit through the gateway's DoIP entity on TCP port 13400: an ENET cable (OBD pins 3/11/12/13 and the
// activation line) with a USB Ethernet adapter, or a Wi-Fi bridge to that cable. The byte stream (the TCP
// connection) is opened by the app; this class speaks DoIP over it at message level, so no ISO-TP is involved:
//   routing activation (0x0005 -> 0x0006 code 0x10) once, then for each request a diagnostic message 0x8001
//   (tester -> unit), the gateway's acknowledgement 0x8002 (or 0x8003 with the reason it refused), and the unit's
//   answers as 0x8001 (unit -> tester). Alive-check requests (0x0007) are answered while waiting.
// Units are addressed by their DoIP logical address; the data packs carry it as one more id, D0000000 | address.
#pragma once
#include "engine/bus.h"
#include "engine/doip.h"
#include "op2_bus.h"          // UsbPipe
#include <deque>
#include <string>

namespace opis {


class DoipBus : public Bus {
    UsbPipe io;
    std::vector<uint8_t> buf;                               // bytes received, not yet a whole message
    std::deque<std::vector<uint8_t>> q;                     // answers of the current unit that came early
    uint16_t ecu = 0;
    bool active = false;

    bool writeMsg(uint16_t type, const std::vector<uint8_t> &payload) {
        std::vector<uint8_t> f = doip::frame(type, payload);
        if (io.write(f.data(), (int)f.size()) < (int)f.size()) { error("[DoIP] the connection to the vehicle was lost"); active = false; return false; }
        return true;
    }
    // Next message within tmo; alive checks are answered here. False on timeout or a lost connection.
    bool readMsg(uint16_t &type, std::vector<uint8_t> &payload, unsigned tmo) {
        uint32_t t0 = nowMs();
        for (;;) {
            bool broken;
            if (doip::take(buf, type, payload, broken)) {
                if (type == doip::ALIVE_REQ) { writeMsg(doip::ALIVE_RESP, {(uint8_t)(tester >> 8), (uint8_t)tester}); continue; }
                return true;
            }
            if (broken) error("[DoIP] the vehicle sent a damaged message");
            if (nowMs() - t0 >= tmo) return false;
            uint8_t b[4096]; int n = io.read(b, sizeof b, (int)std::min<uint32_t>(100, tmo));
            if (n < 0) { error("[DoIP] the connection to the vehicle was lost"); active = false; return false; }
            buf.insert(buf.end(), b, b + n);
        }
    }

public:
    uint16_t tester = 0x0E80;                               // the tester's logical address (from the data pack)
    std::string gatewayAddress;                             // the gateway's logical address as the activation gave it
    explicit DoipBus(const UsbPipe &pipe) : io(pipe) { fast = false; }

    bool reaches(uint32_t tx) const override { return isDoip(tx); }

    bool open() override {
        buf.clear(); q.clear(); active = false;
        // routing activation: tester address, type 0x00 (default), 4 reserved bytes
        if (!writeMsg(doip::RA_REQ, {(uint8_t)(tester >> 8), (uint8_t)tester, 0x00, 0, 0, 0, 0})) return false;
        uint16_t type; std::vector<uint8_t> p; uint32_t t0 = nowMs();
        while (nowMs() - t0 < 3000) {
            if (!readMsg(type, p, 3000)) break;
            if (type == doip::NACK) { error("[DoIP] the vehicle refused the request (header NACK " + std::to_string(p.empty() ? -1 : p[0]) + ")"); return false; }
            if (type != doip::RA_RESP || p.size() < 5) continue;
            char g[8]; snprintf(g, sizeof g, "%04X", (unsigned)(p[2] << 8 | p[3])); gatewayAddress = g;
            entityId = DOIP_MARK | (uint32_t)(p[2] << 8 | p[3]);
            if (p[4] == 0x10) { active = true; return true; }
            error("[DoIP] the vehicle did not open diagnostics: " + doip::activationText(p[4])); return false;
        }
        error("[DoIP] no answer to the routing activation. Is the ignition on and the Ethernet cable's activation line connected?");
        return false;
    }
    void close() override { active = false; buf.clear(); q.clear(); }
    bool target(uint32_t tx, uint32_t rx, int linkKind = LINK_CAN) override {
        txId = tx; rxId = rx; kind = linkKind;
        if (!isDoip(tx)) return false;                      // not a DoIP address: this unit is not reached this way
        if ((uint16_t)tx != ecu) q.clear();
        ecu = (uint16_t)tx;
        return active;
    }
    bool sendRaw(const std::vector<uint8_t> &p) override {
        q.clear();
        if (!active || p.empty()) return false;
        std::vector<uint8_t> m = {(uint8_t)(tester >> 8), (uint8_t)tester, (uint8_t)(ecu >> 8), (uint8_t)ecu};
        m.insert(m.end(), p.begin(), p.end());
        if (!writeMsg(doip::DIAG, m)) return false;
        // the gateway confirms (0x8002) or refuses (0x8003) the request before the unit answers
        uint16_t type; std::vector<uint8_t> r; uint32_t t0 = nowMs();
        while (nowMs() - t0 < 2000) {
            if (!readMsg(type, r, 2000)) break;
            if (type == doip::DIAG_ACK) return true;
            if (type == doip::DIAG_NACK) { error("[DoIP] the gateway did not pass the request on: " + doip::nackText(r.size() > 4 ? r[4] : 0xFF)); return false; }
            if (type == doip::DIAG && r.size() > 4 && (uint16_t)(r[0] << 8 | r[1]) == ecu) q.emplace_back(r.begin() + 4, r.end());   // answer before the ack
        }
        error("[DoIP] the gateway did not confirm the request");
        return false;
    }
    bool recvRaw(std::vector<uint8_t> &out, unsigned timeoutMs) override {
        if (!q.empty()) { out = q.front(); q.pop_front(); return true; }
        uint16_t type; std::vector<uint8_t> r; uint32_t t0 = nowMs();
        while (nowMs() - t0 < timeoutMs) {
            if (!readMsg(type, r, timeoutMs - (nowMs() - t0))) return false;
            if (type == doip::DIAG && r.size() > 4 && (uint16_t)(r[0] << 8 | r[1]) == ecu) { out.assign(r.begin() + 4, r.end()); return true; }
        }
        return false;
    }
};

} // namespace opis
