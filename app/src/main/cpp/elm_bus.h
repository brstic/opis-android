// ELM327 (and compatible: vLinker, OBDLink / STN, the many clones) as an OPIS bus. The adapter does ISO-TP itself
// (CAN auto formatting), so this works at message level: set the target with AT commands, send a request as hex,
// read the reply lines up to the ">" prompt and turn them back into messages.
//
// VW Group units use non-standard id pairs (e.g. Gateway 0x710 / 0x77A, airbag 0x715 / 0x77F), so every target sets the request header
// (ATSH / ATCP) and the receive filter (ATCRA). Flow control: standard pairs (7E0 / 7E8, 18DAxxF1 / 18DAF1xx) use
// the adapter's own (ATFCSM0); only other pairs get a set flow-control header (ATFCSH + ATFCSD + ATFCSM1). Cheap
// "ELM327 v1.5" clones answer OK to ATFCSM1 but then send no flow control at all (seen on a 675SR-R: the VIN came
// back as its first 6 bytes). A long answer cut short is dropped with a warning, never used as if complete.
// K-line units: ISO 14230 fast init (ATSP5) with the header 81 <ecu> <tester>; five-baud init (ATSP4 + ATIIA).
//
// Limits of the ELM327 itself: CAN requests of at most 7 bytes (single frame) and K-line pin 7 only. A longer
// request (e.g. writing a VIN) is sent with STPX on OBDLink / STN adapters, and refused with a clear message on a
// plain ELM327 instead of being sent wrong. Clones often lack ATFCSH / ATCRA: they are probed once and skipped
// (with a warning) instead of failing every target. Some Bluetooth clones drop commands sent right after connect,
// so open() waits half a second first.
// Portable: the byte link is two functions (Bluetooth / Wi-Fi on Android, a socket or an emulator on a PC).
#pragma once
#include "engine/bus.h"
#include "op2_bus.h"          // UsbPipe
#include <deque>
#include <string>

namespace opis {

class ElmBus : public Bus {
    UsbPipe io;
    std::deque<std::vector<uint8_t>> q;                     // parsed replies of the last request
    std::string version;
    int proto = -1;                                         // current ATSP protocol
    bool stn = false;                                       // OBDLink / STN chip: STPX for long requests
    bool hasFc = true, hasCra = true;                       // flow-control header / receive filter supported
    bool cutWarned = false, tpWarned = false, busWarned = false;                                 // "a long answer was cut short" said once per connection
    std::string hdr;                                        // current CAN header as hex (for STPX)
    uint32_t curTx = 0xFFFFFFFF, curRx = 0xFFFFFFFF; int curKind = -1;

    static std::string up(std::string s) { for (auto &c : s) c = (char)toupper((unsigned char)c); return s; }
    static std::string hx(uint32_t v, int digits) { char b[16]; snprintf(b, sizeof b, "%0*X", digits, v); return b; }

public:
    std::function<void(const std::string &)> trace;         // optional: every AT exchange (session log)

    explicit ElmBus(const UsbPipe &pipe) : io(pipe) {}
    const std::string &adapterVersion() const { return version; }

    // Send one command, return everything up to the ">" prompt (without it), CR/LF kept as '\n'.
    std::string cmd(const std::string &c, unsigned tmo = 1500) {
        std::string w = c + "\r";
        if (io.write((const uint8_t *)w.data(), (int)w.size()) < (int)w.size()) { error("[ELM] write failed"); return "?"; }
        std::string out; uint8_t buf[256]; uint32_t t0 = nowMs();
        while (nowMs() - t0 < tmo) {
            int n = io.read(buf, sizeof buf, 100);
            if (n < 0) { error("[ELM] connection lost"); return "?"; }
            for (int i = 0; i < n; i++) {
                char ch = (char)buf[i];
                if (ch == '>') { if (trace) trace("ELM " + c + " -> " + flat(out)); return out; }
                if (ch == '\r' || ch == '\n') ch = '\n';
                if (ch) out += ch;
            }
            if (n > 0) t0 = nowMs() - std::min<uint32_t>(nowMs() - t0, tmo / 2);   // data still coming: allow more time
        }
        if (trace) trace("ELM " + c + " -> (timeout) " + flat(out));
        return out + "\nTIMEOUT";
    }
    static std::string flat(const std::string &s) { std::string o; for (char c : s) o += c == '\n' ? '|' : c; return o; }
    static std::string flatTrim(const std::string &s) { std::string o; for (char c : s) if (c != '\n') o += c; return o; }
    bool ok(const std::string &c) { return up(cmd(c)).find("OK") != std::string::npos; }

    bool isStn() const { return stn; }

    bool open() override {
        sleepMs(500);                                       // some Bluetooth clones drop what arrives right after connect
        // A reset answers with the version after a moment; some clones echo first, so read generously.
        std::string r = up(cmd("ATZ", 2500));
        if (r.find("ELM") == std::string::npos && r.find("STN") == std::string::npos && r.find("OBD") == std::string::npos) {
            r = up(cmd("ATI", 1500));                       // some adapters stay quiet on ATZ
            if (r.find("ELM") == std::string::npos && r.find("STN") == std::string::npos) {
                error("[ERROR] no ELM327 answered. Is it plugged into the vehicle and connected?"); return false;
            }
        }
        for (const char *c : {"ATE0", "ATL0", "ATS0", "ATH0", "ATAT1", "ATCAF1"}) ok(c);
        version = cmd("ATI");
        while (!version.empty() && (version.back() == '\n' || version.back() == ' ')) version.pop_back();
        while (!version.empty() && version.front() == '\n') version.erase(version.begin());
        std::string s = up(cmd("STI", 1000));               // OBDLink / STN answers with its firmware
        stn = s.find("STN") != std::string::npos || s.find("OBDLINK") != std::string::npos;
        if (stn) version += " (" + flatTrim(s) + ")";
        proto = -1; curTx = curRx = 0xFFFFFFFF; curKind = -1; hasFc = hasCra = true; cutWarned = busWarned = false;
        return true;
    }
    void close() override { cmd("ATPC", 500); }

    bool target(uint32_t tx, uint32_t rx, int linkKind = LINK_CAN) override {
        Bus::target(tx, rx, linkKind);
        if (tx == curTx && rx == curRx && linkKind == curKind && true) return true;
        if (linkKind == LINK_TP20) {
            if (!tpWarned) { tpWarned = true;
                error("[ELM] units behind the gateway (VW TP 2.0: doors, seats ...) need raw CAN; use an OpenPort 2.0 for those."); }
            return false;
        }
        bool good = true;
        if (linkKind == LINK_CAN) {
            bool ext = tx > 0x7FF || rx > 0x7FF;
            int p = ext ? 7 : 6;                                   // 500 kbit/s, 11- or 29-bit
            if (p != proto) { good &= ok("ATSP" + hx(p, 1)); proto = p; }
            if (ext) { good &= ok("ATCP" + hx(tx >> 24, 2)); good &= ok("ATSH" + hx(tx & 0xFFFFFF, 6)); hdr = hx(tx, 8); }
            else { good &= ok("ATSH" + hx(tx, 3)); hdr = hx(tx, 3); }
            // Optional on clones: probe once, then skip instead of failing every unit.
            if (hasCra && !ok("ATCRA" + (ext ? hx(rx, 8) : hx(rx, 3)))) {
                hasCra = false; error("[ELM] this adapter cannot filter replies by address (ATCRA); answers from other units may mix in");
            }
            if (standardPair(tx, rx, ext)) cmd("ATFCSM0");          // the adapter's own flow control (clones too)
            else if (hasFc) {
                if (ok("ATFCSH" + (ext ? hx(tx, 8) : hx(tx, 3))) && ok("ATFCSD300000") && ok("ATFCSM1")) {}
                else { hasFc = false;
                       error("[ELM] this adapter cannot set the flow-control address (ATFCSH); long answers from units with non-standard "
                             "addresses may fail. An OBDLink or a genuine ELM327 v1.4+ works."); }
            }
        } else {
            int p = klInit == 1 ? 4 : 5;
            if (p != proto) { good &= ok("ATSP" + hx(p, 1)); proto = p; }
            good &= ok("ATSH81" + hx(tx & 0xFF, 2) + hx(rx & 0xFF, 2));
            if (!ok("ATWM81" + hx(tx & 0xFF, 2) + hx(rx & 0xFF, 2) + "3E"))         // keep-alive: optional on clones
                error("[ELM] the adapter did not take the keep-alive message (ATWM)");
            if (p == 4) good &= ok("ATIIA" + hx((kl5Baud ? kl5Baud : tx) & 0xFF, 2));
            std::string r = up(cmd(p == 5 ? "ATFI" : "ATSI", 6000));             // wake the unit up now
            if (r.find("ERROR") != std::string::npos || r.find("UNABLE") != std::string::npos)
                error("[K-line] the unit did not answer its wake-up (" + flat(r) + ")");
        }
        if (!good) {
            // The adapter refused the protocol or header: it is NOT aimed at this unit, so nothing may be sent as if it
            // were (requests would reach the previous unit). Forget the setup and try once more, else fail.
            curTx = curRx = 0xFFFFFFFF; proto = -1;
            if (!retrying) { retrying = true; bool again = target(tx, rx, linkKind); retrying = false; return again; }
            error("[ELM] the adapter refused a setup command (is it a full ELM327 v1.4 or newer?)");
            return false;
        }
        curTx = tx; curRx = rx; curKind = linkKind;
        return true;                                        // a silent unit is "no answer", not an adapter fault
    }
    bool retrying = false;

    // OBD-style pair: the adapter's automatic flow control addresses it right (rx - 8, or 29-bit with swapped bytes).
    static bool standardPair(uint32_t tx, uint32_t rx, bool ext) {
        if (!ext) return tx >= 0x7E0 && tx <= 0x7E7 && rx == tx + 8;
        return (tx & 0xFFFF0000) == 0x18DA0000 && rx == (0x18DA0000 | (tx & 0xFF) << 8 | (tx >> 8 & 0xFF));
    }

    bool sendRaw(const std::vector<uint8_t> &p) override {
        q.clear();
        if (p.empty()) return false;
        std::string line; for (auto b : p) line += hx(b, 2);
        if (p.size() > 7 && kind == LINK_CAN) {
            if (!stn) {
                error("[ELM] this request is " + std::to_string(p.size()) + " bytes; an ELM327 can only send 7. "
                      "Use an OBDLink (STN) or an OpenPort 2.0 for this function.");
                return false;
            }
            parse(cmd("STPX h:" + hdr + ",d:" + line + ",r:1", 9000));   // STN: segmented send of any length
            return true;
        }
        parse(cmd(line, 9000));                             // newer adapters wait through "response pending" themselves
        waitPending(p[0]);
        return true;
    }

    // "Response pending" (7F sid 78) and no final answer yet: a clone ELM327 stops listening after its short timeout,
    // and the real answer would arrive during the next request. Keep the adapter listening with harmless Tester
    // Present requests until the final answer comes (up to 8 s). The request itself is never repeated: a routine
    // must not start twice. The adapter's flow control still works there, so long answers arrive whole.
    void waitPending(uint8_t sid) {
        auto isFinal = [&](const std::vector<uint8_t> &m) {
            return (!m.empty() && m[0] == (uint8_t)(sid + 0x40)) || (m.size() >= 3 && m[0] == 0x7F && m[1] == sid && m[2] != 0x78); };
        bool pending = false;
        for (auto &m : q) { if (isFinal(m)) return; if (m.size() >= 3 && m[0] == 0x7F && m[1] == sid && m[2] == 0x78) pending = true; }
        if (!pending) return;
        auto keep = q; uint32_t t0 = nowMs();
        while (nowMs() - t0 < 8000) {
            q.clear(); parse(cmd("3E00", 2000));
            bool done = false;
            for (auto &m : q) {
                if (!m.empty() && (m[0] == 0x7E || (m.size() >= 2 && m[0] == 0x7F && m[1] == 0x3E))) continue;   // its own answer
                keep.push_back(m); if (isFinal(m)) done = true;
            }
            if (done || noBus) break;
        }
        q = keep;
    }
    bool recvRaw(std::vector<uint8_t> &out, unsigned) override {
        if (q.empty()) return false;
        out = q.front(); q.pop_front(); return true;
    }

    // Reply text -> messages. Single frames: one hex line. Multi-frame (CAN auto formatting, headers off):
    // a 3-digit length line, then "0:…", "1:…" lines; join their data and cut to the length.
    void parse(const std::string &text) {
        std::vector<std::string> lines; std::string cur;
        for (char c : text + "\n") {
            if (c == '\n') { if (!cur.empty()) lines.push_back(cur); cur.clear(); }
            else if (c != ' ') cur += (char)toupper((unsigned char)c);
        }
        auto isHex = [](const std::string &s) { if (s.empty()) return false; for (char c : s) if (!isxdigit((unsigned char)c)) return false; return true; };
        auto bytes = [](const std::string &s) { std::vector<uint8_t> v; for (size_t i = 0; i + 1 < s.size(); i += 2) v.push_back((uint8_t)strtol(s.substr(i, 2).c_str(), nullptr, 16)); return v; };
        int want = -1; std::vector<uint8_t> multi;
        for (auto &l : lines) {
            if (l == "NODATA" || l.find("SEARCHING") != std::string::npos || l.rfind("BUSINIT", 0) == 0 || l == "OK" || l == "TIMEOUT") {
                if (l.rfind("BUSINIT", 0) == 0 && l.find("ERROR") != std::string::npos) error("[K-line] bus init failed");
                continue;
            }
            if (l.find("CANERROR") != std::string::npos || l.find("UNABLETOCONNECT") != std::string::npos) {
                if (!busWarned) error("[ELM] " + l + " - the adapter sees no vehicle bus (not plugged into a car, or the ignition is off)");
                noBus = busWarned = true; continue;
            }
            if (l == "?" || l.find("ERROR") != std::string::npos || l == "STOPPED" || l.find("UNABLE") != std::string::npos ||
                l.find("BUFFER") != std::string::npos) { error("[ELM] " + l); continue; }
            if (l.size() == 3 && isHex(l)) { want = (int)strtol(l.c_str(), nullptr, 16); multi.clear(); continue; }
            size_t colon = l.find(':');
            if (want >= 0 && colon != std::string::npos && colon <= 2 && isHex(l.substr(0, colon))) {
                auto b = bytes(l.substr(colon + 1)); multi.insert(multi.end(), b.begin(), b.end());
                if ((int)multi.size() >= want) { multi.resize(want); q.push_back(multi); want = -1; multi.clear(); }
                continue;
            }
            if (isHex(l) && l.size() % 2 == 0) { q.push_back(bytes(l)); noBus = false; }
        }
        if (want >= 0) {                                    // cut short: never pass part of an answer on as the whole
            q.clear();
            if (!cutWarned) { cutWarned = true;
                error("[ELM] a long answer stopped after " + std::to_string(multi.size()) + " of " + std::to_string(want) +
                      " bytes (the adapter's flow control did not work); such readings are skipped. An OBDLink, vLinker or "
                      "OpenPort 2.0 reads them."); }
        }
    }
};

} // namespace opis
