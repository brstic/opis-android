// OPIS engine: everything the tool does with a car, independent of the user interface and of
// the adapter. Fault memory of all control units (with environment data), module functions driven by the
// data pack, coding unlock, guided jobs, vehicle detection and reports.
// Portable C++17 - the Android app (opis_jni.cpp) sits on top, and tools/test runs all of it against the
// simulated car.
#pragma once
#include "diag_core.h"
#include "bus.h"
#include "seedkey.h"
#include "pack.h"
#include "safety.h"
#include "vwkwp.h"
#include "obd.h"
#include <algorithm>
#include <atomic>
#include <ctime>
#include <map>

#define PT_VERSION "0.5"

namespace opis {

inline std::string stampNow() {
    time_t t = time(nullptr); struct tm tmv;
#ifdef _WIN32
    tmv = *localtime(&t);
#else
    localtime_r(&t, &tmv);
#endif
    char b[32]; strftime(b, sizeof b, "%Y%m%d_%H%M%S", &tmv); return b;
}
inline std::string htmlEsc(const std::string &s) {
    std::string o;
    for (char c : s) { if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '&') o += "&amp;"; else if (c == '"') o += "&quot;"; else o += c; }
    return o;
}

// ---------------------------------------------------------------- data packs on disk
struct PackInfo { std::string path, id, title, lang; std::vector<std::string> vin, pn; };
// Reads the head of a pack file (platform, title, VIN types) without loading the whole pack.
inline bool readPackHead(const std::string &path, PackInfo &pi) {
    FILE *f = fopen(path.c_str(), "rb"); if (!f) return false;
    char head[2048] = {0}; size_t n = fread(head, 1, sizeof head - 1, f); fclose(f); head[n] = 0;
    if (!strstr(head, "\"v\":1")) return false;
    auto str = [&](const char *key) -> std::string {
        std::string k = std::string("\"") + key + "\":\""; const char *t = strstr(head, k.c_str()); if (!t) return "";
        t += k.size(); const char *e = strchr(t, '"'); return e ? std::string(t, e - t) : "";
    };
    auto list = [&](const char *key, std::vector<std::string> &out) {
        std::string k = std::string("\"") + key + "\":["; const char *t = strstr(head, k.c_str()); if (!t) return;
        t += k.size(); const char *e = strchr(t, ']'); if (!e) return;
        while (t < e) { const char *a = strchr(t, '"'); if (!a || a >= e) break; const char *b = strchr(a + 1, '"'); if (!b || b > e) break;
            out.push_back(std::string(a + 1, b - a - 1)); t = b + 1; }
    };
    pi.path = path; pi.id = str("platform"); pi.title = str("title"); pi.lang = str("lang");
    list("vin", pi.vin); list("pn", pi.pn);
    return !pi.title.empty();
}
// Pack for a VIN model code ("AU") or a part-number prefix ("5G0"): exact match first, then a unique
// two-character match.
inline int matchPack(const std::vector<PackInfo> &packs, const std::string &type, bool partNumber = false) {
    if (type.size() < 2) return -1;
    for (int pass = 0; pass < 2; pass++) {
        int hit = -1, hits = 0; std::string lastId;
        for (int i = 0; i < (int)packs.size(); i++)
            for (auto &v : partNumber ? packs[i].pn : packs[i].vin)
                if (pass == 0 ? v == type : (v.size() >= 2 && v.compare(0, 2, type, 0, 2) == 0)) {
                    if (packs[i].id != lastId) hits++;
                    if (hit < 0 || (packs[hit].lang == "de" && packs[i].lang != "de" && packs[hit].id == packs[i].id)) hit = i;
                    lastId = packs[i].id; break;
                }
        if (hit >= 0 && (pass == 0 || hits == 1)) return hit;
    }
    return -1;
}

// ---------------------------------------------------------------- results
struct ModResult { bool present = false; int proto = 0; std::vector<Dtc> dtcs; std::string ident; };
struct FaultRow { Dtc d; std::string text, env; };
struct ScanRow { int mod = -1; uint32_t req = 0; bool present = false, missing = false; int proto = 0; std::string name, ident, note; std::vector<FaultRow> faults; };

// One line in a module's function list: a routine groups start / stop / result, an actuator test groups
// the adjustment and "return control".
struct Entry { char cat = 'O'; std::string name; int main = -1, stop = -1, result = -1, ret = -1; };
// Long coding of a unit, field by field: what the unit's own data says each bit group means.
struct CodingField { std::string name; int byte = 0, bit = 0, bits = 1; bool msb = true; uint64_t value = 0;
                     bool text = false; std::string str;   // text: a fixed-length ASCII field (serial number ...), bits = 8 * length
                    
                     std::vector<std::pair<uint64_t, std::string>> choices; };
struct Coding { int read = -1, write = -1; size_t dataAt = 3, off = 0; std::vector<uint8_t> data; std::vector<CodingField> fields; };

class Engine {
public:
    pk::Pack pack; bool packOk = false;
    std::atomic<bool> stop{false};
    bool autoMode = false;                 // scripted run: bounded waits, no endless holds
    bool quick = false;                    // tests: no real-time pauses
    bool envOnScan = true;                 // read environment data of every fault during a scan
    bool redactVin = false;                // hide the VIN serial in saved reports
    std::string reportDir = ".";
    std::string vin;                       // VIN of the connected car, once read
    std::vector<ScanRow> scan; std::vector<std::string> scanSkipped; std::string scanSkippedWhy;
    std::vector<obd::Ecu> scanObd;                 // the emission (OBD-II) part of the last scan
    // An OBD-II code's text ("P0301"): the pack's SAE table, else the engine unit's own text for that code.
    // the DoIP addresses of the units that may answer emission requests: engine, gearbox, drive motor(s)
    std::vector<uint32_t> obdDoip() const {
        std::vector<uint32_t> o;
        for (auto &m : pack.mods) if (m.addr == 0x01 || m.addr == 0x02 || m.addr == 0x51 || m.addr == 0xCE)
            for (auto &pp : m.ids) if (Bus::isDoip(pp.first)) o.push_back(pp.first);
        return o;
    }
    std::string obdCodeText(const std::string &code) const {
        if (code.size() != 5 || !packOk) return "";
        static const std::string sys = "PCBU"; size_t k = sys.find(code[0]); if (k == std::string::npos) return "";
        uint32_t v = (uint32_t)(k << 14) | (uint32_t)strtol(code.substr(1).c_str(), nullptr, 16);
        auto t = pack.obdText.find((uint16_t)v); if (t != pack.obdText.end()) return pack.S(t->second);
        for (auto &m : pack.mods) { if (m.addr != 0x01) continue;
            for (auto &d : m.dtc) if (d.bits == 24 && (d.code >> 8) == v && (d.code & 0xFF) == 0 && d.text >= 0) return pack.S(d.text);
            for (auto &d : m.dtc) if (d.bits == 24 && (d.code >> 8) == v && d.text >= 0) return pack.S(d.text); }
        return "";
    }
    std::vector<int> installed;            // VW addresses the gateway is coded to expect (empty = list not read)
    std::string lastTxt, lastHtml;         // files written by the last scan
    std::vector<Entry> entries;            // functions of the current module (see buildEntries)
    int curMod = -1;
    std::map<int, int> modVar;
    std::map<int, uint32_t> login;         // module -> VW security access (login) code the user entered for it             // module -> ECU variant read from the unit (index into Module::vars), -1 unknown

    std::function<void(const std::string &)> onLog, onOut, onSetOut;
    std::function<void(const std::string &fn, const std::vector<pk::Value> &)> onLive;

    void log(const std::string &s) { if (onLog) onLog(s); }
    void out(const std::string &s) { if (onOut) onOut(s); else log(s); }
    void setOut(const std::string &s) { if (onSetOut) onSetOut(s); }
    void nap(unsigned ms) { sleepMs(quick ? 1 : ms); }

    bool loadPack(const std::string &path, std::string &err) {
        packOk = false; pack = pk::Pack(); curMod = -1; entries.clear(); modVar.clear();
        FILE *f = fopen(path.c_str(), "rb"); if (!f) { err = "cannot open " + path; return false; }
        std::string text; char buf[65536]; size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
        fclose(f);
        if (!pack.load(text, err)) return false;
        packOk = true; return true;
    }
    size_t functionCount() const { size_t n = 0; for (auto &m : pack.mods) n += m.svc.size(); return n; }
    std::string modName(const pk::Module &m) const { std::string n = pack.S(m.name); return n.empty() ? m.key : n; }
    int findModule(const std::string &key) const { for (int i = 0; i < (int)pack.mods.size(); i++) if (pack.mods[i].key == key) return i; return -1; }
    // The pack module reached at a diagnostic request (tx) id, or -1. For TP 2.0 the id is the ECU address.
    int moduleByTx(uint32_t tx) const {
        for (int i = 0; i < (int)pack.mods.size(); i++) for (auto &id : pack.mods[i].ids) if ((uint32_t)id.first == tx) return i;
        return -1;
    }
    // A login code learned from a recorded session (e.g. an ODIS trace): the unit, the Login level and the
    // additive code = key - seed. Nothing is decrypted - the code is derived from the 27 <lvl>/27 <lvl+1>
    // exchange the trace already contains. seedBytes is the seed/key length (2 or 4).
    struct LearnedLogin { uint32_t txId; int mod; int level; uint32_t code; int seedBytes; };
    // Scan an OPIS trace file (see trace.h) for additive logins and return what can be derived.
    std::vector<LearnedLogin> learnLoginsFromTrace(const std::string &path) const {
        std::vector<LearnedLogin> out;
        FILE *f = fopen(path.c_str(), "r"); if (!f) return out;
        auto bytes = [](const char *s) { std::vector<uint8_t> v; while (*s) { while (*s == ' ') s++; if (!s[0] || !s[1]) break;
            char h[3] = {s[0], s[1], 0}; v.push_back((uint8_t)strtoul(h, nullptr, 16)); s += 2; } return v; };
        std::map<int, std::vector<uint8_t>> seed;              // level -> last seed seen for the current unit
        char line[16384]; uint32_t tx = 0; int pendingSeedLevel = -1;
        while (fgets(line, sizeof line, f)) {
            size_t n = strlen(line); while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
            if (line[0] == '@') { unsigned a = 0, b = 0; sscanf(line + 1, "%x %x", &a, &b); tx = a; pendingSeedLevel = -1; seed.clear(); }
            else if (line[0] == 'T') {
                auto p = bytes(line + 1);
                if (p.size() >= 2 && p[0] == 0x27 && (p[1] & 1)) pendingSeedLevel = p[1];      // odd sub-function = request seed
                else if (p.size() > 2 && p[0] == 0x27 && !(p[1] & 1)) {                        // even = send key
                    int lvl = p[1] - 1; auto it = seed.find(lvl);
                    std::vector<uint8_t> key(p.begin() + 2, p.end());
                    if (it != seed.end() && key.size() == it->second.size() && (key.size() == 2 || key.size() == 4)) {
                        uint64_t sv = 0, kv = 0; for (uint8_t x : it->second) sv = (sv << 8) | x; for (uint8_t x : key) kv = (kv << 8) | x;
                        uint64_t mask = key.size() == 4 ? 0xFFFFFFFFull : 0xFFFFull;
                        out.push_back({tx, moduleByTx(tx), lvl, (uint32_t)((kv - sv) & mask), (int)key.size()});
                    }
                    pendingSeedLevel = -1;
                } else pendingSeedLevel = -1;
            }
            else if (line[0] == 'R') {
                auto p = bytes(line + 1);
                if (pendingSeedLevel >= 0 && p.size() >= 3 && p[0] == 0x67 && p[1] == pendingSeedLevel) {
                    std::vector<uint8_t> sd(p.begin() + 2, p.end());
                    bool allzero = true; for (uint8_t x : sd) if (x) { allzero = false; break; }
                    if (!allzero) seed[pendingSeedLevel] = sd;        // an all-zero seed means already unlocked: no code to learn
                }
                pendingSeedLevel = -1;
            }
        }
        fclose(f);
        return out;
    }
    static int linkOf(const pk::Module &m) { return m.link == 1 ? LINK_KLINE : m.link == 2 ? LINK_TP20 : LINK_CAN; }
    static bool kwpOnly(const Bus &b) { return b.kind == LINK_KLINE || b.kind == LINK_TP20; }
    static bool link(Bus &b, const pk::Module &m, const std::pair<uint32_t, uint32_t> &id) {
        b.klInit = m.klInit; b.kl5Baud = m.kl5Baud; b.klBaud = m.klBaud;
        return b.target((uint32_t)id.first, (uint32_t)id.second, linkOf(m));
    }

    // ------------------------------------------------------------ ECU variant
    // A VW unit names its exact data variant in two identifiers: F19E (ASAM ODX file identifier, "EV_DashBoardVDDMQBAB")
    // and F1A2 (its version, "009"). The pack lists the variants of each unit as "<identifier>_<version>"; the
    // functions of other variants are hidden once the variant is known. Same identifier with another version:
    // the closest lower version, else the closest one.
    static int variantIndex(const pk::Module &m, std::string ident, std::string ver) {
        auto trim = [](std::string v) { while (!v.empty() && (v.back() == ' ' || v.back() == 0)) v.pop_back(); size_t a = v.find_first_not_of(' '); return a == std::string::npos ? std::string() : v.substr(a); };
        ident = trim(ident); ver = trim(ver);
        if (ident.empty() || m.vars.empty()) return -1;
        if (ident.compare(0, 3, "EV_") == 0) ident = ident.substr(3);
        int best = -1, bestD = 1 << 30; long want = atol(ver.c_str());
        for (int i = 0; i < (int)m.vars.size(); i++) {
            std::string v = m.vars[i]; if (v.compare(0, 3, "EV_") == 0) v = v.substr(3);
            size_t us = v.rfind('_'); if (us == std::string::npos) continue;
            if (v.compare(0, us, ident) != 0) continue;
            long have = atol(v.c_str() + us + 1);
            if (have == want) return i;
            int d = have < want ? (int)(want - have) : (int)(have - want) + 100000;     // prefer older versions
            if (d < bestD) { bestD = d; best = i; }
        }
        return best;
    }
    // Reads the variant of a connected UDS unit (the session must be open). Returns the index or -1.
    int readVariant(Bus &b, int mi) {
        if (mi < 0 || mi >= (int)pack.mods.size()) return -1;
        const pk::Module &m = pack.mods[mi];
        if (m.vars.empty()) return -1;
        auto it = modVar.find(mi); if (it != modVar.end() && it->second >= 0) return it->second;
        std::vector<uint8_t> r; std::string id, ver;
        if (b.xfer({0x22, 0xF1, 0x9E}, r, 800) && r.size() > 3) id = printable(r.data() + 3, r.size() - 3);
        if (!id.empty() && b.xfer({0x22, 0xF1, 0xA2}, r, 800) && r.size() > 3) ver = printable(r.data() + 3, r.size() - 3);
        int v = variantIndex(m, id, ver);
        modVar[mi] = v;
        if (v >= 0) log("[variant] " + modName(m) + ": " + m.vars[v]);
        else if (!id.empty()) log("[variant] " + modName(m) + ": " + id + " " + ver + " is not in this data pack - all functions shown");
        return v;
    }
    int variantOf(int mi) const { auto it = modVar.find(mi); return it == modVar.end() ? -1 : it->second; }
    static bool inVariant(const pk::Service &s, int var) {
        if (var < 0 || s.vars.empty()) return true;
        return std::find(s.vars.begin(), s.vars.end(), var) != s.vars.end();
    }

    // ------------------------------------------------------------ fault memory
    void identUds(Bus &b, std::string &id) {
        static const struct { uint16_t did; const char *lbl; } D[] = {{0xF187, "part no."}, {0xF189, "SW"}, {0xF191, "HW"}, {0xF197, "system"}};
        std::vector<uint8_t> r;
        for (auto &d : D)
            if (b.xfer({0x22, (uint8_t)(d.did >> 8), (uint8_t)d.did}, r, 800) && r.size() > 3) {
                std::string v = printable(r.data() + 3, r.size() - 3);
                if (!v.empty()) { if (!id.empty()) id += " | "; id += std::string(d.lbl) + " " + v; }
            }
    }
    void identKwp(Bus &b, std::string &id) {
        std::vector<uint8_t> r;
        if (b.xfer({0x1A, 0x9B}, r, 800) && r.size() > 2) id = printable(r.data() + 2, r.size() - 2);
        else if (b.xfer({0x1A, 0x87}, r, 800) && r.size() > 2) id = printable(r.data() + 2, r.size() - 2);
    }
    bool readFaults(Bus &b, int proto, ModResult &mr) {
        std::vector<uint8_t> r;
        auto tryUds = [&]() -> bool {
            if (b.xfer({0x19, 0x02, 0xFF}, r, 800) && parseUds1902(r, mr.dtcs)) { mr.present = true; mr.proto = PROTO_UDS; return true; }
            if (b.gotAnswer) mr.present = true;
            return false;
        };
        auto tryKwp = [&]() -> bool {
            std::vector<uint8_t> s; b.xfer({0x10, 0x81}, s, 600);
            if (b.gotAnswer) mr.present = true;
            if (b.xfer({0x18, 0x00, 0xFF, 0x00}, r, 1500) && parseKwp18(r, mr.dtcs)) { mr.present = true; mr.proto = PROTO_KWP; return true; }
            if (b.gotAnswer) mr.present = true;
            if (b.xfer({0x18, 0x02, 0xFF, 0x00}, r, 1500) && parseKwp18(r, mr.dtcs)) { mr.present = true; mr.proto = PROTO_KWP; return true; }
            if (b.gotAnswer) mr.present = true;
            return false;
        };
        if (kwpOnly(b)) return tryKwp();
        if (proto == PROTO_KWP) { if (tryKwp()) return true; return mr.present && tryUds(); }
        if (tryUds()) return true;
        if (!mr.present && proto == PROTO_UDS) return false;
        return tryKwp();
    }
    bool clearFaults(Bus &b, int proto) {
        std::vector<uint8_t> r, s;
        if (proto == PROTO_UDS) {
            if (b.xfer({0x14, 0xFF, 0xFF, 0xFF}, r, 5000)) return true;
            b.xfer({0x10, 0x03}, s, 1000);
            bool ok = b.xfer({0x14, 0xFF, 0xFF, 0xFF}, r, 5000);
            uint8_t nrc = b.lastNrc; b.xfer({0x10, 0x01}, s, 1000); b.lastNrc = nrc;
            return ok;
        }
        if (b.xfer({0x14, 0xFF, 0x00}, r, 5000)) return true;
        b.xfer({0x10, 0x89}, s, 1000);
        bool ok = b.xfer({0x14, 0xFF, 0x00}, r, 5000);
        uint8_t nrc = b.lastNrc; b.xfer({0x10, 0x81}, s, 1000); b.lastNrc = nrc;
        return ok;
    }
    // A fault text that is a developer's identifier ("button__easy_entry_mechanical_error") as words.
    static std::string readableText(std::string t) {
        if (t.find(' ') != std::string::npos || t.find('_') == std::string::npos) return t;
        std::string o; for (char c : t) { if (c == '_') { if (!o.empty() && o.back() != ' ') o += ' '; } else o += c; }
        while (!o.empty() && o.back() == ' ') o.pop_back();
        if (!o.empty()) o[0] = (char)toupper((unsigned char)o[0]);
        return o;
    }
    std::string dtcTextOf(const pk::Module &m, const Dtc &d) const {
        const pk::Dtc *alt = nullptr;
        for (auto &x : m.dtc) {
            if (x.bits == d.bits && x.code == d.code) return readableText(pack.S(x.text));
            if (d.bits == 24 && x.bits == 16 && x.code == (d.code >> 8)) alt = &x;
        }
        if (alt) return readableText(pack.S(alt->text));
        if (d.bits == 16) { auto k = pack.kwpDtc.find(d.code); if (k != pack.kwpDtc.end()) return pack.S(k->second); }
        return "(code not in catalogue)";
    }

    // Environment data of one fault (UDS 19 06: how often, when, at what mileage and voltage it was stored).
    // Decoded with the layout from the data pack; whatever the pack does not describe is shown as hex.
    static std::string formatEnv(const std::vector<pk::Value> &vs) {
        std::string o; int Y = -1, Mo = -1, D = -1, h = -1, mi = -1, se = -1; bool dateDone = false;
        auto add = [&](const std::string &x) { if (!o.empty()) o += " | "; o += x; };
        auto num = [](const pk::Value &v) { return (int)(std::isnan(v.num) ? (std::isnan(v.raw) ? -1 : v.raw) : v.num); };
        auto flush = [&]() {
            if (dateDone || Y < 0) return;
            dateDone = true;
            if (Y < 100) Y += 2000;
            if (Mo < 1 || Mo > 12 || D < 1 || D > 31) return;            // no valid clock in this control unit
            char b[40]; snprintf(b, sizeof b, "%04d-%02d-%02d %02d:%02d:%02d", Y, Mo, D, std::max(0, h), std::max(0, mi), std::max(0, se)); add(b);
        };
        for (auto &v : vs) {
            if (v.name == "Year") { Y = num(v); continue; }
            if (v.name == "Month") { Mo = num(v); continue; }
            if (v.name == "Day") { D = num(v); continue; }
            if (v.name == "Hour") { h = num(v); continue; }
            if (v.name == "Minute") { mi = num(v); continue; }
            if (v.name == "Second") { se = num(v); flush(); continue; }
            if (v.text.empty()) continue;
            // A control unit that never recorded this freeze-frame field reads it back as all-ones (0xFF...).
            // Don't scale that into a nonsense value (16777215 km, 51 V); show it as not recorded. Multi-byte
            // sentinels are unambiguous; for a single byte only voltage qualifies (51 V is physically impossible),
            // so genuine 1-byte counters that legitimately reach 255 are left untouched.
            double rw = v.raw;
            bool unset = (rw == 65535.0 || rw == 16777215.0 || rw == 4294967295.0) ||
                         (rw == 255.0 && (v.unit == "V" || v.unit == "Volt"));
            if (unset) { add(v.name + " not recorded"); continue; }
            add(v.name + " " + v.text + (v.unit.empty() ? "" : " " + v.unit));
        }
        flush();
        return o;
    }
    std::string readEnv(Bus &b, const pk::Module &m, const Dtc &d) {
        if (d.bits != 24) return "";
        std::vector<uint8_t> r;
        if (!b.xfer({0x19, 0x06, (uint8_t)(d.code >> 16), (uint8_t)(d.code >> 8), (uint8_t)d.code, 0xFF}, r, 1500) || r.size() < 7) return "";
        const pk::Service *es = nullptr; for (auto &s : m.svc) if (s.cls == "E") { es = &s; break; }
        std::vector<pk::Value> vals; size_t covered = 6;
        if (es) covered = std::max<size_t>(6, pack.decodePartial(*es, r, vals));
        std::string o = formatEnv(vals);
        if (vals.empty() && r.size() > 6) o = "data " + hexStr(r.data() + 6, r.size() - 6);
        else if (covered < r.size()) o += std::string(o.empty() ? "" : " | ") + "more data " + hexStr(r.data() + covered, r.size() - covered);
        return o;
    }

    // Snapshot (freeze frame) of one fault, UDS 19 04 <DTC> FF:
    //   59 04 <DTC 3> <status> { <record no.> <count> { <DID 2> <data> } }
    // Each data identifier is decoded with the module's own read function for that identifier (22 <DID>),
    // which also gives its length. At the first identifier the pack does not describe, the rest is shown as hex.
    std::string readSnapshot(Bus &b, const pk::Module &m, const Dtc &d) {
        if (d.bits != 24) return "";
        std::vector<uint8_t> r;
        if (!b.xfer({0x19, 0x04, (uint8_t)(d.code >> 16), (uint8_t)(d.code >> 8), (uint8_t)d.code, 0xFF}, r, 1500) || r.size() < 8) return "";
        std::string o; size_t p = 6;
        auto add = [&](const std::string &x) { if (!o.empty()) o += " | "; o += x; };
        while (p + 2 <= r.size()) {
            int rec = r[p], cnt = r[p + 1]; p += 2;
            if (rec != 1) add("record " + std::to_string(rec));
            for (int k = 0; k < cnt && p + 2 <= r.size(); k++) {
                uint16_t did = (uint16_t)(r[p] << 8 | r[p + 1]);
                const pk::Service *rs = nullptr;
                for (auto &s : m.svc) { double sid = -1, key = -1; if (constAt(s, 0, sid) && sid == 0x22 && constAt(s, 1, key) && key == did) { rs = &s; break; } }
                if (!rs) { char t[16]; snprintf(t, sizeof t, "%04X", did); add(std::string("data ") + t + " " + hexStr(r.data() + p + 2, r.size() - p - 2)); return o; }
                std::vector<uint8_t> fake = {0x62, r[p], r[p + 1]}; fake.insert(fake.end(), r.begin() + p + 2, r.end());
                std::vector<pk::Value> vals; size_t used = pack.decodePartial(*rs, fake, vals);
                if (used <= 3) { add("data " + hexStr(r.data() + p, r.size() - p)); return o; }
                for (auto &v : vals) if (!v.text.empty()) add(v.name + " " + v.text + (v.unit.empty() ? "" : " " + v.unit));
                p += used - 1;                              // 2 DID bytes + data
            }
        }
        return o;
    }

    bool scanOne(Bus &b, int mi, bool withIdent, ScanRow &row, ModResult *res = nullptr) {
        const pk::Module &m = pack.mods[mi]; ModResult mr;
        row = ScanRow(); row.mod = mi; row.name = modName(m); row.req = m.ids.empty() ? 0 : (uint32_t)m.ids[0].first;
        unsigned odd0 = b.odd;
        for (auto &pp : m.ids) {
            if (stop) break;
            if (!b.reaches(pp.first)) continue;
            if (!link(b, m, pp)) return false;
            bool got = readFaults(b, m.proto, mr);
            if (!got && b.odd > odd0) row.note = confusedText(b);      // only when the read itself failed: a late
            if (got || mr.present) {                                      // stray answer after a good read is harmless
                if (withIdent) { if (mr.proto == PROTO_KWP) identKwp(b, mr.ident); else { identUds(b, mr.ident); modVar.erase(mi); readVariant(b, mi); } }
                row.req = (uint32_t)pp.first; row.present = true; row.proto = mr.proto; row.ident = mr.ident;
                int n = 0; bool snapOk = true;                  // a unit that refuses 19 04 once is not asked again
                for (const Dtc &d : mr.dtcs) {
                    FaultRow fr; fr.d = d; fr.text = dtcTextOf(m, d);
                    if (envOnScan && mr.proto == PROTO_UDS && n++ < 25 && !stop) {
                        fr.env = readEnv(b, m, d);
                        std::string snap = snapOk ? readSnapshot(b, m, d) : "";
                        if (snap.empty() && (b.lastNrc == 0x12 || b.lastNrc == 0x11)) snapOk = false;
                        if (!snap.empty()) fr.env += (fr.env.empty() ? "" : " | ") + std::string("snapshot: ") + snap;
                    }
                    row.faults.push_back(fr);
                }
                if (res) *res = mr;
                return true;
            }
        }
        if (res) *res = mr;
        return false;
    }
    static std::string confusedText(const Bus &b) {
        std::string h; for (size_t i = 0; i < b.lastOdd.size() && i < 8; i++) { char x[4]; snprintf(x, sizeof x, "%s%02X", i ? " " : "", b.lastOdd[i]); h += x; }
        if (b.lastOdd.size() > 8) h += " ...";
        return "the unit answered with data that does not match the question (" + h + "). The unit itself is confused - "
               "switch the ignition off for a minute, then read it again.";
    }
    std::string rowHeader(const ScanRow &r) const {
        char hdr[64]; int lk = r.mod >= 0 && r.mod < (int)pack.mods.size() ? pack.mods[r.mod].link : 0;
        snprintf(hdr, sizeof hdr, lk == 1 ? "[K-line %02X] " : lk == 2 ? "[TP2.0 %02X] " : r.req > 0x7FF ? "[%08X] " : "[%03X] ", (unsigned)r.req);
        std::string n = r.name; if (n.size() < 40) n.append(40 - n.size(), ' ');
        return hdr + n;
    }
    void printRow(const ScanRow &r, bool toReport, bool detail = false) {
        auto p = [&](const std::string &s) { if (toReport) rep(s); else out(s); };
        bool unconf = r.mod >= 0 && r.mod < (int)pack.mods.size() && !pack.mods[r.mod].addrConfirmed;
        if (!r.present && r.missing) { p(rowHeader(r) + " !! " + r.note); return; }
        if (!r.present) { p(rowHeader(r) + " -- no answer (not fitted or asleep)" + (unconf ? " [address not yet confirmed on a car]" : "")); return; }
        p(rowHeader(r) + (r.proto == PROTO_UDS ? " UDS  " : " KWP  ") + std::to_string(r.faults.size()) + " fault(s)");
        if (!r.note.empty()) p("    ! " + r.note);
        if (!r.ident.empty()) p("        " + r.ident);
        for (auto &f : r.faults) {
            p("    * " + dtcName(f.d) + "  " + f.text + "   [" + statusText(f.d) + "]");
            if (detail && f.d.bits == 24) p("          status: " + udsStatusDetail(f.d.status));
            if (!f.env.empty()) p("          stored: " + f.env);
        }
    }

    // ------------------------------------------------------------ reports
    FILE *report = nullptr;
    void rep(const std::string &s) { log(s); if (report) fprintf(report, "%s\r\n", s.c_str()); }
    std::string openReport(const char *what) {
        std::string path = reportDir + "/OPIS_" + what + "_" + stampNow() + ".txt";
        report = fopen(path.c_str(), "wb");
        if (report) log("Report: " + path);
        return report ? path : "";
    }
    void closeReport() { if (report) { fclose(report); report = nullptr; } }
    std::string vinShown() const { return vin.empty() ? "" : (redactVin ? vinRedact(vin) : vin); }

    bool writeHtml(const std::string &path) const {
        FILE *f = fopen(path.c_str(), "wb"); if (!f) return false;
        int found = 0, faults = 0; for (auto &r : scan) if (r.present) { found++; faults += (int)r.faults.size(); }
        std::string st = stampNow();
        std::string date = st.substr(0, 4) + "-" + st.substr(4, 2) + "-" + st.substr(6, 2) + " " + st.substr(9, 2) + ":" + st.substr(11, 2);
        fprintf(f, "<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
                   "<title>Vehicle scan report</title><style>"
                   ":root{--bg:#fff;--fg:#1a1a1a;--mut:#666;--line:#ddd;--ok:#1a7f37;--bad:#b42318;--card:#f6f6f6}"
                   "@media(prefers-color-scheme:dark){:root{--bg:#161616;--fg:#eee;--mut:#aaa;--line:#333;--ok:#4ac26b;--bad:#ff7b72;--card:#202020}}"
                   "body{font:15px/1.45 -apple-system,Segoe UI,Roboto,Arial,sans-serif;background:var(--bg);color:var(--fg);max-width:980px;margin:0 auto;padding:24px 16px}"
                   "h1{font-size:22px;margin:0 0 4px}h2{font-size:16px;margin:28px 0 8px}.mut{color:var(--mut)}"
                   ".sum{display:flex;gap:12px;flex-wrap:wrap;margin:16px 0}.sum div{background:var(--card);border-radius:8px;padding:10px 16px}"
                   ".sum b{display:block;font-size:22px}table{border-collapse:collapse;width:100%%}td,th{text-align:left;padding:6px 8px;border-bottom:1px solid var(--line);vertical-align:top}"
                   "th{font-size:12px;text-transform:uppercase;letter-spacing:.04em;color:var(--mut)}.ok{color:var(--ok)}.bad{color:var(--bad);font-weight:600}"
                   ".mod{margin:14px 0;border:1px solid var(--line);border-radius:8px;padding:10px 14px;break-inside:avoid}.mod h3{margin:0;font-size:15px}"
                   "code{font:13px ui-monospace,Consolas,monospace}.env{color:var(--mut);font-size:13px}"
                   "@media print{body{max-width:none;padding:0}.mod{border-color:#bbb}}"
                   "</style></head><body>\n");
        fprintf(f, "<h1>Vehicle scan report</h1><div class=\"mut\">%s", htmlEsc(pack.title).c_str());
        if (!vin.empty()) fprintf(f, " &middot; VIN <code>%s</code>", htmlEsc(vinShown()).c_str());
        fprintf(f, " &middot; %s &middot; OPIS %s</div>\n", date.c_str(), PT_VERSION);
        fprintf(f, "<div class=\"sum\"><div><b>%d</b>control units answering</div><div><b class=\"%s\">%d</b>fault(s) stored</div><div><b>%d</b>not answering</div></div>\n",
                found, faults ? "bad" : "ok", faults, (int)scan.size() - found);
        fprintf(f, "<h2>Control units with faults</h2>\n");
        bool any = false;
        for (auto &r : scan) if (r.present && !r.faults.empty()) {
            any = true;
            fprintf(f, "<div class=\"mod\"><h3>%s <span class=\"mut\">&middot; %X &middot; %s</span></h3>", htmlEsc(r.name).c_str(), (unsigned)r.req, r.proto == PROTO_UDS ? "UDS" : "KWP2000");
            if (!r.ident.empty()) fprintf(f, "<div class=\"env\">%s</div>", htmlEsc(r.ident).c_str());
            fprintf(f, "<table><tr><th>Code</th><th>Fault</th><th>Status</th></tr>\n");
            for (auto &x : r.faults) {
                fprintf(f, "<tr><td><code>%s</code></td><td>%s", dtcName(x.d).c_str(), htmlEsc(x.text).c_str());
                if (!x.env.empty()) fprintf(f, "<div class=\"env\">Stored: %s</div>", htmlEsc(x.env).c_str());
                fprintf(f, "</td><td>%s</td></tr>\n", htmlEsc(x.d.bits == 24 ? udsStatusDetail(x.d.status) : statusText(x.d)).c_str());
            }
            fprintf(f, "</table></div>\n");
        }
        if (!any) fprintf(f, "<p class=\"ok\">No faults stored in any control unit.</p>\n");
        bool miss = false;
        for (auto &r : scan) if (r.missing) {
            if (!miss) fprintf(f, "<h2>Installed but not answering</h2><p class=\"mut\">The gateway is coded for these units, but they did not answer: "
                                  "check their fuse, power, ground and data bus wiring, or correct the gateway's installation list if the unit was removed.</p><ul>\n");
            miss = true;
            fprintf(f, "<li class=\"bad\">%s <span class=\"mut\">&middot; %02X</span></li>\n", htmlEsc(r.name).c_str(), r.mod >= 0 ? pack.mods[r.mod].addr : 0);
        }
        if (miss) fprintf(f, "</ul>\n");
        for (auto &u : scanObd) {
            fprintf(f, "<h2>Emissions (OBD-II)%s%s</h2><div class=\"sum\"><div><b class=\"%s\">%s</b>warning lamp (MIL)</div>",
                    u.ecuName.empty() ? "" : " &middot; ", htmlEsc(u.ecuName).c_str(),
                    !u.statusRead ? "" : u.mil ? "bad" : "ok", !u.statusRead ? "?" : u.mil ? "ON" : "off");
            int done = 0; for (auto &mo : u.monitors) if (mo.complete) done++;
            if (!u.monitors.empty()) fprintf(f, "<div><b class=\"%s\">%d / %d</b>readiness monitors complete</div>", done == (int)u.monitors.size() ? "ok" : "bad",
                                             done, (int)u.monitors.size());
            fprintf(f, "<div><b class=\"%s\">%d</b>emission code(s)</div></div>\n", u.dtcCount ? "bad" : "ok", u.dtcCount);
            std::string nr; for (auto &mo : u.monitors) if (!mo.complete) nr += (nr.empty() ? "" : ", ") + htmlEsc(mo.name);
            if (!nr.empty()) fprintf(f, "<p class=\"mut\">Not ready yet: %s. These complete by themselves while driving.</p>\n", nr.c_str());
            bool head = false;
            auto codes = [&](const char *what, const std::vector<std::string> &cs) {
                for (auto &c : cs) {
                    if (!head) { fprintf(f, "<table><tr><th>Code</th><th>Fault</th><th>Kind</th></tr>\n"); head = true; }
                    fprintf(f, "<tr><td><code>%s</code></td><td>%s</td><td>%s</td></tr>\n", c.c_str(), htmlEsc(obdCodeText(c)).c_str(), what);
                } };
            codes("stored", u.stored); codes("pending", u.pending); codes("permanent", u.permanent);
            if (head) fprintf(f, "</table>\n");
        }
        fprintf(f, "<h2>All control units</h2><table><tr><th>Control unit</th><th>Address</th><th>Protocol</th><th>Faults</th><th>Identification</th></tr>\n");
        for (auto &r : scan) {
            if (r.present) fprintf(f, "<tr><td>%s</td><td><code>%X</code></td><td>%s</td><td class=\"%s\">%d</td><td class=\"env\">%s</td></tr>\n", htmlEsc(r.name).c_str(),
                                   (unsigned)r.req, r.proto == PROTO_UDS ? "UDS" : "KWP2000", r.faults.empty() ? "ok" : "bad", (int)r.faults.size(), htmlEsc(r.ident).c_str());
            else fprintf(f, "<tr class=\"mut\"><td>%s</td><td><code>%X</code></td><td colspan=\"3\">no answer (not fitted or asleep)</td></tr>\n", htmlEsc(r.name).c_str(), (unsigned)r.req);
        }
        fprintf(f, "</table>\n");
        if (!scanSkipped.empty()) {
            fprintf(f, "<p class=\"mut\">%s: ", htmlEsc(scanSkippedWhy).c_str());
            for (size_t i = 0; i < scanSkipped.size(); i++) fprintf(f, "%s%s", i ? ", " : "", htmlEsc(scanSkipped[i]).c_str());
            fprintf(f, "</p>\n");
        }
        fprintf(f, "<p class=\"mut\">Faults that come straight back after clearing are still present. To keep this report as a PDF, print it from the browser.</p></body></html>\n");
        fclose(f); return true;
    }

    // The gateway's installation list (VW "Gateway Component List"): one bit per diagnostic address, set when the
    // gateway is coded to expect that unit. The field names of the list (Node_0xNN) give each address's bit.
    std::vector<int> readInstalled(Bus &b) {
        std::vector<int> o;
        for (auto &m : pack.mods) {
            if (m.addr != 0x19 || m.ids.empty()) continue;
            for (auto &sv : m.svc) {
                if (sv.cls != "C" || sv.rs.size() < 3 || pack.S(sv.name) != "Gateway Component List") continue;
                double sid = -1, did = -1;
                if (!constAt(sv, 0, sid) || sid != 0x22 || !constAt(sv, 1, did)) continue;
                const pk::Param &dr = sv.rs.back();
                if (dr.dop < 0 || dr.dop >= (int)pack.dops.size() || pack.dops[dr.dop].t != 't') continue;
                const std::pair<uint32_t, uint32_t> *id = nullptr; for (auto &pp : m.ids) if (b.reaches(pp.first)) { id = &pp; break; }
                if (!id || !link(b, m, *id)) return o;
                std::vector<uint8_t> r;
                if (!b.xfer({0x22, (uint8_t)((int)did >> 8), (uint8_t)did}, r, 1500) || r.size() < 4 || r[0] != 0x62) return o;
                for (auto &f : pack.dops[dr.dop].f) {
                    const std::string &n = pack.S(f.name);
                    if (n.rfind("Node_0x", 0) != 0 || f.hasConst) continue;
                    size_t at = (size_t)dr.byte + f.byte;
                    if (at < r.size() && (r[at] >> f.bit) & 1) o.push_back((int)strtol(n.c_str() + 7, nullptr, 16));
                }
                std::sort(o.begin(), o.end()); o.erase(std::unique(o.begin(), o.end()), o.end());
                return o;
            }
        }
        return o;
    }
    void actScanAll(Bus &b) {
        lastTxt = openReport("scan"); lastHtml.clear(); scan.clear(); scanSkipped.clear();
        {   // why some units are left out: on CAN, units only on Ethernet; on Ethernet, units only on CAN; else sub-bus units
            bool eth = false, can = false;
            for (auto &m : pack.mods) for (auto &pp : m.ids) (Bus::isDoip(pp.first) ? eth : can) = true;
            scanSkippedWhy = b.reaches(Bus::DOIP_MARK | 0x1010) ? "Not reachable over Ethernet (DoIP) - they answer only on the diagnostic CAN"
                           : eth ? "Not reachable with this adapter (they answer only over Ethernet / DoIP, or sit on a sub-bus)"
                                 : "Not reachable directly on the diagnostic connector (sub-bus units)";
            (void)can;
        }
        if (vin.empty()) vin = readVin(b);
        rep("=== SCAN ALL MODULES - " + pack.title + " - " + stampNow() + " ===");
        if (!vin.empty()) rep("VIN " + vinShown());
        installed = readInstalled(b);
        if (!installed.empty()) {
            std::string t = "Gateway installation list (" + std::to_string(installed.size()) + " units):";
            for (int a : installed) { char x[8]; snprintf(x, sizeof x, " %02X", a); t += x; }
            rep(t);
        }
        int found = 0, faults = 0;
        for (int i = 0; i < (int)pack.mods.size(); i++) {
            if (stop) break;
            const pk::Module &m = pack.mods[i];
            if (!reachable(b, m)) { scanSkipped.push_back(modName(m)); continue; }
            ScanRow row; scanOne(b, i, true, row);
            printRow(row, true);
            if (!row.present && m.addr >= 0 && std::count(installed.begin(), installed.end(), m.addr)) {
                row.missing = true; row.note = "coded as installed in the gateway, but does not answer";
            }
            if (row.present) { found++; faults += (int)row.faults.size(); }
            scan.push_back(row);
        }
        // a unit is often defined twice (UDS and KWP): it is missing only if no definition answered, and is listed once
        int missing = 0; std::vector<int> seen;
        for (auto &x : scan) {
            if (!x.missing) continue;
            int a = pack.mods[x.mod].addr;
            bool answered = false; for (auto &y : scan) if (y.present && pack.mods[y.mod].addr == a) answered = true;
            if (answered || std::count(seen.begin(), seen.end(), a)) { x.missing = false; x.note.clear(); continue; }
            seen.push_back(a); missing++;
        }
        for (auto &x : scan) if (x.missing) rep(rowHeader(x) + " !! " + x.note);
        std::string unknown;
        for (int a : installed) {
            bool known = false; for (auto &m : pack.mods) if (m.addr == a) known = true;
            if (!known) { char x[8]; snprintf(x, sizeof x, " %02X", a); unknown += x; }
        }
        rep("");
        rep("Modules answering: " + std::to_string(found) + "   Faults: " + std::to_string(faults) +
            (missing ? "   Installed but not answering: " + std::to_string(missing) : ""));
        if (!unknown.empty()) rep("Installed per the gateway, not in the vehicle data:" + unknown);
        // emissions (SAE J1979): warning lamp, readiness and codes, as an inspection station reads them
        scanObd.clear();
        if (!stop && !pack.mods.empty()) {
            scanObd = obd::find(b, obdDoip());
            for (auto &u : scanObd) {
                if (stop) break;
                obd::readAll(b, u);
                char id[8]; snprintf(id, sizeof id, "%03X", u.rx);
                rep(""); rep("Emissions (OBD-II) " + std::string(id) + (u.ecuName.empty() ? "" : " " + u.ecuName) + ": warning lamp " +
                    (u.statusRead ? (u.mil ? "ON" : "off") : "not read") + ", " + std::to_string(u.dtcCount) + " emission code(s)");
                int notReady = 0; std::string nr;
                for (auto &mo : u.monitors) if (!mo.complete) { notReady++; nr += (nr.empty() ? "" : ", ") + mo.name; }
                if (!u.monitors.empty()) rep("  Readiness: " + std::to_string(u.monitors.size() - notReady) + " of " + std::to_string(u.monitors.size()) +
                                             " monitors complete" + (nr.empty() ? "" : " (not yet: " + nr + ")"));
                auto codes = [&](const char *what, const std::vector<std::string> &cs) {
                    for (auto &c : cs) { std::string t = obdCodeText(c); rep(std::string("  ") + what + " " + c + (t.empty() ? "" : "  " + t)); } };
                codes("stored", u.stored); codes("pending", u.pending); codes("permanent", u.permanent);
            }
        }
        if (!scanSkipped.empty()) {
            std::string t = scanSkippedWhy + ": ";
            for (size_t i = 0; i < scanSkipped.size(); i++) t += (i ? ", " : "") + scanSkipped[i];
            rep(t);
        }
        closeReport();
        if (!lastTxt.empty() && !stop) {
            std::string h = lastTxt.substr(0, lastTxt.size() - 4) + ".html";
            if (writeHtml(h)) { lastHtml = h; log("Report (HTML, printable): " + h); }
        }
    }
    void actClearAll(Bus &b) {
        openReport("clear");
        rep("=== CLEAR ALL FAULTS - " + pack.title + " ===");
        for (auto &m : pack.mods) {
            if (stop) break;
            for (auto &pp : m.ids) {
                ModResult mr;
                if (!b.reaches(pp.first)) continue;
                if (!link(b, m, pp)) break;
                readFaults(b, m.proto, mr);
                if (!mr.present) continue;
                bool ok = clearFaults(b, mr.proto ? mr.proto : m.proto);
                rep(std::string(ok ? "[OK]    " : "[FAIL]  ") + modName(m) + (ok ? "" : "  (" + nrcText(b.lastNrc) + ")"));
                break;
            }
        }
        rep("Done. Run SCAN again: faults that come straight back are real and still present.");
        closeReport();
    }
    // Read (and optionally clear) the fault memory of one module, with the full status and environment detail.
    bool moduleFaults(Bus &b, int mi, bool clear) {
        if (mi < 0 || mi >= (int)pack.mods.size()) return false;
        const pk::Module &m = pack.mods[mi]; ScanRow row; ModResult mr;
        if (!scanOne(b, mi, true, row, &mr)) { out("Module does not answer."); return false; }
        printRow(row, false, true);
        if (clear) {
            bool ok = clearFaults(b, mr.proto ? mr.proto : m.proto);
            out(ok ? "[OK] fault memory cleared" : "[REFUSED] " + nrcText(b.lastNrc));
            return ok;
        }
        return true;
    }

    // ------------------------------------------------------------ vehicle detection
    // VIN from the first control unit that gives one. Tried on the addresses every supported line shares.
    std::string readVin(Bus &b) {
        static const struct { uint32_t tx, rx; } P[] = {{0x7E0, 0x7E8}, {0x710, 0x77A}, {0x714, 0x77E}, {0x713, 0x77D}, {0x715, 0x77F},
                                                         {0x17FC0076, 0x17FE0076}, {0x17FC0010, 0x17FE0010}, {0x17FC007B, 0x17FE007B},
                                                         // DoIP (Ethernet): the gateway, instruments and engine of the VW Group cars that have it
                                                         {Bus::DOIP_MARK | 0x1010, Bus::DOIP_MARK | 0x1010}, {Bus::DOIP_MARK | 0x3109, Bus::DOIP_MARK | 0x3109},
                                                         {Bus::DOIP_MARK | 0x3076, Bus::DOIP_MARK | 0x3076}};
        std::vector<uint8_t> r;
        std::vector<std::pair<uint32_t, uint32_t>> ps;
        if (b.entityId) ps.push_back({b.entityId, b.entityId});                // the DoIP entity first: it is the gateway
        for (auto &p : P) ps.push_back({p.tx, p.rx});
        for (auto &p : ps) {
            if (stop) break;
            if (!b.reaches(p.first)) continue;
            if (!b.target(p.first, p.second, LINK_CAN)) continue;
            if (b.xfer({0x22, 0xF1, 0x90}, r, 500) && r.size() >= 20) { std::string v = vinFromBytes(r.data() + 3, r.size() - 3); if (!v.empty()) return v; }
            if (b.noBus) break;                                                    // no car on the socket: asking more is pointless
            if (!b.gotAnswer) continue;                                              // nobody at this address
            if (b.xfer({0x1A, 0x90}, r, 500) && r.size() >= 19) { std::string v = vinFromBytes(r.data() + 2, r.size() - 2); if (!v.empty()) return v; }
            if (p.first == 0x7E0 && b.xfer({0x09, 0x02}, r, 500) && r.size() >= 19) { std::string v = vinFromBytes(r.data() + 2, r.size() - 2); if (!v.empty()) return v; }
        }
        return "";
    }
    // Without a VIN: read the part numbers of whatever answers and take the model type most of them start
    // with (VW part numbers begin with the product code of the model line, e.g. 5G0 920 ...). Returns "" when undecided.
    std::string identifyByPartNumbers(Bus &b, const std::vector<PackInfo> &packs) {
        static const struct { uint32_t tx, rx; } P[] = {{0x710, 0x77A}, {0x714, 0x77E}, {0x713, 0x77D}, {0x715, 0x77F}, {0x70E, 0x778}, {0x70C, 0x776},
                                                         {0x712, 0x77C}, {0x70B, 0x775}, {0x746, 0x7B0}, {0x70F, 0x779}, {0x755, 0x7BF}, {0x7E0, 0x7E8},
                                                         {Bus::DOIP_MARK | 0x1010, 0}, {Bus::DOIP_MARK | 0x3109, 0}, {Bus::DOIP_MARK | 0x3076, 0},
                                                         {Bus::DOIP_MARK | 0x1013, 0}, {Bus::DOIP_MARK | 0x1015, 0}, {Bus::DOIP_MARK | 0x1046, 0}};
        std::map<std::string, int> votes; std::vector<uint8_t> r;
        for (auto &p : P) {
            if (stop || b.noBus) break;
            if (!b.reaches(p.tx)) continue;
            if (!b.target(p.tx, p.rx ? p.rx : p.tx, LINK_CAN)) continue;
            std::string pn;
            if (b.xfer({0x22, 0xF1, 0x87}, r, 500) && r.size() > 3) pn = printable(r.data() + 3, r.size() - 3);
            else if (b.gotAnswer && b.xfer({0x1A, 0x9B}, r, 500) && r.size() > 2) pn = printable(r.data() + 2, r.size() - 2);
            std::string c; for (char ch : pn) if (ch != ' ' && ch != '.' && ch != '-') c += ch;
            if (c.size() < 3) continue;
            int k = matchPack(packs, c.substr(0, 3), true);
            if (k >= 0) votes[packs[k].id]++;
        }
        std::string best; int bn = 0, second = 0;
        for (auto &v : votes) { if (v.second > bn) { second = bn; bn = v.second; best = v.first; } else if (v.second > second) second = v.second; }
        return bn > 0 && bn > second ? best : "";
    }
    // Which pack fits the connected car? Returns an index into 'packs' or -1; 'how' says what decided it.
    int detectVehicle(Bus &b, const std::vector<PackInfo> &packs, std::string &how) {
        b.noBus = false;
        vin = readVin(b);
        if (vin.empty() && b.noBus) { how = "no car: the adapter sees no diagnostic bus (CAN ERROR) - is it plugged into the car with the ignition on?"; return -1; }
        if (!vin.empty()) {
            std::string type = vinModelType(vin);
            int k = matchPack(packs, type);
            how = "VIN " + vinShown() + (type.empty() ? "" : "  (model type " + type + (vinModelYear(vin) ? ", model year " + std::to_string(vinModelYear(vin)) : "") + ")");
            if (k >= 0) return k;
            how += " - no data pack for this model type";
        } else how = "no VIN answer";
        std::string id = identifyByPartNumbers(b, packs);
        if (!id.empty())
            for (int i = 0; i < (int)packs.size(); i++) if (packs[i].id == id && packs[i].lang != "de") { how += "; identified by control-unit part numbers"; return i; }
        if (!id.empty())
            for (int i = 0; i < (int)packs.size(); i++) if (packs[i].id == id) { how += "; identified by control-unit part numbers"; return i; }
        return -1;
    }

    // ------------------------------------------------------------ module functions (data-pack driven)
    static int sidOf(const pk::Service &s) { for (auto &p : s.rq) if (p.hasConst && p.byte == 0) return (int)p.cval; return -1; }
    static bool constAt(const pk::Service &s, int byte, double &v) { for (auto &p : s.rq) if (p.hasConst && p.byte == byte) { v = p.cval; return true; } return false; }
    static std::string stripSuffix(std::string n) {
        static const char *suf[] = {" Request Routine Results", " RequestRoutineResults", " RequestRoutineResult", " Start Routine", " StartRoutine",
            " Stop Routine", " StopRoutine", " Short Term Adjustment", " Return Control To Ecu", " Return Control To ECU",
            " Freeze Current State", " Read Data By Identifier", " ReadDataByIdentifier", " Read Read", " Read", " Write"};
        for (const char *s : suf) { size_t l = strlen(s); if (n.size() > l && n.compare(n.size() - l, l, s) == 0) return n.substr(0, n.size() - l); }
        return n;
    }
    // var: the unit's ECU variant (-1 unknown: every variant's functions; of a function defined differently per
    // variant only the first definition is listed)
    std::vector<Entry> buildEntries(const pk::Module &m, int var = -1) const {
        std::vector<Entry> es; std::map<std::string, int> grp; std::map<std::string, int> seenKey;
        for (int i = 0; i < (int)m.svc.size(); i++) {
            const pk::Service &s = m.svc[i];
            if (s.cls == "E") continue;                // environment-data layout, used by the fault reader
            if (!inVariant(s, var)) continue;
            if (!s.vars.empty()) {                      // one definition per name and identifier
                std::string k = pack.S(s.name) + "\x1f";
                for (auto &p : s.rq) if (p.hasConst && p.byte <= 3) k += std::to_string((long long)p.cval) + ",";
                if (seenKey.count(k)) continue;
                seenKey[k] = i;
            }
            int sid = sidOf(s); double sub = -1, key = -1;
            std::string gk; int role = 0;          // 0 main, 1 stop, 2 result, 3 return-control
            double vw = -1;
            if ((sid == 0x31 || sid == 0x32) && constAt(s, 1, vw) && (vw == 0xB8 || vw == 0xB9 || vw == 0xBA) && constAt(s, 2, key)) {
                // VW2000 routines by local identifier: 31 B8 <id> start, 31 BA <id> result, 32 B8 <id> stop;
                // 31 B9 <id> "continue" is a manual step of the procedure and stays a separate function
                gk = "V" + std::to_string((long long)key);
                if (vw == 0xB9) gk += "c";
                role = sid == 0x32 ? 1 : vw == 0xBA ? 2 : 0;
            } else if (sid == 0x31 && m.proto != PROTO_KWP && constAt(s, 1, sub) && sub >= 1 && sub <= 3 && constAt(s, 2, key)) {
                constAt(s, 2, key); gk = "R" + std::to_string((long long)key);
                role = sub == 2 ? 1 : sub == 3 ? 2 : 0;
            } else if (sid == 0x31 || sid == 0x32 || sid == 0x33) {
                constAt(s, 1, key); gk = "R" + std::to_string((long long)key); role = sid == 0x32 ? 1 : sid == 0x33 ? 2 : 0;
            } else if (sid == 0x2F && constAt(s, 1, key)) {
                double ctl = -1; constAt(s, 3, ctl); gk = "A" + std::to_string((long long)key);
                role = ctl == 0 ? 3 : ctl == 2 ? -1 : 0;
            } else if (sid == 0x30 && constAt(s, 1, key)) {
                double ctl = -1; constAt(s, 2, ctl); gk = "A" + std::to_string((long long)key); role = ctl == 0 ? 3 : 0;
            }
            if (role < 0) continue;                // "freeze current state" is not offered
            int e;
            if (!gk.empty() && grp.count(gk)) e = grp[gk];
            else {
                e = (int)es.size(); es.push_back(Entry());
                es[e].cat = s.cls.empty() ? 'O' : s.cls[0];
                if (!gk.empty()) grp[gk] = e;
            }
            Entry &en = es[e];
            if (role == 0 && en.main < 0) { en.main = i; en.name = stripSuffix(pack.S(s.name)); en.cat = s.cls.empty() ? 'O' : s.cls[0]; }
            else if (role == 1) en.stop = i; else if (role == 2) en.result = i; else if (role == 3) en.ret = i;
            if (en.name.empty()) en.name = stripSuffix(pack.S(s.name));
        }
        // routines that only have a result (status read) become readable entries
        for (auto &e : es) if (e.main < 0 && e.result >= 0) e.main = e.result;
        es.erase(std::remove_if(es.begin(), es.end(), [](const Entry &e) { return e.main < 0; }), es.end());
        std::stable_sort(es.begin(), es.end(), [](const Entry &a, const Entry &b) { return a.name < b.name; });
        return es;
    }
    void selectModule(int mi) { curMod = mi; entries = mi >= 0 && mi < (int)pack.mods.size() ? buildEntries(pack.mods[mi], variantOf(mi)) : std::vector<Entry>(); }

    // session handling: enter the extended session when the service does not run in the default one
    void ensureSession(Bus &b, const pk::Service &s, int proto) {
        if (s.sess & pk::S_DEFAULT) return;
        std::vector<uint8_t> r;
        if (proto == PROTO_KWP) b.xfer({0x10, 0x89}, r, 1500); else b.xfer({0x10, 0x03}, r, 1500);
    }
    void testerPresent(Bus &b, int proto) {
        std::vector<uint8_t> r;
        if (proto == PROTO_KWP) b.xfer({0x3E, 0x01}, r, 300); else b.send({0x3E, 0x80});
    }
    // A unit this adapter can reach at all (a DoIP-only unit is not reachable over CAN, a CAN-only unit not over DoIP).
    static bool reachable(const Bus &b, const pk::Module &m) { for (auto &pp : m.ids) if (b.reaches(pp.first)) return true; return false; }
    bool connectModule(Bus &b, const pk::Module &m, int &proto) {
        for (auto &pp : m.ids) {
            if (!b.reaches(pp.first)) continue;
            if (!link(b, m, pp)) return false;
            std::vector<uint8_t> r;
            if (m.proto != PROTO_KWP && !kwpOnly(b)) { b.xfer({0x10, 0x01}, r, 600); if (b.gotAnswer) { proto = PROTO_UDS; return true; } }
            b.xfer({0x10, 0x81}, r, 600);
            if (b.gotAnswer) { proto = (b.lastNrc == 0x12 || b.lastNrc == 0x11) && !kwpOnly(b) ? PROTO_UDS : PROTO_KWP; return true; }
        }
        return false;
    }
    void printValues(const std::vector<pk::Value> &vs) {
        for (auto &v : vs) {
            std::string ind((size_t)std::max(0, v.depth - 1) * 2, ' ');
            if (v.text.empty() && v.unit.empty()) out(ind + v.name + ":");
            else out(ind + v.name + " = " + v.text + (v.unit.empty() ? "" : " " + v.unit));
        }
    }

    // Unlock coding security access for a module with the local key file. Returns true if the module is
    // unlocked (or was already open); otherwise 'why' holds a readable reason.
    // The key is computed locally. A wrong key costs one of the control unit's unlock attempts, so nothing
    // is ever sent on a guess: no mapped algorithm, a seed of unexpected length or a missing key file all
    // end here with a message and without a key on the bus.
    // VW security access with the unit's login code (what the workshop literature lists per unit, e.g. for an
    // adaptation): 27 <lvl> -> seed, 27 <lvl+1> <seed + code>. lvl is the additive "Login" level the data pack
    // names for the unit (loginLevel, from the ODX; 0 -> the usual 0x03). Only with a code known for this unit.
    bool vwLogin(Bus &b, uint32_t code, int proto, std::string &why, int loginLevel = 0) {
        uint8_t lvl = loginLevel ? (uint8_t)loginLevel : 0x03;
        std::vector<uint8_t> r;
        if (proto == PROTO_KWP) b.xfer({0x10, 0x89}, r, 1500); else b.xfer({0x10, 0x03}, r, 1500);
        if (!b.xfer({0x27, lvl}, r, 2000)) { why = b.gotAnswer ? "seed request refused (" + nrcText(b.lastNrc) + ")" : "no answer to the seed request"; return false; }
        std::vector<uint8_t> seed(r.begin() + (r.size() >= 2 ? 2 : r.size()), r.end());
        bool allzero = !seed.empty(); for (uint8_t x : seed) if (x) { allzero = false; break; }
        if (seed.empty() || allzero) return true;
        if (seed.size() != 2 && seed.size() != 4) { why = "seed of unexpected length - not sending a key"; return false; }
        uint64_t sv = 0; for (uint8_t x : seed) sv = (sv << 8) | x;
        uint64_t mask = seed.size() == 4 ? 0xFFFFFFFFull : 0xFFFFull, key = (sv + code) & mask;
        std::vector<uint8_t> req = {0x27, (uint8_t)(lvl + 1)};
        for (int i = (int)seed.size() - 1; i >= 0; i--) req.push_back((uint8_t)(key >> (8 * i)));
        if (b.xfer(req, r, 2000)) return true;
        why = b.gotAnswer ? "login code rejected by the control unit (" + nrcText(b.lastNrc) + ") - check the code; not retrying" : "no answer to the key";
        return false;
    }
    // ------------------------------------------------------------ protection of vehicle diagnostics (SFD)
    // The unit gives a challenge (routine "request data"), the manufacturer's authorization service signs an unlock
    // token for it through the user's own account, the unit checks the token (routine "unlock"). The engine only
    // carries bytes between the unit and the user's token source: it never makes, keeps or changes a token.
    struct PvdState { bool read = false, none = false; int mode = -1, role = -1, type = -1, status = -1, dur = -1; std::string text; };
    std::map<int, PvdState> pvdSeen;                 // module index -> last state read

    PvdState pvdStatus(Bus &b, int mi) {
        PvdState st;
        if (!pack.pvd.ok || mi < 0 || mi >= (int)pack.mods.size()) return st;
        const pk::Module &m = pack.mods[mi]; int proto = m.proto;
        if (!connectModule(b, m, proto)) { st.text = "the unit does not answer"; return st; }
        if (proto == PROTO_KWP) { st.text = "this unit has no online authorization"; return st; }
        return pvdReadStatus(b, mi);
    }
    // the same on a unit already connected (keeps its session)
    PvdState pvdReadStatus(Bus &b, int mi) {
        PvdState st; const pk::Pvd &p = pack.pvd;
        std::vector<uint8_t> r;
        // the records have a fixed size and values from the library's tables: anything else is not this record
        if (p.didMode >= 0 && b.xfer({0x22, (uint8_t)(p.didMode >> 8), (uint8_t)p.didMode}, r, 1500) && r.size() == 4 &&
            (p.mode.empty() || p.mode.count(r[3]))) st.mode = r[3];
        if (b.xfer({0x22, (uint8_t)(p.didStatus >> 8), (uint8_t)p.didStatus}, r, 1500) && r.size() == 7 &&
            (p.type.empty() || r[4] == 0 || p.type.count(r[4]))) {
            st.read = true; st.role = r[3]; st.type = r[4]; st.status = r[5]; st.dur = r[6];
            if (st.mode < 0) st.mode = 1;                // an older library has no mode record: the status record says it is there
        } else if (st.mode < 0) {
            st.none = b.gotAnswer;                       // it answers, but has no such protection
            st.text = "this unit has no online authorization (" + (!b.gotAnswer ? std::string("no answer") : b.lastNrc ? nrcText(b.lastNrc)
                                                                   : std::string("it has no such record")) + ")";
            pvdSeen[mi] = st; return st;
        }
        st.read = true;
        if (st.mode == 0) st.text = "not protected: " + pk::Pvd::of(p.mode, 0);
        else if (st.type <= 0) st.text = "protected (" + pk::Pvd::of(p.mode, st.mode) + "), not unlocked";
        else st.text = "unlocked: " + pk::Pvd::of(p.type, st.type) + ", role " + pk::Pvd::of(p.role, st.role) +
                       (st.type == 1 && st.dur > 0 ? ", " + pk::Pvd::of(p.dur, st.dur) + " left" : "");
        pvdSeen[mi] = st;
        return st;
    }
    // 31 01 <rid> <option>: the unit's answer is a status byte (routine status low nibble, result high nibble)
    // followed by the record. A routine still running is asked for its results until it is done.
    bool pvdRoutine(Bus &b, int rid, const std::vector<uint8_t> &option, std::vector<uint8_t> &rec, int &rstat, std::string &why) {
        std::vector<uint8_t> rq = {0x31, 0x01, (uint8_t)(rid >> 8), (uint8_t)rid}, r;
        rq.insert(rq.end(), option.begin(), option.end());
        log("> " + hexStr(rq));
        if (!b.xfer(rq, r, 5000)) {
            why = b.sendFailed ? "the adapter could not send it" : b.gotAnswer ? "refused: " + nrcText(b.lastNrc) : "no answer";
            return false;
        }
        log("< " + hexStr(r));
        for (int k = 0; r.size() == 5 && (r[4] & 0x0F) == 1 && k < 20 && !stop; k++) {      // active, no record yet
            std::vector<uint8_t> x;
            if (b.xfer({0x31, 0x03, (uint8_t)(rid >> 8), (uint8_t)rid}, x, 3000)) { r = x; log("< " + hexStr(r)); }
            else break;
        }
        if (r.size() < 5 || r[0] != 0x71) { why = "unexpected answer " + hexStr(r); return false; }
        rstat = r[4]; rec.assign(r.begin() + 5, r.end());
        return true;
    }
    bool pvdPrepare(Bus &b, int mi, std::string &why) {
        if (!pack.pvd.ok) { why = "the vehicle data has no online authorization (rebuild it from an installation that has it)"; return false; }
        if (mi < 0 || mi >= (int)pack.mods.size()) { why = "no unit"; return false; }
        const pk::Module &m = pack.mods[mi]; int proto = m.proto;
        if (!connectModule(b, m, proto)) { why = "the unit does not answer"; return false; }
        if (proto == PROTO_KWP) { why = "this unit has no online authorization"; return false; }
        std::vector<uint8_t> r; b.xfer({0x10, 0x03}, r, 1500);
        return true;
    }
    // The challenge the authorization service signs. reqType: the request kind of the library ("unlock request" = 2).
    bool pvdChallenge(Bus &b, int mi, int reqType, std::vector<uint8_t> &challenge, std::string &why) {
        if (!pvdPrepare(b, mi, why)) return false;
        int rstat = 0;
        if (!pvdRoutine(b, pack.pvd.ridData, {(uint8_t)reqType}, challenge, rstat, why)) return false;
        if (challenge.empty()) { why = "the unit gave no challenge (" + pk::Pvd::of(pack.pvd.rstat, rstat & 0x0F) + ")"; return false; }
        return true;
    }
    // Hands the token from the authorization service to the unit; result: the unit's own verdict as text.
    bool pvdUnlock(Bus &b, int mi, const std::vector<uint8_t> &token, std::string &result) {
        if (token.empty()) { result = "no token"; return false; }
        if (!pvdPrepare(b, mi, result)) return false;
        std::vector<uint8_t> rec; int rstat = 0;
        if (!pvdRoutine(b, pack.pvd.ridUnlock, token, rec, rstat, result)) return false;
        int code = rec.empty() ? -1 : rec[0];
        result = code < 0 ? pk::Pvd::of(pack.pvd.rstat, rstat & 0x0F) : pk::Pvd::of(pack.pvd.unlock, code);
        for (auto &c : result) if (c == '_') c = ' ';
        pvdSeen.erase(mi);
        return code == 0;
    }
    // Ends an unlock (needed for the persistent kind; the others run out by themselves).
    bool pvdLock(Bus &b, int mi, std::string &result) {
        if (pack.pvd.ridLock < 0) { result = "the vehicle data has no lock routine"; return false; }
        if (!pvdPrepare(b, mi, result)) return false;
        std::vector<uint8_t> rec; int rstat = 0;
        if (!pvdRoutine(b, pack.pvd.ridLock, {}, rec, rstat, result)) return false;
        result = rec.empty() ? pk::Pvd::of(pack.pvd.rstat, rstat & 0x0F) : pk::Pvd::of(pack.pvd.lock, rec[0]);
        for (auto &c : result) if (c == '_') c = ' ';
        pvdSeen.erase(mi);
        return rec.empty() ? (rstat & 0x0F) == 4 || (rstat >> 4) == 2 : rec[0] == 0;
    }

    // A known login code for the module from the pack, narrowed by the read variant and (when given) the
    // service. Only additive codes are returned here, because vwLogin is additive; a non-additive entry
    // (algo set) belongs to the seed/key path and is skipped. The most specific match wins.
    bool knownLogin(const pk::Module &m, int mi, int svc, uint32_t &out) {
        int var = modVar.count(mi) ? modVar[mi] : -1;
        const pk::LoginCode *best = nullptr; int bscore = -1;
        for (auto &lc : m.logins) {
            if (lc.algo != -1) continue;
            if (lc.var  != -1 && lc.var  != var) continue;
            if (lc.func != -1 && lc.func != svc) continue;
            int score = (lc.func != -1 ? 2 : 0) + (lc.var != -1 ? 1 : 0);
            if (score > bscore) { best = &lc; bscore = score; }
        }
        if (best) out = best->code;
        return best != nullptr;
    }

    bool securityUnlock(Bus &b, const pk::Module &m, int proto, std::string &why, int svc = -1) {
        int mi = (int)(&m - pack.mods.data());
        // LoginCode layer: a code the user entered for this unit overrides; otherwise a known code from the pack.
        if (m.sk.empty() && mi >= 0 && mi < (int)pack.mods.size()) {
            uint32_t lcode;
            if (login.count(mi)) return vwLogin(b, login[mi], proto, why, m.loginLevel);
            if (knownLogin(m, mi, svc, lcode)) return vwLogin(b, lcode, proto, why, m.loginLevel);
        }
        if (m.sk.empty() && pack.pvd.ok && mi >= 0 && mi < (int)pack.mods.size() && m.proto != PROTO_KWP) {
            PvdState st = pvdSeen.count(mi) ? pvdSeen[mi] : pvdReadStatus(b, mi);
            if (st.read && st.mode > 0) {
                std::vector<uint8_t> r; b.xfer({0x10, 0x03}, r, 1500);        // back to the session the write needs
                why = st.type > 0 ? "the unit is unlocked online (" + st.text + ") but still refuses: this function needs an unlock with a higher role"
                                  : "this unit is protected by online authorization (SFD): unlock it with your account in Coding > Online authorization, then try again";
                return false;
            }
        }
        if (m.sk.empty() && (m.sfd || pack.sfd)) {
            why = "this vehicle line protects coding with online authentication (SFD): the unlock comes from the "
                  "manufacturer's server and is not available offline. Fault memory, live data, tests and routines are not affected";
            return false;
        }
        if (m.sk.empty()) { why = "this unit needs security access: enter its login code (Coding > Security access) and try again"; return false; }
        const sk::Key *k = sk::find(m.sk);
        if (!k) {
            why = sk::loaded() ? ("algorithm " + m.sk + " is not in the key file")
                               : "key file opis.keys not found - coding writes disabled";
            return false;
        }
        if (m.saBytes && m.saBytes != k->nb) { why = "key length of " + m.sk + " does not fit this control unit - not sending a key"; return false; }
        std::vector<uint8_t> r;
        if (proto == PROTO_KWP) b.xfer({0x10, 0x89}, r, 1500); else b.xfer({0x10, 0x03}, r, 1500);
        std::vector<uint8_t> levels;
        if (m.saLevel) levels.push_back((uint8_t)m.saLevel);            // the coding level named by the data pack
        else { levels.push_back(0x03); levels.push_back(0x01); }        // older packs: coding level, then the generic one
        for (uint8_t lvl : levels) {
            if (!b.xfer({0x27, lvl}, r, 2000)) {
                if ((b.lastNrc == 0x12 || b.lastNrc == 0x11) && levels.size() > 1) continue;      // level unknown -> try the other
                why = b.gotAnswer ? "seed request refused (" + nrcText(b.lastNrc) + ")" : "no answer to the seed request";
                return false;
            }
            std::vector<uint8_t> seed(r.begin() + (r.size() >= 2 ? 2 : r.size()), r.end());
            bool allzero = !seed.empty(); for (uint8_t x : seed) if (x) { allzero = false; break; }
            if (seed.empty() || allzero) return true;           // already unlocked
            if ((int)seed.size() < k->nb) { why = "seed is shorter than " + m.sk + " expects - not sending a key"; return false; }
            if ((int)seed.size() > k->nb) {
                if (m.saBytes == 0) { why = "seed length does not match " + m.sk + " - not sending a key"; return false; }
                seed.resize(k->nb);
            }
            std::vector<uint8_t> key;
            if (!sk::compute(*k, seed, key)) { why = "key computation failed for " + m.sk; return false; }
            std::vector<uint8_t> req = {0x27, (uint8_t)(lvl + 1)};
            req.insert(req.end(), key.begin(), key.end());
            if (b.xfer(req, r, 2000)) return true;              // {0x67, lvl+1} = unlocked
            why = b.gotAnswer ? "key rejected by control unit (" + nrcText(b.lastNrc) + ") - not retrying" : "no answer to the key";
            return false;
        }
        why = "control unit did not offer the coding security level"; return false;
    }

    // run one service; returns true on a positive answer
    std::vector<uint8_t> lastResp;                 // the last positive answer of runService / exchange
    bool runService(Bus &b, const pk::Module &m, int si, int proto, const pk::Inputs &in, std::vector<pk::Value> &vals, bool quiet = false) {
        const pk::Service &s = m.svc[si];
        std::vector<uint8_t> rq, r; std::string err;
        if (!pack.buildRequest(s, in, rq, err)) { out("[ERROR] " + err); return false; }
        if (!exchange(b, m, s, proto, rq, r, quiet)) return false;
        if (s.sem == "VWMB") {                                      // VW KWP measuring block: formula-coded values
            if (!vwDecodeBlock(r, vals)) { out("[DECODE] not a measuring block answer"); return false; }
            return true;
        }
        if (!pack.decode(s, r, vals, err)) { out("[DECODE] " + err); return false; }
        return true;
    }
    // Sends one request of service s: the session it needs, security access when the unit asks for it, retries.
    bool exchange(Bus &b, const pk::Module &m, const pk::Service &s, int proto, const std::vector<uint8_t> &rq, std::vector<uint8_t> &r, bool quiet) {
        ensureSession(b, s, proto);
        int si = (int)(&s - m.svc.data());                                             // service index, for a per-function login code
        bool triedUnlock = false;
        if (s.sess & 0x100) {                                                          // service needs the coding unlock
            std::string why; triedUnlock = true;
            if (securityUnlock(b, m, proto, why, si)) { if (!quiet) out("[UNLOCKED] security access granted" + (m.sk.empty() ? std::string() : " (" + m.sk + ")")); }
            else if (!quiet) out("[LOCKED] " + why);
        }
        if (!quiet) out("> " + hexStr(rq));
        bool ok = b.xfer(rq, r, 3000);
        if (!ok && (b.lastNrc == 0x7F || b.lastNrc == 0x7E || b.lastNrc == 0x80)) {   // retry in the extended session
            std::vector<uint8_t> x; if (proto == PROTO_KWP) b.xfer({0x10, 0x89}, x, 1500); else b.xfer({0x10, 0x03}, x, 1500);
            ok = b.xfer(rq, r, 3000);
        }
        if (!ok && b.lastNrc == 0x33 && !triedUnlock) {                               // security denied: unlock and retry once
            std::string why;
            if (securityUnlock(b, m, proto, why, si)) {
                if (!quiet) out("[UNLOCKED] security access granted" + (m.sk.empty() ? std::string() : " (" + m.sk + ")"));
                ok = b.xfer(rq, r, 3000);
            } else { if (!quiet) out("[LOCKED] " + why); b.lastNrc = 0x33; }
        }
        if (!ok) {
            // quiet bulk reads: "not offered by this unit version" is counted in the read summary, not listed one by one
            bool notOffered = b.lastNrc == 0x11 || b.lastNrc == 0x12 || b.lastNrc == 0x31;
            if (b.sendFailed || (quiet && notOffered)) return false;      // the adapter already said why it could not send
            int mi = (int)(&m - pack.mods.data());
            bool pvdLocked = pvdSeen.count(mi) && pvdSeen[mi].mode > 0;
            if (b.lastNrc) out("[REFUSED] " + nrcText(b.lastNrc) + (b.lastNrc != 0x33 ? "" : pvdLocked ? " - see above" :
                                                                (m.sfd || pack.sfd) && m.sk.empty() ? " - on this vehicle line coding needs the online authentication (SFD)" :
                                                                " - needs security access: enter the unit's login code (Coding > Security access)"));
            else out("[NO ANSWER] module did not respond");
            return false;
        }
        if (!quiet) out("< " + hexStr(r));
        lastResp = r;
        return true;
    }

    // ------------------------------------------------------------ long coding, field by field
    // The record of a coding read with the most named fields (VW: "Coding Value Textual" next to the raw bytes).
    void bestStruct(int di, size_t off, int depth, int &best, size_t &bestOff, size_t &bestN) const {
        if (di < 0 || di >= (int)pack.dops.size() || depth > 4) return;
        const pk::Dop &d = pack.dops[di];
        if (d.t != 't') return;
        size_t n = 0;
        for (auto &f : d.f) if (!f.hasConst && f.dop >= 0 && pack.dops[f.dop].t == 's') n++;
        if (n > bestN) { best = di; bestOff = off; bestN = n; }
        for (auto &f : d.f) if (f.dop >= 0) bestStruct(f.dop, off + (size_t)f.byte, depth + 1, best, bestOff, bestN);
    }
    // Is entry a coding read that can be edited field by field? Fills the layout part of c (no values).
    bool codingLayout(const pk::Module &m, const Entry &e, Coding &c) const {
        if (e.main < 0 || (e.cat != 'C' && e.cat != 'I')) return false;
        const pk::Service &s = m.svc[e.main];
        if (sidOf(s) != 0x22) return false;
        int best = -1; size_t bestOff = 0, bestN = 0;
        for (auto &p : s.rs) if (!p.hasConst && p.dop >= 0) { c.dataAt = (size_t)p.byte; bestStruct(p.dop, 0, 0, best, bestOff, bestN); break; }
        if (best < 0 || bestN < 2) return false;
        c.read = e.main; c.off = bestOff; c.fields.clear();
        for (auto &f : pack.dops[best].f) {
            if (f.hasConst || f.dop < 0 || pack.dops[f.dop].t != 's') continue;
            const pk::Dop &d = pack.dops[f.dop];
            bool ascii = d.base == pk::B_ASCII && d.lentype == 0 && d.bits >= 8 && d.bits % 8 == 0 && d.bits <= 512 && f.bit == 0;
            if (!ascii && (pk::Pack::isTextual(d) || d.bits <= 0 || d.bits > 32)) continue;
            CodingField cf; cf.name = pack.S(f.name); cf.byte = f.byte; cf.bit = f.bit; cf.bits = d.bits > 0 ? d.bits : f.bits; cf.msb = d.msb;
            cf.text = ascii;
            if (lowerAscii(cf.name).rfind("reserved", 0) == 0) continue;
            if (cf.name.rfind("Node_0x", 0) == 0) {                     // gateway installation list: name the unit
                int ad = (int)strtol(cf.name.c_str() + 7, nullptr, 16); std::string un;
                for (auto &mm : pack.mods) if (mm.addr == ad) { un = modName(mm); break; }
                char x[8]; snprintf(x, sizeof x, "%02X ", ad); cf.name = x + (un.empty() ? std::string("(unit not in the vehicle data)") : un);
            }
            for (auto &sc : d.sc) if (sc.text >= 0 && sc.hasLo && (!sc.hasHi || sc.hi == sc.lo)) cf.choices.push_back({(uint64_t)sc.lo, pack.S(sc.text)});
            c.fields.push_back(cf);
        }
        double key = -1; constAt(s, 1, key);
        for (int i = 0; i < (int)m.svc.size(); i++) { double k2 = -1; if (sidOf(m.svc[i]) == 0x2E && constAt(m.svc[i], 1, k2) && k2 == key) { c.write = i; break; } }
        return c.fields.size() >= 2;
    }
    // A fixed-length ASCII field as text: up to the first 00, trailing spaces dropped.
    static std::string textField(const std::vector<uint8_t> &d, size_t at, size_t len) {
        std::string t; for (size_t i = at; i < at + len && i < d.size(); i++) { if (!d[i]) break; t += (d[i] >= 0x20 && d[i] < 0x7F) ? (char)d[i] : '?'; }
        while (!t.empty() && t.back() == ' ') t.pop_back(); return t;
    }
    // Puts text into a fixed-length ASCII field, filled up the way the unit filled it (00 or spaces).
    static bool putText(std::vector<uint8_t> &d, size_t at, size_t len, const std::string &t) {
        if (t.size() > len || at + len > d.size()) return false;
        for (char ch : t) if ((unsigned char)ch < 0x20 || (unsigned char)ch > 0x7E) return false;
        uint8_t pad = 0x20; for (size_t i = at; i < at + len; i++) if (!d[i]) { pad = 0; break; }
        for (size_t i = 0; i < len; i++) d[at + i] = i < t.size() ? (uint8_t)t[i] : pad;
        return true;
    }
    bool readCoding(Bus &b, int mi, int entry, Coding &c) {
        if (mi < 0 || mi >= (int)pack.mods.size()) return false;
        if (mi != curMod) selectModule(mi);
        if (entry < 0 || entry >= (int)entries.size()) return false;
        const pk::Module &m = pack.mods[mi]; int proto = m.proto;
        if (!codingLayout(m, entries[entry], c)) { out("This function is not a coding that can be edited field by field."); return false; }
        if (!connectModule(b, m, proto)) { out("Module does not answer (ignition on? fitted?)."); return false; }
        std::vector<pk::Value> vals;
        if (!runService(b, m, c.read, proto, {}, vals, true)) { out("[NOT READ] the coding could not be read"); return false; }
        if (lastResp.size() <= c.dataAt) { out("[NOT READ] empty coding"); return false; }
        c.data.assign(lastResp.begin() + (long)c.dataAt, lastResp.end());
        for (auto &f : c.fields) {
            if (f.text) { f.str = textField(c.data, c.off + f.byte, f.bits / 8); continue; }
            uint64_t v = 0; size_t used; if (pk::Pack::getBits(c.data, c.off + f.byte, f.bit, f.bits, f.msb, v, used)) f.value = v;
        }
        return true;
    }
    // Writes the coding with the given fields changed (field index -> new value); everything else stays as read.
    bool writeCoding(Bus &b, int mi, int entry, const std::vector<std::pair<int, uint64_t>> &changes,
                     const std::vector<std::pair<int, std::string>> &texts = {}) {
        Coding c;
        if (!readCoding(b, mi, entry, c)) return false;
        const pk::Module &m = pack.mods[mi]; int proto = m.proto;
        out("=== Coding: " + entries[entry].name + " ===");
        if (c.write < 0) { out("[NOT WRITTEN] this unit's data has no write service for this coding"); return false; }
        std::vector<uint8_t> nd = c.data;
        for (auto &ch : texts) {
            if (ch.first < 0 || ch.first >= (int)c.fields.size() || !c.fields[ch.first].text) continue;
            CodingField &f = c.fields[ch.first];
            if (!putText(nd, c.off + f.byte, f.bits / 8, ch.second)) { out("[NOT WRITTEN] " + f.name + ": at most " + std::to_string(f.bits / 8) +
                                                                          " plain characters (letters, digits, signs)"); return false; }
            if (ch.second != f.str) out("  " + f.name + ": \"" + f.str + "\"  ->  \"" + ch.second + "\"");
        }
        for (auto &ch : changes) {
            if (ch.first < 0 || ch.first >= (int)c.fields.size() || c.fields[ch.first].text) continue;
            CodingField &f = c.fields[ch.first];
            if (f.bits < 64 && (ch.second >> f.bits)) { out("[NOT WRITTEN] value too large for " + f.name); return false; }
            pk::Pack::putBits(nd, c.off + f.byte, f.bit, f.bits, ch.second, f.msb);
            if (ch.second == f.value) continue;                         // already so in the unit
            auto label = [&](uint64_t v) { for (auto &x : f.choices) if (x.first == v) return x.second; return std::to_string(v); };
            out("  " + f.name + ": " + label(f.value) + "  ->  " + label(ch.second));
        }
        return writeCodingData(b, mi, c, nd);
    }
    // Writes nd as the whole coding read into c (same unit, same session) and reads it back.
    bool writeCodingData(Bus &b, int mi, const Coding &c, const std::vector<uint8_t> &nd) {
        const pk::Module &m = pack.mods[mi]; int proto = m.proto;
        if (nd == c.data) { out("Nothing changed - nothing written."); return true; }
        out("Coding before: " + hexStr(c.data));
        out("Coding after:  " + hexStr(nd));
        const pk::Service &ws = m.svc[c.write];
        std::vector<uint8_t> rq;
        for (auto &p : ws.rq) if (p.hasConst && p.byte < (int)c.dataAt) pk::Pack::putBits(rq, p.byte, p.bit, p.bits ? p.bits : 8, (uint64_t)p.cval, true);
        rq.resize(c.dataAt); rq.insert(rq.end(), nd.begin(), nd.end());
        std::vector<uint8_t> r;
        if (!exchange(b, m, ws, proto, rq, r, false)) return false;
        std::vector<pk::Value> vals;
        if (runService(b, m, c.read, proto, {}, vals, true) && lastResp.size() > c.dataAt &&
            std::vector<uint8_t>(lastResp.begin() + (long)c.dataAt, lastResp.end()) == nd) { out("[OK] coding written and read back"); return true; }
        out("[CHECK] written, but reading it back gives " + (lastResp.size() > c.dataAt ? hexStr(std::vector<uint8_t>(lastResp.begin() + (long)c.dataAt, lastResp.end())) : std::string("nothing")) +
            " - some units apply coding only after the ignition was off");
        return true;
    }

    // ---- Coding backup: every editable coding of every unit that answers, as read, to keep before changes.
    static std::string jq(const std::string &v) {
        std::string o = "\""; for (unsigned char ch : v) { if (ch == '"' || ch == '\\') { o += '\\'; o += (char)ch; }
            else if (ch < 0x20) { char x[8]; snprintf(x, sizeof x, "\\u%04x", ch); o += x; } else o += (char)ch; }
        return o + "\"";
    }
    static std::string fieldText(const CodingField &f, uint64_t v) {
        for (auto &x : f.choices) if (x.first == v) return x.second;
        return std::to_string((unsigned long long)v);
    }
    // JSON: {format, vin, pack, units:[{addr, module, codings:[{name, raw}]}]}. Units: those the last check found,
    // else every unit in the data. Returns the number of codings saved.
    int backupCoding(Bus &b, std::string &json) {
        std::vector<int> mods;
        if (!scan.empty()) { for (auto &r : scan) if (r.present && std::find(mods.begin(), mods.end(), r.mod) == mods.end()) mods.push_back(r.mod); }
        else for (int i = 0; i < (int)pack.mods.size(); i++) mods.push_back(i);
        int saved = 0, units = 0;
        json = "{\"format\":\"opis-coding-backup-1\",\"vin\":" + jq(vin) + ",\"pack\":" + jq(pack.platform) + ",\"units\":[";
        for (int mi : mods) {
            if (stop) { out("Stopped."); break; }
            const pk::Module &m = pack.mods[mi]; int proto = m.proto;
            selectModule(mi);
            std::vector<int> list;
            for (int i = 0; i < (int)entries.size(); i++) { Coding c; if (codingLayout(m, entries[i], c) && c.write >= 0) list.push_back(i); }
            if (list.empty()) continue;
            if (!connectModule(b, m, proto)) { out("  " + pack.S(m.name) + ": does not answer - skipped"); continue; }
            if (!m.vars.empty() && !modVar.count(mi) && proto == PROTO_UDS) { readVariant(b, mi); selectModule(mi); list.clear();
                for (int i = 0; i < (int)entries.size(); i++) { Coding c; if (codingLayout(m, entries[i], c) && c.write >= 0) list.push_back(i); } }
            std::string u; int n = 0; std::vector<std::string> names;
            for (int ei : list) {
                if (stop) break;
                if (std::find(names.begin(), names.end(), entries[ei].name) != names.end()) continue;   // restore finds codings by name
                names.push_back(entries[ei].name);
                Coding c; auto keep = onOut; onOut = [](const std::string &) {};
                bool ok = readCoding(b, mi, ei, c); onOut = keep;
                if (!ok) continue;
                u += std::string(n ? "," : "") + "{\"name\":" + jq(entries[ei].name) + ",\"raw\":" + jq(hexStr(c.data)) + "}"; n++;
            }
            out("  " + pack.S(m.name) + ": " + std::to_string(n) + " coding" + (n == 1 ? "" : "s"));
            if (!n) continue;
            json += std::string(units ? "," : "") + "{\"addr\":" + std::to_string(m.addr) + ",\"module\":" + jq(pack.S(m.name)) + ",\"codings\":[" + u + "]}";
            units++; saved += n;
        }
        json += "]}";
        out("Saved " + std::to_string(saved) + " codings of " + std::to_string(units) + " units.");
        return saved;
    }
    // Finds a unit of the backup in this vehicle's data: by name, else by address.
    int findModule(const std::string &name, int addr) const {
        for (int i = 0; i < (int)pack.mods.size(); i++) if (pack.S(pack.mods[i].name) == name) return i;
        if (addr >= 0) for (int i = 0; i < (int)pack.mods.size(); i++) if (pack.mods[i].addr == addr) return i;
        return -1;
    }
    // The editable coding of the open unit with this name (several functions can share a name).
    int codingEntry(int mi, const std::string &name) const {
        for (int i = 0; i < (int)entries.size(); i++) { Coding c;
            if (entries[i].name == name && codingLayout(pack.mods[mi], entries[i], c) && c.write >= 0) return i; }
        return -1;
    }
    // Compares one coding of a backup with the unit and, with write, puts the backup back. diff gets
    // "field: now -> in the backup" lines. Returns 0 same, 1 different (or written), -1 could not.
    int restoreCoding(Bus &b, int mi, const std::string &entryName, const std::vector<uint8_t> &want, bool write, std::vector<std::string> &diff) {
        if (mi < 0) { out("This unit is not in this vehicle's data."); return -1; }
        selectModule(mi);
        int ei = -1; ei = codingEntry(mi, entryName);
        if (ei < 0 && !pack.mods[mi].vars.empty() && !modVar.count(mi)) {
            int proto = 0; if (connectModule(b, pack.mods[mi], proto) && proto == PROTO_UDS) { readVariant(b, mi); selectModule(mi); }
            ei = codingEntry(mi, entryName);
        }
        if (ei < 0) { out("This unit's data has no \"" + entryName + "\"."); return -1; }
        return restoreCodingAt(b, mi, ei, want, write, diff, "Coding back from the backup: " + entryName, "The backup");
    }
    // The same for a coding entry of the open unit, from a whole coding the user typed in (or pasted).
    int restoreCodingAt(Bus &b, int mi, int ei, const std::vector<uint8_t> &want, bool write, std::vector<std::string> &diff,
                        const std::string &heading, const std::string &what = "The coding entered") {
        Coding c;
        if (!readCoding(b, mi, ei, c)) return -1;
        if (want.size() != c.data.size()) { out(what + " has " + std::to_string(want.size()) + " bytes, the unit " + std::to_string(c.data.size()) +
                                                " - another part or software: not written."); return -1; }
        for (auto &f : c.fields) { uint64_t v = 0; size_t used;
            if (f.text) { std::string w = textField(want, c.off + f.byte, f.bits / 8); if (w != f.str) diff.push_back(f.name + ": " + f.str + "  ->  " + w); continue; }
            if (pk::Pack::getBits(want, c.off + f.byte, f.bit, f.bits, f.msb, v, used) && v != f.value)
                diff.push_back(f.name + ": " + fieldText(f, f.value) + "  ->  " + fieldText(f, v)); }
        if (want == c.data) return 0;
        if (diff.empty()) diff.push_back("bytes outside the named settings differ");
        if (!write) return 1;
        out("=== " + heading + " ===");
        for (auto &d : diff) out("  " + d);
        return writeCodingData(b, mi, c, want) ? 1 : -1;
    }

    // What a routine status says: 1 still running, 2 finished, 3 failed / aborted, 4 idle (not running - after a
    // start that means it ended, or never started), 0 cannot tell.
    // The first value that says something decides (the routine's own status comes first in the response);
    // condition flags and step bits further down are not read as the status.
    static int textState(const std::string &raw) {
        std::string t = lowerAscii(raw);
        if (t.empty()) return 0;
        if (hasAny(t, {"not started", "nicht gestartet", "keine dia anfrage", "no request"})) return 0;
        if (hasAny(t, {"abort", "abgebroch", "abbruch", "fehlerhaft", "fehler gespeichert", "error", "failed", "fehlgeschlagen", "nicht erfolgreich",
                       "not successful", "unsuccessful", "n.i.o", "abgelehnt", "rejected", "denied", "canceled", "cancelled",
                       "nicht durchf", "not possible", "not feasible", "cannot be carried"})) return 3;
        if (hasAny(t, {"abgelaufen", "beendet", "finished", "completed", "complete", "abgeschlossen", "erfolgreich", "successful", "done",
                       "fertig", "i.o", "correctly", "expired", "ended", "terminated"})) return 2;
        if (hasAny(t, {"not active", "nicht aktiv", "inactive", "inaktiv", "not running", "l\xC3\xA4uft nicht", "laeuft nicht"})) return 4;
        if (hasAny(t, {"active", "aktiv", "running", "l\xC3\xA4uft", "laeuft", "in progress", "busy", "in arbeit", "gestartet", "started",
                       "akzeptiert", "accepted", "pending", "wartet", "waiting"})) return 1;
        return 0;
    }
    static int routineState(const std::vector<pk::Value> &vs) {
        for (auto &v : vs) {
            if (v.text.empty()) continue;
            if (hasAny(lowerAscii(v.text), {"bedingung", "condition", "zwischenschritt", "intermediate step"})) continue;
            int st = textState(v.text);
            if (st) return st;
        }
        return 0;
    }
    // Conditions a routine reports as not met (e.g. "selector lever in P: condition not met").
    static std::string unmetConditions(const std::vector<pk::Value> &vs) {
        std::string o;
        for (auto &v : vs) {
            std::string t = lowerAscii(v.text);
            if (hasAny(t, {"nicht erf\xC3\xBCllt", "nicht erfuellt", "not met", "not fulfilled", "not fullfilled", "not satisfied"}))
                o += "\n    - " + v.name;
        }
        return o;
    }

    int readbackOf(const pk::Module &m, int writeSvc) const {
        double key = -1; if (!constAt(m.svc[writeSvc], 1, key)) return -1;
        for (int i = 0; i < (int)m.svc.size(); i++) {
            double k2 = -1; int sid = sidOf(m.svc[i]);
            if ((sid == 0x22 || sid == 0x21) && constAt(m.svc[i], 1, k2) && k2 == key) return i;
        }
        return -1;
    }

    // True when the unit does not have the record a write function writes: it refuses even to read it as
    // "request out of range", in the default and the extended session. Unknown (no read twin) = false.
    bool recordMissing(Bus &b, const pk::Module &m, int writeSvc, int proto) {
        int rb = readbackOf(m, writeSvc); if (rb < 0) return false;
        std::vector<pk::Value> vals;
        if (runService(b, m, rb, proto, {}, vals, true) || b.lastNrc != 0x31) return false;
        if (proto == PROTO_KWP) return true;
        std::vector<uint8_t> r; b.xfer({0x10, 0x03}, r, 800);         // some records exist only in the extended session
        return !runService(b, m, rb, proto, {}, vals, true) && b.lastNrc == 0x31;
    }
    // A job step with alternatives (the same record in another unit version): use the one the fitted unit has,
    // so the values asked for match what will be written. Without a bus the job is returned as it is.
    pk::Job resolveJob(Bus *b, const pk::Job &j) {
        pk::Job r = j;
        if (!b) return r;
        for (auto &st : r.steps) {
            if (st.alts.empty() || stop) continue;
            const pk::Module &m = pack.mods[st.mod]; int proto = m.proto;
            if (!connectModule(*b, m, proto) || !recordMissing(*b, m, st.svc, proto)) continue;
            for (auto &a : st.alts) {
                if (a.mod != st.mod) continue;
                if (!recordMissing(*b, m, a.svc, proto)) {
                    log("[job] " + modName(m) + " does not have the record of the first variant; using the variant this unit version has.");
                    std::vector<pk::JobStep> keep = st.alts; st = a; st.alts = keep; break;
                }
            }
        }
        return r;
    }

    // Run one function end to end (the module must be connected). guided = part of a job: a routine is
    // followed until its status says it is over, without waiting for STOP.
    bool runEntry(Bus &b, const pk::Module &m, const Entry &e, int proto, const pk::Inputs &inputs, bool guided = false) {
        std::vector<pk::Value> vals;
        out("=== " + e.name + " ===");
        if (e.cat == 'W') {                                         // show the current value first
            int rb = readbackOf(m, e.main);
            if (rb >= 0) { out("Current value:"); if (runService(b, m, rb, proto, {}, vals, true)) printValues(vals); }
            if (rb >= 0 && b.lastNrc == 0x31 && recordMissing(b, m, e.main, proto)) {
                out("[NOT WRITTEN] this unit version does not have this record: it refuses even to read it (request out of range). "
                    "Nothing was written. Look for another variant of this function for this unit.");
                return false;
            }
        }
        if (!runService(b, m, e.main, proto, inputs, vals)) return false;
        printValues(vals);
        bool ok = true;
        if (e.cat == 'R' && e.result >= 0 && e.result != e.main) {   // follow the routine
            out(guided ? "Routine started - following the status..." : "Routine started. Status follows every second - press STOP to end the routine.");
            std::string last; uint32_t t0 = nowMs(), tp = t0, tchg = t0; int state = 0, sameState = 0;
            std::vector<pk::Value> lastVals; bool sawRunning = false;
            uint32_t limit = autoMode ? 5000u : guided ? 180000u : 600000u;
            bool natural = false;
            while (!stop && nowMs() - t0 < limit) {
                nap(1000);
                std::vector<pk::Value> rv;
                if (runService(b, m, e.result, proto, {}, rv, true)) {
                    lastVals = rv;
                    std::string t; for (auto &v : rv) {
                        std::string tl = lowerAscii(v.text);       // condition / step flags are summarised below, not listed every second
                        if (hasAny(tl, {"bedingung", "condition", "zwischenschritt", "intermediate step"})) continue;
                        if (v.text.empty() && v.unit.empty()) continue;            // structure header
                        t += v.name + " = " + v.text + (v.unit.empty() ? "" : " " + v.unit) + "; ";
                    }
                    if (t != last) { char ts[16]; snprintf(ts, sizeof ts, "[%3us] ", (unsigned)((nowMs() - t0) / 1000)); out(ts + t); last = t; tchg = nowMs(); }
                    int st = routineState(rv);
                    if (st == 1) sawRunning = true;
                    sameState = st == state ? sameState + 1 : 1; state = st;
                    if ((state == 2 || state == 3 || state == 4) && sameState >= 2) { natural = true; break; }
                    if (guided && state == 0 && (quick || nowMs() - tchg > 8000) && sameState >= 3) { natural = true; break; }
                }
                if (nowMs() - tp > 2000) { testerPresent(b, proto); tp = nowMs(); }
            }
            if (state == 3) {
                out("[FAILED] the control unit reports the routine did not complete: " + last); ok = false;
                std::string u = unmetConditions(lastVals);
                if (!u.empty()) out("  Conditions not met:" + u);
            }
            else if (natural && (state == 2 || (state == 4 && sawRunning))) out("[OK] routine finished");
            else if (natural && state == 4)
                out("[NOT CONFIRMED] the unit never reported the routine as running - it either ended at once or did not start "
                    "(conditions, position already reached). Check the result on the car: " + last);
            else if (natural) out("[DONE] status no longer changes: " + last);
            else if (!stop && !autoMode) { out("[TIMEOUT] the routine did not report an end"); ok = false; }
            if (!natural && e.stop >= 0) { out("Stopping routine..."); runService(b, m, e.stop, proto, {}, vals, true); }
        } else if (e.cat == 'A') {                                  // hold the actuator until STOP
            if (e.ret >= 0 || e.stop >= 0) {
                out("Actuator active - press STOP to hand control back to the module.");
                uint32_t tp = nowMs(), t0 = tp;
                while (!stop && !((autoMode || guided) && nowMs() - t0 > 3000)) { nap(200); if (nowMs() - tp > 2000) { testerPresent(b, proto); tp = nowMs(); } }
                int back = e.ret >= 0 ? e.ret : e.stop;
                if (runService(b, m, back, proto, {}, vals, true)) out("[OK] control returned to the module");
            }
        } else if (e.cat == 'W') {
            out("[OK] written. Value now:");
            int rb = readbackOf(m, e.main);
            if (rb >= 0 && runService(b, m, rb, proto, {}, vals, true)) printValues(vals);
        }
        return ok;
    }
    bool runFunction(Bus &b, int mi, int entry, const pk::Inputs &inputs) {
        if (mi < 0 || mi >= (int)pack.mods.size()) return false;
        if (mi != curMod) selectModule(mi);
        if (entry < 0 || entry >= (int)entries.size()) return false;
        const pk::Module &m = pack.mods[mi]; int proto = m.proto;
        if (!connectModule(b, m, proto)) { out("Module does not answer (ignition on? fitted?)."); return false; }
        return runEntry(b, m, entries[entry], proto, inputs);
    }
    // Live data: repeat one or several read functions until STOP. Numeric values also go to onLive (graph).
    void runLive(Bus &b, int mi, const std::vector<int> &sel, const pk::Inputs &inputs, int maxRounds = 0) {
        if (mi < 0 || mi >= (int)pack.mods.size() || sel.empty()) return;
        if (mi != curMod) selectModule(mi);
        const pk::Module &m = pack.mods[mi]; int proto = m.proto;
        if (!connectModule(b, m, proto)) { out("Module does not answer (ignition on? fitted?)."); return; }
        uint32_t tp = nowMs(); int n = 0;
        while (!stop && (!maxRounds || n < maxRounds)) {
            std::string t = "Live data   (update " + std::to_string(++n) + ", STOP to end)\r\n"; bool any = false;
            for (int ei : sel) {
                if (ei < 0 || ei >= (int)entries.size() || stop) continue;
                const Entry &e = entries[ei]; std::vector<pk::Value> vals;
                t += "\r\n" + e.name + "\r\n";
                if (runService(b, m, e.main, proto, sel.size() == 1 ? inputs : pk::Inputs(), vals, true)) {
                    any = true;
                    for (auto &v : vals) {
                        std::string ind((size_t)std::max(1, v.depth) * 2, ' ');
                        t += ind + v.name + (v.text.empty() && v.unit.empty() ? ":" : " = " + v.text + (v.unit.empty() ? "" : " " + v.unit)) + "\r\n";
                    }
                    if (onLive) onLive(e.name, vals);
                } else t += (b.lastNrc == 0x11 || b.lastNrc == 0x12 || b.lastNrc == 0x31) ? "  (not offered by this unit version)\r\n"
                                                                                         : "  (no answer)\r\n";
            }
            setOut(t);
            if (!any) nap(500);
            if (nowMs() - tp > 2000) { testerPresent(b, proto); tp = nowMs(); }
            nap(150);
        }
    }

    // ------------------------------------------------------------ guided jobs
    const pk::Job *findJob(const std::string &id) const { for (auto &j : pack.jobs) if (j.id == id) return &j; return nullptr; }
    std::string jobNote(const pk::Job &j) const {
        std::string mods, fn;
        for (auto &s : j.steps) { const pk::Module &m = pack.mods[s.mod]; mods += m.key + " " + modName(m) + " "; fn += pack.S(m.svc[s.svc].name) + " "; }
        std::string n = safetyNote('J', mods, j.title, fn);
        return j.warn.empty() ? n : j.warn + "\n\n" + n;
    }
    // Input values of one job step: fixed values and today's date are filled in, the values the user has
    // to choose are taken from 'asked' in order (missing ones become 0).
    static pk::Inputs stepInputs(const pk::JobStep &st, const pk::Inputs &asked) {
        time_t t = time(nullptr); struct tm tmv;
#ifdef _WIN32
        tmv = *localtime(&t);
#else
        localtime_r(&t, &tmv);
#endif
        pk::Inputs v; size_t a = 0;
        for (size_t k = 0; k < st.in.size(); k++) {
            int kind = k < st.kind.size() ? st.kind[k] : pk::IN_FIXED;
            if (kind == pk::IN_ASK) { v.add(a < asked.size() ? asked[a] : 0, a < asked.txt.size() ? asked.txt[a] : ""); a++; }
            else v.add(kind == pk::IN_YEAR ? tmv.tm_year + 1900 : kind == pk::IN_YEAR2 ? tmv.tm_year % 100 : kind == pk::IN_MONTH ? tmv.tm_mon + 1 :
                       kind == pk::IN_DAY ? tmv.tm_mday : kind == pk::IN_YMD ? ((tmv.tm_year % 100) << 16 | (tmv.tm_mon + 1) << 8 | tmv.tm_mday) : st.in[k]);
        }
        return v;
    }
    static int askCount(const pk::JobStep &st) { int n = 0; for (int k : st.kind) if (k == pk::IN_ASK) n++; return n; }
    // Runs every step of a job. asked[i] are the values the user chose for step i (see stepInputs).
    bool runJob(Bus &b, const pk::Job &j, const std::vector<pk::Inputs> &inputs) {
        out("=== JOB: " + j.title + " ===");
        int n = 0;
        for (auto &st : j.steps) {
            n++;
            if (stop) { out("[STOPPED] job stopped before step " + std::to_string(n)); return false; }
            const pk::Module &m = pack.mods[st.mod];
            std::vector<Entry> es = buildEntries(m, variantOf(st.mod)); const Entry *e = nullptr;
            for (auto &x : es) if (x.main == st.svc || x.result == st.svc) { e = &x; break; }
            // the job names one variant's copy of the service; the unit's own variant has its own copy of the same name
            if (!e && st.svc >= 0 && st.svc < (int)m.svc.size()) {
                const pk::Service &want = m.svc[st.svc];
                // only a copy with the same request (constants and the inputs the job fills in): never a guessed request
                auto same = [&](const pk::Service &o) {
                    if (o.name != want.name || o.cls != want.cls || o.rq.size() != want.rq.size()) return false;
                    for (size_t k = 0; k < o.rq.size(); k++) { const pk::Param &a1 = o.rq[k], &a2 = want.rq[k];
                        if (a1.byte != a2.byte || a1.bit != a2.bit || a1.hasConst != a2.hasConst || (a1.hasConst && a1.cval != a2.cval)) return false;
                        if (!a1.hasConst && a1.dop != a2.dop) return false; }
                    return true; };
                for (auto &x : es) if (x.main >= 0 && x.main < (int)m.svc.size() && same(m.svc[x.main])) { e = &x; break; }
            }
            out("Step " + std::to_string(n) + " of " + std::to_string(j.steps.size()) + ": " + (st.label.empty() ? (e ? e->name : "?") : st.label) + "   (" + modName(m) + ")");
            if (!e) {
                std::string fn = st.svc >= 0 && st.svc < (int)m.svc.size() ? pack.S(m.svc[st.svc].name) : std::string("this function");
                if (st.svc >= 0 && st.svc < (int)m.svc.size())
                    out("[NOT OFFERED] this version of " + modName(m) + " does not have \"" + fn + "\" - its own procedures are in the unit's Service list");
                else out("[JOB FAILED] function missing in this data pack");
                return false;
            }
            int proto = m.proto;
            if (!connectModule(b, m, proto)) { out("[JOB FAILED] " + modName(m) + " does not answer (ignition on? fitted?)"); return false; }
            pk::Inputs in = stepInputs(st, n - 1 < (int)inputs.size() ? inputs[n - 1] : pk::Inputs());
            if (!runEntry(b, m, *e, proto, in, true)) {
                bool said = false;                                      // the unit may have another variant of this step
                for (auto &a : st.alts) for (auto &x : es)
                    if (!said && x.main == a.svc && a.mod == st.mod && !recordMissing(b, m, a.svc, proto)) {
                        out("This unit version has another variant of this step: \"" + x.name + "\". Run the job again from a tool "
                            "that picks the variant first, or set it in the unit's coding.");
                        said = true;
                    }
                out("[JOB FAILED] step " + std::to_string(n) + " did not complete. Nothing further was done. Fix the cause shown above and run the job again.");
                return false;
            }
        }
        out("[JOB DONE] " + j.title + " completed" + (j.steps.size() > 1 ? " - all " + std::to_string(j.steps.size()) + " steps" : "") + ".");
        return true;
    }
};

} // namespace opis
