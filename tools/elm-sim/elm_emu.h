// An ELM327 emulator in front of any OPIS Bus (normally the simulated vehicle). It speaks the adapter's text
// protocol the way a real ELM327 v1.5 does: echo until ATE0, spaces until ATS0, "\r>" prompt, NO DATA, "?" for
// unknown commands and for CAN requests longer than 7 bytes, multi-frame replies as a 3-digit length line plus
// "0:", "1:" … lines, "BUS INIT: OK / ...ERROR" for K-line wake-ups.
// Used by tools/elm-sim (a Wi-Fi ELM327 on a PC, to test the app's ELM path without hardware).
#pragma once
#include "engine/bus.h"

#include <algorithm>
#include <functional>
#include <cstring>
#include <string>

namespace opis {

class ElmEmu {
    Bus &veh;                                  // what answers the requests
    std::string in, out;
    bool echo = true, spaces = true, headers = false;
    int proto = 0;
    uint32_t sh = 0x7DF, cp = 0x18, cra = 0;
    uint8_t kh[3] = {0x81, 0x10, 0xF1};

    static std::string up(std::string s) { std::string o; for (char c : s) if (c != ' ') o += (char)toupper((unsigned char)c); return o; }
    static std::string hx(uint32_t v, int d) { char b[16]; snprintf(b, sizeof b, "%0*X", d, v); return b; }
    std::string hexline(const uint8_t *d, size_t n) const {
        std::string s; for (size_t i = 0; i < n; i++) { if (i && spaces) s += ' '; s += hx(d[i], 2); } return s;
    }

public:
    bool pendingFirst = false;                 // test option: answer "7F xx 78" before the real reply
    bool pendingLate = false;                  // test option (seen on a BLE "ELM327 v1.5" clone, 2026-12-13): answer only
                                               // "7F xx 78"; the real reply comes out with the next request's answer
    std::vector<std::vector<uint8_t>> held;    // pendingLate: the reply still to come
    bool ignoreSpacesOff = false;              // test option: a clone that keeps spaces after ATS0
    bool clone = false;                        // test option: a cheap clone without ATFCSH / ATCRA
    bool stnChip = false;                      // test option: an OBDLink (STN) that knows STI and STPX
    bool fcUserBroken = false;                 // test option: a "v1.5" clone that says OK to ATFCSM1 but then sends no
                                               // flow control: multi-frame answers stop after the first frame
    int fcsm = 0;
    std::function<uint32_t(uint32_t)> replyId;   // without ATCRA a real adapter shows every answer: the id the unit answers on

    explicit ElmEmu(Bus &v) : veh(v) {}

    // The adapter side of the byte link.
    int write(const uint8_t *d, int n) {
        for (int i = 0; i < n; i++) {
            char c = (char)d[i];
            if (c == '\r') { std::string line = in; in.clear(); handle(line); }
            else if (c != '\n') in += c;
        }
        return n;
    }
    int read(uint8_t *buf, int max, int) {
        int n = std::min<int>(max, (int)out.size());
        memcpy(buf, out.data(), n); out.erase(0, n); return n;
    }

private:
    void reply(const std::string &line, const std::string &text) {
        if (echo) out += line + "\r";
        out += text + "\r\r>";
    }

    void handle(const std::string &raw) {
        std::string l = up(raw);
        if (l.empty()) { out += ">"; return; }
        if (l.rfind("AT", 0) == 0) return at(raw, l.substr(2));
        if (l == "STI") return reply(raw, stnChip ? "STN1110 v4.2.0" : "?");
        if (l.rfind("STPX", 0) == 0) {                                   // STPX h:7E0,d:<hex>,r:1
            if (!stnChip) return reply(raw, "?");
            size_t d = l.find("D:"); if (d == std::string::npos) return reply(raw, "?");
            std::string data = l.substr(d + 2); data = data.substr(0, data.find(','));
            return request(raw, data, true);
        }
        request(raw, l, false);
    }

    void request(const std::string &raw, const std::string &l, bool longOk) {
        // a request in hex
        for (char c : l) if (!isxdigit((unsigned char)c)) return reply(raw, "?");
        if (l.size() % 2) return reply(raw, "?");
        std::vector<uint8_t> rq; for (size_t i = 0; i < l.size(); i += 2) rq.push_back((uint8_t)strtol(l.substr(i, 2).c_str(), nullptr, 16));
        bool can = proto >= 6 && proto <= 9, kline = proto == 4 || proto == 5;
        if (!can && !kline) return reply(raw, "NO DATA");
        if (can && rq.size() > 7 && !longOk) return reply(raw, "?");
        if (can) {
            bool ext = proto == 7 || proto == 9;
            uint32_t tx = ext ? (cp << 24 | sh) : sh;
            veh.target(tx, cra ? cra : replyId ? replyId(tx) : 0, LINK_CAN);
        } else veh.target(kh[1], kh[2], LINK_KLINE);
        std::vector<std::vector<uint8_t>> got; std::vector<uint8_t> r;
        if (veh.send(rq)) while (veh.recv(r, 200)) got.push_back(r);
        std::vector<std::vector<uint8_t>> late; late.swap(held);
        if (pendingLate && rq[0] != 0x3E && !got.empty()) { held = got; got = {{0x7F, rq[0], 0x78}}; }
        got.insert(got.begin(), late.begin(), late.end());
        if (got.empty()) return reply(raw, "NO DATA");
        std::string text;
        if (pendingFirst && rq[0] != 0x3E) text += hexline(std::vector<uint8_t>{0x7F, rq[0], 0x78}.data(), 3) + "\r";
        for (auto &m : got) {
            if (!text.empty() && text.back() != '\r') text += "\r";
            if (kline || m.size() <= 7) { text += hexline(m.data(), m.size()); continue; }
            text += hx((uint32_t)m.size(), 3);                        // multi-frame: length, then indexed lines
            size_t off = 0; int idx = 0;
            while (off < m.size()) {
                size_t n = std::min<size_t>(idx == 0 ? 6 : 7, m.size() - off);
                text += "\r" + hx(idx & 0xF, 1) + ":" + (spaces ? " " : "") + hexline(&m[off], n);
                off += n; idx++;
                if (fcUserBroken && fcsm == 1) break;                  // no flow control went out: nothing more comes
            }
        }
        reply(raw, text);
    }

    void at(const std::string &raw, const std::string &c) {
        auto arg = [&](size_t n) { return c.substr(n); };
        if (c.rfind("FCSM", 0) == 0 && !clone) { fcsm = (int)strtol(arg(4).c_str(), nullptr, 10); return reply(raw, "OK"); }
        if (c == "Z") { echo = true; spaces = true; headers = false; proto = 0; fcsm = 0; return reply(raw, "\rELM327 v1.5"); }
        if (c == "I") return reply(raw, "ELM327 v1.5");
        if (c == "E0" || c == "E1") { echo = c == "E1"; return reply(raw, "OK"); }
        if (c == "S0" || c == "S1") { if (!ignoreSpacesOff) spaces = c == "S1"; return reply(raw, "OK"); }
        if (c == "H0" || c == "H1") { headers = c == "H1"; return reply(raw, "OK"); }
        if (c.rfind("SP", 0) == 0 && c.size() == 3) { proto = (int)strtol(arg(2).c_str(), nullptr, 16); return reply(raw, "OK"); }
        if (c.rfind("SH", 0) == 0) {
            std::string h = arg(2);
            if (proto == 4 || proto == 5 || h.size() == 6) {
                if (h.size() == 6 && (proto == 4 || proto == 5)) for (int i = 0; i < 3; i++) kh[i] = (uint8_t)strtol(h.substr(i * 2, 2).c_str(), nullptr, 16);
                else sh = (uint32_t)strtoul(h.c_str(), nullptr, 16);
            } else sh = (uint32_t)strtoul(h.c_str(), nullptr, 16);
            return reply(raw, "OK");
        }
        if (c.rfind("CP", 0) == 0) { cp = (uint32_t)strtoul(arg(2).c_str(), nullptr, 16); return reply(raw, "OK"); }
        if (c.rfind("CRA", 0) == 0) { if (clone) return reply(raw, "?"); cra = (uint32_t)strtoul(arg(3).c_str(), nullptr, 16); return reply(raw, "OK"); }
        if (c == "FI" || c == "SI") {
            veh.target(kh[1], kh[2], LINK_KLINE);
            std::vector<uint8_t> r; bool alive = veh.send({0x3E, 0x00}) && veh.recv(r, 200);
            return reply(raw, alive ? "BUS INIT: OK" : "BUS INIT: ...ERROR");
        }
        if (clone && (c.rfind("FCS", 0) == 0 || c.rfind("CRA", 0) == 0)) return reply(raw, "?");
        for (const char *okc : {"L0", "L1", "AT0", "AT1", "AT2", "CAF0", "CAF1", "FCSD", "FCSM", "FCSH", "WM", "IIA", "SW", "ST", "PC", "D"})
            if (c.rfind(okc, 0) == 0) return reply(raw, "OK");
        reply(raw, "?");
    }
};

} // namespace opis
