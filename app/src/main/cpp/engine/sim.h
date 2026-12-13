// Simulated VW Group car for trying OPIS without a car: demo mode in the app and the engine tests.
// Everything here is made up (part numbers, values, the security key constants); it matches the demo data pack
// built by tools/packs/make_demo_pack.py, so every screen of the app can be used against it.
//
// Control units (request / response CAN id, VW diagnostic address):
//   0x7E0/0x7E8 01 Engine       : P0301 00 active (+ environment and snapshot data); engine speed, coolant,
//                                 battery, intake air; radiator fan test (2F 1003); throttle adaptation (31 0215);
//                                 sends "response pending" once on the first fault read
//   0x713/0x77D 03 Brakes       : C1001 00 stored; wheel speeds; brake bleeding routine (31 0310, extended session);
//                                 tyre circumference adaptation 0x0620 (write: security access with login code 20103)
//   0x70E/0x778 09 Central elec.: coming-home time adaptation 0x0601 (write: extended session + security 27 03/04);
//                                 horn and hazard light tests (2F 0710 / 0711)
//   0x714/0x77E 17 Instruments  : VIN, mileage, fuel level (variant 002: two bytes), service distance, service
//                                 reset routine (31 0450), coding 0x0600 (write: extended session + security)
//   0x710/0x77A 19 Gateway      : VIN, U1123 00 stored, installation list
//   0x715/0x77F 15 Airbag       : B1001 00 active
//   0x712/0x77C 44 Power steer. : steering angle sensor basic setting (31 0412)
// and one unit of an older car on VW TP 2.0 (KWP 2000), reached through the frame-level Tp20Ecu:
//   address 0x46 Comfort system : one fault stored, long identification (multi-frame)
// The SecurityAccess keys use made-up test constants (demoKey below): they unlock nothing but this simulator.
#pragma once
#include "bus.h"
#include "doip.h"
#include "pack.h"
#include "seedkey.h"
#include "tp20.h"
#include <cstring>
#include <deque>
#include <map>

namespace sim {

inline uint32_t klineKey(uint32_t addr) { return 0x40000000u | (addr & 0xFF); }      // K-line units in the ecus map
inline uint32_t tp20Key(uint32_t addr) { return 0x20000000u | (addr & 0xFF); }       // TP 2.0 units in the ecus map

static const char *const DEMO_VIN = "WVWZZZAUZHW000001";       // made up: a Golf-type code, serial 000001

// Test-only key function of the simulator: key = ((seed ^ K) * A + B) mod 2^(8*nb)
static const uint32_t DEMO_K4 = 0x5AA5C33Cu, DEMO_A4 = 0x00010DCDu, DEMO_B4 = 0x0BADC0DEu;   // 4-byte seeds
static const uint32_t DEMO_K2 = 0x00003A5Cu, DEMO_A2 = 0x00000065u, DEMO_B2 = 0x00001D2Bu;   // 2-byte seeds
inline uint32_t demoKey(uint32_t seed, int nb) {
    uint64_t mask = nb >= 4 ? 0xFFFFFFFFull : ((1ull << (8 * nb)) - 1);
    return nb >= 4 ? (uint32_t)((((seed ^ DEMO_K4) & mask) * DEMO_A4 + DEMO_B4) & mask)
                   : (uint32_t)((((seed ^ DEMO_K2) & mask) * DEMO_A2 + DEMO_B2) & mask);
}
// Replaces the loaded key file by the simulator's test key under the algorithm name the demo pack uses.
inline void installDemoKeys() {
    sk::keys().clear();
    sk::Key k4; k4.fam = sk::FAM_KMUL; k4.nb = 4; k4.K = DEMO_K4; k4.A = DEMO_A4; k4.B = DEMO_B4; sk::keys()["DEMO_SA4"] = k4;
    sk::Key k2; k2.fam = sk::FAM_KMUL; k2.nb = 2; k2.K = DEMO_K2; k2.A = DEMO_A2; k2.B = DEMO_B2; sk::keys()["DEMO_SA2"] = k2;
    sk::loaded() = true;
}

struct Did { std::vector<uint8_t> v; bool writable = false, secured = false; };
struct Routine { int polls = 0, length = 3; bool extended = false, running = false; int runs = 0; uint8_t done = 0x02; };   // done: the status value 'completed'
struct Ecu {
    int proto = 1;                                 // 1 UDS, 2 KWP
    std::vector<std::vector<uint8_t>> faults;      // UDS: 3 code bytes + status; KWP: 2 code bytes + status
    uint8_t session = 1; bool cleared = false; int pending = 0;
    int saLevel = 0, saBytes = 0; bool unlocked = false; uint32_t seed = 0; int badKeys = 0; bool seedOut = false;
    uint32_t login = 0;                            // VW login code: key = seed + code (0 = demo key formula)
    uint32_t lcg = 0x1234567u;
    std::map<uint16_t, Did> dids;
    std::map<uint16_t, Routine> routines;
    std::map<uint16_t, uint8_t> io;                // IO control: identifier -> 0 ECU in control, else the test state
    std::string ident;                             // KWP identification text
    bool generic = false;                          // answers every identifier, routine and test (pack-driven car)
    std::map<uint16_t, bool> written;              // generic: identifiers written keep their value
    // protection of vehicle diagnostics (SFD), simulated: writes are refused until an unlock. The simulator accepts
    // only its own test token ("SIM" + challenge XOR A5), which it prints: no real signature is checked or made.
    int pvdMode = 0, pvdType = 0, pvdRole = 0; std::vector<uint8_t> pvdChal;
};

class Car {
public:
    std::map<uint32_t, Ecu> ecus;                  // keyed by request id
    std::map<uint32_t, uint32_t> resp;
    std::map<uint32_t, uint32_t> alias;            // DoIP address (D0000000 | address) -> the request id of the same unit
    std::deque<std::pair<uint32_t, std::vector<uint8_t>>> rx;
    uint32_t tick = 0;                             // advances with every request: makes live values move
    int silent = -1;                               // pack-driven car: the address of the unit kept silent (as if unplugged)
    int pvdRidUnlock = -1, pvdRidLock = -1, pvdRidData = -1, pvdDidStatus = -1, pvdDidMode = -1;
    bool pvdLog = false;                           // print the simulator's test token (elm-sim)

    static std::vector<uint8_t> str(const char *s) { return std::vector<uint8_t>(s, s + strlen(s)); }
    Ecu &add(uint32_t tx, uint32_t rxid, int proto, std::vector<std::vector<uint8_t>> faults, const char *part, const char *sys,
             const char *variant, const char *ver) {
        Ecu e; e.proto = proto; e.faults = std::move(faults);
        if (proto == 1) {
            e.dids[0xF187].v = str(part); e.dids[0xF189].v = str("0001"); e.dids[0xF191].v = str(part);
            e.dids[0xF197].v = str(sys); e.dids[0xF19E].v = str(variant); e.dids[0xF1A2].v = str(ver);
        }
        ecus[tx] = e; resp[tx] = rxid; return ecus[tx];
    }
    Car() {
        Ecu &eng = add(0x7E0, 0x7E8, 1, {{0x03, 0x01, 0x00, 0x09}}, "OPS906000A", "DEMO ENGINE", "EV_DEMOEngine", "001");
        eng.pending = 1;
        eng.dids[0xF40C].v = {0x0C, 0x80};         // engine speed: raw / 4 rpm (dynamic below)
        eng.dids[0xF405].v = {0x7B};               // coolant: raw - 40 degC
        eng.dids[0x1001].v = {0x8C};               // battery: raw * 0.1 V
        eng.dids[0x1002].v = {0x41};               // intake air: raw - 40 degC
        eng.routines[0x0215] = Routine();
        eng.io[0x1003] = 0;
        Ecu &abs = add(0x713, 0x77D, 1, {{0x50, 0x01, 0x00, 0x08}}, "OPS614000B", "DEMO ABS", "EV_DEMOBrake", "001");
        for (uint16_t d = 0x2001; d <= 0x2004; d++) abs.dids[d].v = {0x00, 0x00};
        abs.routines[0x0310] = Routine(); abs.routines[0x0310].extended = true; abs.routines[0x0310].length = 4;
        abs.dids[0x0620].v = {0x00, 0x7D}; abs.dids[0x0620].writable = true; abs.dids[0x0620].secured = true;    // tyre circumference offset
        abs.saLevel = 3; abs.saBytes = 4; abs.login = 20103;
        Ecu &bcm = add(0x70E, 0x778, 1, {}, "OPS937000C", "DEMO BCM", "EV_DEMOBCM", "001");
        bcm.dids[0x0601].v = {0x14}; bcm.dids[0x0601].writable = true; bcm.dids[0x0601].secured = true;   // 20 s
        bcm.io[0x0710] = 0; bcm.io[0x0711] = 0;
        bcm.saLevel = 3; bcm.saBytes = 4;
        Ecu &ic = add(0x714, 0x77E, 1, {}, "OPS920000D", "DEMO KOMBI", "EV_DEMODash", "002");
        ic.dids[0xF190].v = str(DEMO_VIN);
        ic.dids[0x0101].v = {0x01, 0xE2, 0x40};    // 123456 km
        ic.dids[0x0102].v = {0x01, 0x9A};          // variant 002: fuel level 0.1 l -> 41.0 l
        ic.dids[0x0103].v = {0x05, 0xDC};          // service due in 1500 km
        ic.dids[0x0600].v = {0x01, 0x0A, 0x00, 0x34, 0x10, 0x00}; ic.dids[0x0600].writable = true; ic.dids[0x0600].secured = true;
        ic.routines[0x0450] = Routine(); ic.routines[0x0450].extended = true; ic.routines[0x0450].length = 1;
        ic.saLevel = 3; ic.saBytes = 4;
        Ecu &gw = add(0x710, 0x77A, 1, {{0xD1, 0x23, 0x00, 0x08}}, "OPS907000E", "DEMO GATEWAY", "EV_DEMOGateway", "001");
        gw.dids[0xF190].v = str(DEMO_VIN);
        gw.dids[0x2A2A].v = {0x01, 0x03, 0x09, 0x15, 0x17, 0x19, 0x44};
        add(0x715, 0x77F, 1, {{0x90, 0x01, 0x00, 0x09}}, "OPS959000F", "DEMO AIRBAG", "EV_DEMOAirbag", "001");
        Ecu &eps = add(0x712, 0x77C, 1, {}, "OPS909000G", "DEMO EPS", "EV_DEMOSteering", "001");
        eps.routines[0x0412] = Routine(); eps.routines[0x0412].extended = true;
        Ecu &cc = add(tp20Key(0x46), 0x300, 2, {{0x01, 0x4E, 0x23}}, "", "", "", "");
        cc.ident = "OPS959433H  Comfort system  H05 0210";
    }
    void reply(uint32_t id, std::vector<uint8_t> p) { rx.push_back({id, std::move(p)}); }
    // An answer for an identifier the pack-driven car does not know: 32 bytes that change a little over time.
    void genericValue(std::vector<uint8_t> &v, uint16_t did, bool setting = false) {
        v.assign(32, 0);
        bool moves = !setting && (did < 0x0600 || did >= 0x1000);   // measured values move; coding and adaptations stay
        for (size_t i = 0; i < v.size(); i++) v[i] = (uint8_t)((did * 7 + i * 13 + (i < 2 && moves ? tick % 16 : 0)) & 0x3F);
    }
    // Replaces the demo car with one built from a data pack: every unit with CAN ids (UDS) or a TP 2.0 address
    // (KWP) answers everything with plausible bytes; some units have their first catalogued fault stored.
    // For trying the app with real vehicle data without a car - never for anything else.
    void fromPack(const pk::Pack &p, const std::string &vin, bool sfd = false) {
        ecus.clear(); resp.clear(); rx.clear();
        if (sfd && p.pvd.ok) {
            pvdRidUnlock = p.pvd.ridUnlock; pvdRidLock = p.pvd.ridLock; pvdRidData = p.pvd.ridData;
            pvdDidStatus = p.pvd.didStatus; pvdDidMode = p.pvd.didMode;
        }
        int k = 0;
        // one unit the gateway is coded for stays silent (as if unplugged): the last CAN unit with an address
        silent = -1;
        for (const pk::Module &m : p.mods) if (m.link == 0 && m.addr >= 0 && m.addr != 0x19 && m.addr != 0x17 && !m.ids.empty()) silent = m.addr;
        std::vector<int> fitted;
        for (const pk::Module &m : p.mods) {
            if (m.addr >= 0) fitted.push_back(m.addr);
            if (m.addr == silent) continue;
            if (m.link == 2 && m.addr >= 0) {
                Ecu e; e.proto = 2; e.generic = true; e.ident = "000000000   " + p.S(m.name).substr(0, 20) + " 0001";
                ecus[tp20Key((uint8_t)m.addr)] = e; resp[tp20Key((uint8_t)m.addr)] = 0x300; continue;
            }
            if (m.ids.empty() || m.ids[0].first == 0 || ecus.count((uint32_t)m.ids[0].first)) continue;
            uint32_t tx = (uint32_t)m.ids[0].first, rxid = (uint32_t)m.ids[0].second;
            std::vector<std::vector<uint8_t>> faults;
            if (k++ % 4 == 0) for (auto &d : m.dtc) if (d.bits == 24) { faults.push_back({(uint8_t)(d.code >> 16), (uint8_t)(d.code >> 8), (uint8_t)d.code, 0x09}); break; }
            std::string var, ver = "001";
            if (!m.vars.empty()) { var = m.vars[0]; size_t u = var.rfind('_'); if (u != std::string::npos && u + 1 < var.size()) { ver = var.substr(u + 1); var = var.substr(0, u); } }
            Ecu &e = add(tx, rxid, 1, faults, "000000000", p.S(m.name).substr(0, 20).c_str(), var.c_str(), ver.c_str());
            e.generic = true; e.dids[0xF190].v = str(vin.c_str());
            // what the unit lets write (coding, adaptations) is a setting: it keeps its value between reads
            for (auto &sv : m.svc) if (sv.rq.size() >= 2 && sv.rq[0].hasConst && sv.rq[0].cval == 0x2E && sv.rq[1].hasConst) e.written[(uint16_t)sv.rq[1].cval] = true;
            // routines whose status table does not use 2 for "completed": the sim ends them with that table's value
            for (auto &sv : m.svc) {
                if (sv.rq.empty() || !sv.rq[0].hasConst || sv.rq[0].cval != 0x31) continue;
                int sub = -1, rid = -1;
                for (auto &q : sv.rq) if (q.hasConst && q.bit == 0) { if (q.byte == 1) sub = (int)q.cval; else if (q.byte == 2) rid = (int)q.cval; }
                if (sub != 3 || rid < 0) continue;
                int dop = -1;
                for (auto &r : sv.rs) if (!r.hasConst && r.byte == 4 && r.bit == 0 && r.dop >= 0 && r.dop < (int)p.dops.size()) {
                    dop = r.dop;
                    if (p.dops[dop].t == 't') { int fd = -1; for (auto &f : p.dops[dop].f) if (!f.hasConst && f.byte == 0 && f.bit == 0) { fd = f.dop; break; } dop = fd; }
                    break;
                }
                if (dop < 0 || dop >= (int)p.dops.size()) continue;
                for (auto &sc : p.dops[dop].sc) {
                    if (sc.text < 0 || !sc.hasLo) continue;
                    std::string t = p.S(sc.text); for (auto &c : t) c = (char)tolower((unsigned char)c);
                    if (t.find("not") != std::string::npos || t.find("abort") != std::string::npos || t.find("error") != std::string::npos) continue;
                    if (t.find("complet") != std::string::npos || t.find("finish") != std::string::npos || t.find("success") != std::string::npos ||
                        t.find("ended") != std::string::npos || t == "ok" || t.find("correct") != std::string::npos) {
                        e.routines[(uint16_t)rid].done = (uint8_t)sc.lo; break;
                    }
                }
            }
        }
        // DoIP: a unit with a DoIP address answers there too, as the same unit
        for (const pk::Module &m : p.mods) {
            if (m.ids.empty() || !ecus.count(m.ids[0].first)) continue;
            for (auto &pp : m.ids) if (opis::Bus::isDoip(pp.first) && pp.first != m.ids[0].first) alias[pp.first] = m.ids[0].first;
        }
        // SFD (when asked for): the gateway and the instruments are protected
        if (pvdRidUnlock >= 0) for (const pk::Module &m : p.mods)
            if ((m.addr == 0x19 || m.addr == 0x17) && m.link == 0 && !m.ids.empty() && ecus.count((uint32_t)m.ids[0].first))
                ecus[(uint32_t)m.ids[0].first].pvdMode = 3;
        // the gateway's installation list: a bit for every unit of the car (Node_0xNN fields of the list's layout)
        for (const pk::Module &m : p.mods) {
            if (m.addr != 0x19 || m.ids.empty() || !ecus.count((uint32_t)m.ids[0].first)) continue;
            for (auto &sv : m.svc) {
                if (sv.cls != "C" || sv.rq.size() < 2 || sv.rs.size() < 3 || p.S(sv.name) != "Gateway Component List") continue;
                const pk::Param &dr = sv.rs.back();
                if (dr.dop < 0 || dr.dop >= (int)p.dops.size() || !sv.rq[1].hasConst) continue;
                std::vector<uint8_t> v;
                for (auto &f : p.dops[dr.dop].f) {
                    const std::string &n = p.S(f.name);
                    if (v.size() <= (size_t)f.byte) v.resize(f.byte + 1, 0);
                    if (n.rfind("Node_0x", 0) == 0 && std::count(fitted.begin(), fitted.end(), (int)strtol(n.c_str() + 7, nullptr, 16)))
                        v[f.byte] |= (uint8_t)(1 << f.bit);
                }
                Ecu &gw = ecus[(uint32_t)m.ids[0].first];
                uint16_t did = (uint16_t)sv.rq[1].cval;
                gw.dids[did].v = v; gw.written[did] = true;
                break;
            }
        }
    }
    bool hasKline(uint32_t addr) const { return ecus.count(klineKey(addr)) != 0; }

    void live(uint32_t tx, Ecu &e) {               // values that change while they are watched
        tick++;
        if (tx == 0x7E0) {
            uint32_t rpm4 = (uint32_t)(800 + (tick * 37) % 1400) * 4;
            e.dids[0xF40C].v = {(uint8_t)(rpm4 >> 8), (uint8_t)rpm4};
            e.dids[0xF405].v = {(uint8_t)(40 + 80 + (tick / 7) % 12)};
            e.dids[0x1001].v = {(uint8_t)(138 + tick % 5)};
        }
        if (tx == 0x713) for (uint16_t d = 0x2001; d <= 0x2004; d++) {
            uint16_t v = (uint16_t)(((tick * 13 + d) % 60) * 100 + (d & 3) * 7);
            e.dids[d].v = {(uint8_t)(v >> 8), (uint8_t)v};
        }
    }

    // the request id a DoIP address stands for (the unit itself when it is reached by DoIP only)
    uint32_t real(uint32_t tx) const { auto a = alias.find(tx); return a == alias.end() ? tx : a->second; }
    void handle(uint32_t tx, const uint8_t *q, size_t n) {
        tx = real(tx);
        auto it = ecus.find(tx); if (it == ecus.end() || n == 0) return;        // unit absent: silence
        Ecu &e = it->second; uint32_t rid = resp[tx];
        uint8_t sid = q[0]; uint8_t q1 = n > 1 ? q[1] : 0, q2 = n > 2 ? q[2] : 0, q3 = n > 3 ? q[3] : 0;
        auto nrc = [&](uint8_t c) { reply(rid, {0x7F, sid, c}); };
        if (e.pending > 0 && (sid == 0x19 || sid == 0x18)) { e.pending--; nrc(0x78); }
        if (sid == 0x10) {
            if (q1 != e.session) { e.unlocked = false; e.seedOut = false; }
            e.session = q1;
            if (e.proto == 1) reply(rid, {0x50, q1, 0x00, 0x32, 0x01, 0xF4}); else reply(rid, {0x50, q1});
            return;
        }
        if (sid == 0x27 && e.saLevel) {                                         // SecurityAccess
            if (e.proto == 1 && e.session != 3) return nrc(0x7F);
            if (q1 == e.saLevel) {
                if (e.badKeys >= 2) return nrc(0x37);
                std::vector<uint8_t> r = {0x67, q1};
                if (e.unlocked) e.seed = 0;
                else { e.lcg = e.lcg * 1103515245u + 12345u; e.seed = (e.lcg >> 8) | 1u; if (e.saBytes == 2) e.seed &= 0xFFFF; }
                for (int i = e.saBytes - 1; i >= 0; i--) r.push_back((uint8_t)(e.seed >> (8 * i)));
                e.seedOut = true; reply(rid, r); return;
            }
            if (q1 == e.saLevel + 1) {
                if (!e.seedOut) return nrc(0x24);
                if ((int)n != 2 + e.saBytes) return nrc(0x13);
                uint32_t key = 0; for (int i = 0; i < e.saBytes; i++) key = (key << 8) | q[2 + i];
                e.seedOut = false;
                uint32_t want = e.login ? (uint32_t)((e.seed + e.login) & (e.saBytes == 4 ? 0xFFFFFFFFu : 0xFFFFu)) : demoKey(e.seed, e.saBytes);
                if (key != want) { e.badKeys++; return nrc(e.badKeys >= 2 ? 0x36 : 0x35); }
                e.unlocked = true; e.badKeys = 0; reply(rid, {0x67, q1}); return;
            }
            return nrc(0x12);
        }
        if (tx == 0x7E0 && (sid <= 0x0A) && sid != 0x08 && sid != 0x05 && sid != 0x06 && sid != 0x00) {   // ---- generic OBD (SAE J1979)
            static const uint8_t pids[] = {0x01, 0x04, 0x05, 0x06, 0x07, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x1F, 0x20, 0x21,
                                           0x2F, 0x30, 0x31, 0x33, 0x40, 0x42, 0x46, 0x4D, 0x4E, 0x5C};
            bool mil = !e.cleared && !e.faults.empty();
            auto pidValue = [&](uint8_t pid, std::vector<uint8_t> &r) -> bool {
                if (pid % 0x20 == 0) {                                          // which PIDs: a 32-bit map of the next 32
                    uint32_t m = 0; for (uint8_t x : pids) if (x > pid && x <= pid + 0x20) m |= 1u << (32 - (x - pid));
                    if (!m && pid) return false;
                    r.insert(r.end(), {(uint8_t)(m >> 24), (uint8_t)(m >> 16), (uint8_t)(m >> 8), (uint8_t)m}); return true;
                }
                if (std::find(std::begin(pids), std::end(pids), pid) == std::end(pids)) return false;
                uint16_t rpm4 = (uint16_t)((780 + (tick % 9) * 5) * 4);
                switch (pid) {
                case 0x01: r.insert(r.end(), {(uint8_t)(mil ? 0x82 : 0x00), 0x07, 0x65, 0x21}); break;   // spark: misfire, fuel, comp.; cat, evap, O2, O2 heater (cat incomplete, EGR)
                case 0x04: r.push_back(52); break;          case 0x05: r.push_back(130); break;
                case 0x06: case 0x07: r.push_back((uint8_t)(126 + tick % 5)); break;
                case 0x0B: r.push_back(33); break;          case 0x0C: r.insert(r.end(), {(uint8_t)(rpm4 >> 8), (uint8_t)rpm4}); break;
                case 0x0D: r.push_back(0); break;           case 0x0E: r.push_back(140); break;
                case 0x0F: r.push_back(68); break;          case 0x10: r.insert(r.end(), {0x01, (uint8_t)(0x90 + tick % 8)}); break;
                case 0x11: r.push_back(38); break;          case 0x1F: r.insert(r.end(), {0x00, (uint8_t)(60 + tick % 50)}); break;
                case 0x21: r.insert(r.end(), {0x00, (uint8_t)(mil ? 12 : 0)}); break;
                case 0x2F: r.push_back(160); break;         case 0x30: r.push_back(mil ? 3 : 0); break;
                case 0x31: r.insert(r.end(), {0x01, 0x2C}); break;   case 0x33: r.push_back(99); break;
                case 0x42: r.insert(r.end(), {0x37, (uint8_t)(0x6E + tick % 4)}); break;   case 0x46: r.push_back(58); break;
                case 0x4D: r.insert(r.end(), {0x00, (uint8_t)(mil ? 25 : 0)}); break;   case 0x4E: r.insert(r.end(), {0x01, 0x10}); break;
                case 0x5C: r.push_back(132); break;
                default: return false;
                }
                return true;
            };
            if (sid == 0x01 && n >= 2) {
                std::vector<uint8_t> r = {0x41};
                for (size_t k = 1; k < n && k <= 6; k++) { r.push_back(q[k]); if (!pidValue(q[k], r)) r.pop_back(); }
                if (r.size() == 1) return nrc(0x12);
                reply(rid, r); return;
            }
            if (sid == 0x02 && n >= 3) {                                        // freeze frame 0
                if (!mil) return nrc(0x12);
                std::vector<uint8_t> r = {0x42, q1, q[2]};
                if (q1 == 0x02) { r.insert(r.end(), {0x03, 0x01}); reply(rid, r); return; }   // stored for P0301
                if (q1 == 0x00) { r.insert(r.end(), {0x7E, 0x18, 0x80, 0x00}); reply(rid, r); return; }  // 02 04 05 06 07 0C 0D 11
                if (q1 == 0x0C) { r.insert(r.end(), {0x0B, 0xB8}); reply(rid, r); return; }
                if (q1 == 0x05) { r.push_back(0x82); reply(rid, r); return; }
                if (q1 == 0x04) { r.push_back(97); reply(rid, r); return; }
                if (q1 == 0x06 || q1 == 0x07) { r.push_back(131); reply(rid, r); return; }
                if (q1 == 0x0D) { r.push_back(48); reply(rid, r); return; }
                if (q1 == 0x11) { r.push_back(60); reply(rid, r); return; }
                return nrc(0x12);
            }
            if (sid == 0x03) { std::vector<uint8_t> r = {0x43, (uint8_t)(mil ? 2 : 0)}; if (mil) r.insert(r.end(), {0x03, 0x01, 0x01, 0x71}); reply(rid, r); return; }
            if (sid == 0x07) { std::vector<uint8_t> r = {0x47, (uint8_t)(mil ? 1 : 0)}; if (mil) r.insert(r.end(), {0x04, 0x20}); reply(rid, r); return; }
            if (sid == 0x0A) { std::vector<uint8_t> r = {0x4A, (uint8_t)(mil ? 1 : 0)}; if (mil) r.insert(r.end(), {0x03, 0x01}); reply(rid, r); return; }
            if (sid == 0x04) { e.cleared = true; reply(rid, {0x44}); return; }
            if (sid == 0x09 && n >= 2) {
                auto txt = [&](uint8_t info, std::string t, size_t len) { std::vector<uint8_t> r = {0x49, info, 0x01}; t.resize(len, info == 0x0A ? 0 : ' ');
                    r.insert(r.end(), t.begin(), t.end()); reply(rid, r); };
                if (q1 == 0x00) { reply(rid, {0x49, 0x00, 0x55, 0x40, 0x00, 0x00}); return; }      // 02 04 06 08 0A
                if (q1 == 0x02) { std::string v; for (auto &x : ecus) { auto d = x.second.dids.find(0xF190); if (d != x.second.dids.end()) { v.assign(d->second.v.begin(), d->second.v.end()); break; } }
                    return txt(0x02, v, 17); }
                if (q1 == 0x04) return txt(0x04, "SIMCAL0001", 16);
                if (q1 == 0x06) { reply(rid, {0x49, 0x06, 0x01, 0x1A, 0x2B, 0x3C, 0x4D}); return; }
                if (q1 == 0x0A) return txt(0x0A, "ECM-EngineControl", 20);
                return nrc(0x12);
            }
        }
        if (e.proto == 1) {                                                     // ---- UDS
            if (sid == 0x19 && q1 == 0x02) {
                std::vector<uint8_t> r = {0x59, 0x02, 0xFF};
                if (!e.cleared) for (auto &f : e.faults) r.insert(r.end(), f.begin(), f.end());
                reply(rid, r); return;
            }
            if (sid == 0x19 && q1 == 0x06 && n >= 6) {                          // environment data of one fault
                for (auto &f : e.faults) if (!e.cleared && f[0] == q[2] && f[1] == q[3] && f[2] == q[4]) {
                    // priority 2, frequency 3, unlearning counter 40, 123456 km, 2024-06-15 14:30:05
                    reply(rid, {0x59, 0x06, q[2], q[3], q[4], f[3], 0x02, 0x03, 0x28, 0x01, 0xE2, 0x40, 0x18, 0x06, 0x0F, 0x0E, 0x1E, 0x05});
                    return;
                }
                return nrc(0x31);
            }
            if (sid == 0x19 && q1 == 0x04 && n >= 6) {                          // snapshot: engine speed and coolant
                for (auto &f : e.faults) if (!e.cleared && f[0] == q[2] && f[1] == q[3] && f[2] == q[4] && tx == 0x7E0) {
                    reply(rid, {0x59, 0x04, q[2], q[3], q[4], f[3], 0x01, 0x02, 0xF4, 0x0C, 0x0B, 0xB8, 0xF4, 0x05, 0x82});   // 750 rpm, 90 degC
                    return;
                }
                return nrc(0x31);
            }
            if (e.pvdMode > 0) {
                uint16_t id = n >= 3 ? (uint16_t)(q1 << 8 | q2) : 0, rtn = n >= 4 ? (uint16_t)(q2 << 8 | q3) : 0;
                if (sid == 0x22 && n == 3 && id == pvdDidMode) { reply(rid, {0x62, q1, q2, (uint8_t)e.pvdMode}); return; }
                if (sid == 0x22 && n == 3 && id == pvdDidStatus) {
                    reply(rid, {0x62, q1, q2, (uint8_t)e.pvdRole, (uint8_t)e.pvdType, 0x01, (uint8_t)(e.pvdType == 1 ? 90 : 0)}); return;
                }
                if (sid == 0x31 && q1 == 0x01 && n >= 4 && (rtn == pvdRidData || rtn == pvdRidUnlock || rtn == pvdRidLock)) {
                    if (e.session != 3) return nrc(0x7F);
                    std::vector<uint8_t> r = {0x71, 0x01, q2, q3, 0x24};
                    if (rtn == pvdRidData) {
                        e.pvdChal.clear();
                        for (int k = 0; k < 16; k++) { e.lcg = e.lcg * 1103515245u + 12345u + tick; e.pvdChal.push_back((uint8_t)(e.lcg >> 16)); }
                        r.insert(r.end(), e.pvdChal.begin(), e.pvdChal.end());
                        if (pvdLog) {
                            std::string t = "53494D"; char x[4];                  // "SIM"
                            for (uint8_t c : e.pvdChal) { snprintf(x, sizeof x, "%02X", c ^ 0xA5); t += x; }
                            fprintf(stderr, "[sim] SFD test token for this challenge: %s\n", t.c_str());
                        }
                    } else if (rtn == pvdRidUnlock) {
                        std::vector<uint8_t> tok(q + 4, q + n);
                        bool sim = tok.size() == 3 + e.pvdChal.size() && !e.pvdChal.empty() && tok[0] == 'S' && tok[1] == 'I' && tok[2] == 'M';
                        for (size_t k = 0; sim && k < e.pvdChal.size(); k++) if (tok[3 + k] != (e.pvdChal[k] ^ 0xA5)) sim = false;
                        uint8_t code = sim ? 0 : tok.size() > 3 && tok[0] == 'S' && tok[1] == 'I' && tok[2] == 'M' ? 2 : 1;
                        if (sim) { e.pvdType = 1; e.pvdRole = 3; e.pvdChal.clear(); }
                        r.push_back(code);
                    } else { e.pvdType = 0; e.pvdRole = 0; r.push_back(0); }
                    reply(rid, r); return;
                }
                if (sid == 0x2E && e.pvdType == 0) return nrc(0x33);
            }
            if (sid == 0x22 && n >= 3) {
                std::vector<uint8_t> r = {0x62};
                for (size_t k = 1; k + 1 < n; k += 2) {
                    uint16_t did = (uint16_t)(q[k] << 8 | q[k + 1]);
                    auto d = e.dids.find(did);
                    if (d == e.dids.end() && e.generic) { genericValue(e.dids[did].v, did, e.written.count(did) > 0); d = e.dids.find(did); }
                    if (d == e.dids.end()) return nrc(0x31);
                    live(tx, e);
                    if (e.generic && did < 0xF100 && !e.written.count(did)) genericValue(d->second.v, did);
                    r.push_back(q[k]); r.push_back(q[k + 1]); r.insert(r.end(), d->second.v.begin(), d->second.v.end());
                }
                reply(rid, r); return;
            }
            if (sid == 0x2E && n >= 3) {
                uint16_t did = (uint16_t)(q1 << 8 | q2);
                auto d = e.dids.find(did);
                if (e.generic) { e.dids[did].v.assign(q + 3, q + n); e.written[did] = true; reply(rid, {0x6E, q1, q2}); return; }
                if (d == e.dids.end()) return nrc(0x31);
                if (!d->second.writable) return nrc(0x31);
                if (e.session != 3) return nrc(0x7F);
                if (d->second.secured && !e.unlocked) return nrc(0x33);
                if (n - 3 != d->second.v.size()) return nrc(0x13);
                d->second.v.assign(q + 3, q + n); reply(rid, {0x6E, q1, q2}); return;
            }
            if (sid == 0x2F && n >= 4) {
                uint16_t id = (uint16_t)(q1 << 8 | q2);
                if (e.generic && !e.io.count(id)) e.io[id] = 0;
                auto io = e.io.find(id); if (io == e.io.end()) return nrc(0x31);
                if (e.session != 3) return nrc(0x7F);
                if (q3 == 0x00) { io->second = 0; reply(rid, {0x6F, q1, q2, 0x00}); return; }       // return control
                if (q3 == 0x03) { io->second = n > 4 ? q[4] : 1; reply(rid, {0x6F, q1, q2, 0x03, io->second}); return; }
                return nrc(0x31);
            }
            if (sid == 0x31 && n >= 4) {
                uint16_t id = (uint16_t)(q2 << 8 | q3);
                if (e.generic && !e.routines.count(id)) e.routines[id] = Routine();
                auto rt = e.routines.find(id); if (rt == e.routines.end()) return nrc(0x31);
                Routine &r = rt->second;
                if (r.extended && e.session != 3) return nrc(0x7F);
                if (q1 == 1) { r.running = true; r.polls = 0; r.runs++; reply(rid, {0x71, 0x01, q2, q3, 0x01}); return; }
                if (q1 == 2) { r.running = false; reply(rid, {0x71, 0x02, q2, q3, 0x03}); return; }
                if (q1 == 3) {
                    if (!r.running && !r.runs) { reply(rid, {0x71, 0x03, q2, q3, 0x00}); return; }        // not started
                    r.polls++;
                    uint8_t st = r.polls < r.length ? 0x01 : r.done;                                      // running, finished
                    if (st == r.done) r.running = false;
                    reply(rid, {0x71, 0x03, q2, q3, st}); return;
                }
                return nrc(0x12);
            }
            if (sid == 0x3E) { if (!(q1 & 0x80)) reply(rid, {0x7E, 0x00}); return; }
            if (sid == 0x14) { e.cleared = true; reply(rid, {0x54}); return; }
            return nrc(0x11);
        }
        // ---- KWP 2000
        if (sid == 0x19) return nrc(0x11);
        if (sid == 0x18) {
            std::vector<uint8_t> r = {0x58, (uint8_t)(e.cleared ? 0 : e.faults.size())};
            if (!e.cleared) for (auto &f : e.faults) r.insert(r.end(), f.begin(), f.end());
            reply(rid, r); return;
        }
        if (sid == 0x1A) { std::vector<uint8_t> r = {0x5A, q1}; r.insert(r.end(), e.ident.begin(), e.ident.end()); reply(rid, r); return; }
        if (sid == 0x21 && q1 == 0x01) { reply(rid, {0x61, 0x01, 0x01, 0xC8, 0x0A, 0x05, 0x0A, 0x8A}); return; }     // measuring block 1
        if (sid == 0x21 && e.generic) {                                                   // any block: rpm, temperature, voltage, %
            tick++; reply(rid, {0x61, q1, 0x01, 0xC8, (uint8_t)(0x0A + tick % 4), 0x05, 0x0A, 0x8A, 0x06, 0x64, (uint8_t)(0x8A + tick % 3), 0x21, 0x64, 0x32}); return;
        }
        if (sid == 0x3E) { reply(rid, {0x7E}); return; }
        if (sid == 0x14) { e.cleared = true; reply(rid, {0x54, 0xFF, 0x00}); return; }
        nrc(0x11);
    }
};

// ECU side of VW TP 2.0 at frame level: channel setup, parameters, numbered data frames with ACKs,
// keep-alive and disconnect. Payloads go to Car::handle under tp20Key(address).
class Tp20Ecu {
    Car &car; uint8_t addr = 0; bool open = false; uint32_t ecuRx = 0, testerRx = 0x300;
    uint8_t rxSeq = 0, txSeq = 0; std::vector<uint8_t> part; size_t partLen = 0; bool started = false;
public:
    std::deque<opis::CanFrame> out;
    explicit Tp20Ecu(Car &c) : car(c) {}
    void frameOut(uint32_t id, std::vector<uint8_t> d) { opis::CanFrame f; f.id = id; f.d = std::move(d); out.push_back(f); }
    void sendMessage(const std::vector<uint8_t> &m) {
        std::vector<uint8_t> body = {(uint8_t)(m.size() >> 8), (uint8_t)m.size()}; body.insert(body.end(), m.begin(), m.end());
        for (size_t p = 0; p < body.size();) {
            size_t n = std::min<size_t>(7, body.size() - p); bool last = p + n >= body.size();
            std::vector<uint8_t> f = {(uint8_t)((last ? 0x10 : 0x20) | txSeq)}; f.insert(f.end(), body.begin() + p, body.begin() + p + n);
            frameOut(testerRx, f); txSeq = (uint8_t)((txSeq + 1) & 0x0F); p += n;
        }
    }
    void handle(const opis::CanFrame &f) {
        if (f.id == 0x200 && f.d.size() >= 7 && f.d[1] == 0xC0) {                       // channel setup
            uint8_t a = f.d[0];
            if (!car.ecus.count(tp20Key(a))) return;
            addr = a; open = true; ecuRx = 0x740 + (a & 0x3F); rxSeq = txSeq = 0; part.clear(); partLen = 0; started = false;
            testerRx = (uint32_t)(f.d[4] | ((f.d[5] & 0x07) << 8));
            frameOut(0x200u + a, {0x00, 0xD0, (uint8_t)(ecuRx & 0xFF), (uint8_t)(ecuRx >> 8), (uint8_t)(testerRx & 0xFF), (uint8_t)(testerRx >> 8), 0x01});
            return;
        }
        if (!open || f.id != ecuRx || f.d.empty()) return;
        uint8_t op = f.d[0] >> 4;
        if (f.d[0] == 0xA0) { frameOut(testerRx, {0xA1, 0x0F, 0x8A, 0xFF, 0x4A, 0xFF}); return; }
        if (f.d[0] == 0xA3) { frameOut(testerRx, {0xA1, 0x0F, 0x8A, 0xFF, 0x4A, 0xFF}); return; }
        if (f.d[0] == 0xA8) { frameOut(testerRx, {0xA8}); open = false; return; }
        if (op == 0xB || op == 0x9) return;
        if (op > 3) return;
        rxSeq = (uint8_t)(((f.d[0] & 0x0F) + 1) & 0x0F);
        size_t i = 1;
        if (!started) { if (f.d.size() < 3) return; partLen = (size_t)((f.d[1] << 8) | f.d[2]); i = 3; started = true; }
        part.insert(part.end(), f.d.begin() + i, f.d.end());
        if (op == 0 || op == 1) frameOut(testerRx, {(uint8_t)(0xB0 | rxSeq)});
        if (op == 1 || op == 3) {
            if (part.size() > partLen) part.resize(partLen);
            std::vector<uint8_t> msg = part; part.clear(); partLen = 0; started = false;
            car.rx.clear(); car.handle(tp20Key(addr), msg.data(), msg.size());
            while (!car.rx.empty()) { sendMessage(car.rx.front().second); car.rx.pop_front(); }
        }
    }
};

// ECU side of ISO 15765-2 at frame level (for adapters that only move CAN frames): requests on a unit's
// request id are reassembled (with flow control), answers sent as single or first + consecutive frames.
class IsoTpEcu {
    Car &car;
    struct Rx { std::vector<uint8_t> buf; size_t len = 0; uint8_t sn = 1; };
    std::map<uint32_t, Rx> rx;
    struct Tx { uint32_t id = 0; std::vector<uint8_t> msg; size_t pos = 0; uint8_t sn = 1; };
    std::deque<Tx> waitingFc;
public:
    std::deque<opis::CanFrame> out;
    explicit IsoTpEcu(Car &c) : car(c) {}
    void frameOut(uint32_t id, std::vector<uint8_t> d) { d.resize(8, 0x55); opis::CanFrame f; f.id = id; f.d = std::move(d); out.push_back(f); }
    void respond(uint32_t req, const std::vector<uint8_t> &m) {
        uint32_t id = car.resp[req];
        if (m.size() <= 7) { std::vector<uint8_t> d = {(uint8_t)m.size()}; d.insert(d.end(), m.begin(), m.end()); frameOut(id, d); return; }
        std::vector<uint8_t> d = {(uint8_t)(0x10 | (m.size() >> 8)), (uint8_t)m.size()}; d.insert(d.end(), m.begin(), m.begin() + 6);
        frameOut(id, d); Tx t; t.id = id; t.msg = m; t.pos = 6; waitingFc.push_back(t);
    }
    void handle(const opis::CanFrame &f) {
        uint32_t id = f.id & 0x1FFFFFFF;
        if (f.d.empty()) return;
        uint8_t t = f.d[0] >> 4;
        if (t == 3) {
            for (auto it = waitingFc.begin(); it != waitingFc.end(); ++it) {
                Tx tx = *it; waitingFc.erase(it);
                while (tx.pos < tx.msg.size()) {
                    size_t n = std::min<size_t>(7, tx.msg.size() - tx.pos);
                    std::vector<uint8_t> d = {(uint8_t)(0x20 | tx.sn)}; d.insert(d.end(), tx.msg.begin() + tx.pos, tx.msg.begin() + tx.pos + n);
                    frameOut(tx.id, d); tx.pos += n; tx.sn = (uint8_t)((tx.sn + 1) & 0x0F);
                }
                break;
            }
            return;
        }
        if (!car.ecus.count(id)) return;
        std::vector<uint8_t> msg;
        if (t == 0) { size_t n = f.d[0] & 0x0F; if (!n || n + 1 > f.d.size()) return; msg.assign(f.d.begin() + 1, f.d.begin() + 1 + n); }
        else if (t == 1) { Rx &r = rx[id]; r.len = (size_t)((f.d[0] & 0x0F) << 8 | f.d[1]); r.buf.assign(f.d.begin() + 2, f.d.end()); r.sn = 1;
            frameOut(car.resp[id], {0x30, 0x00, 0x00}); return; }
        else if (t == 2) { Rx &r = rx[id]; r.buf.insert(r.buf.end(), f.d.begin() + 1, f.d.end());
            if (r.buf.size() < r.len) return;
            r.buf.resize(r.len); msg = r.buf; rx.erase(id); }
        else return;
        car.rx.clear(); car.handle(id, msg.data(), msg.size());
        while (!car.rx.empty()) { respond(id, car.rx.front().second); car.rx.pop_front(); }
    }
};

// The simulated car's DoIP entity (ISO 13400-2 over a byte stream): routing activation, diagnostic messages with
// the gateway's acknowledgement, the units' answers. Used by the engine tests and by elm-sim's DoIP port.
class DoipEntity {
public:
    Car &car; uint16_t address = 0x1010; std::vector<uint8_t> in, out; bool active = false;
    explicit DoipEntity(Car &c) : car(c) {}
    void put(const std::vector<uint8_t> &f) { out.insert(out.end(), f.begin(), f.end()); }
    void write(const uint8_t *b, size_t n) {
        in.insert(in.end(), b, b + n);
        uint16_t type; std::vector<uint8_t> p; bool broken;
        while (opis::doip::take(in, type, p, broken)) {
            if (type == opis::doip::RA_REQ && p.size() >= 7) {
                active = true;
                put(opis::doip::frame(opis::doip::RA_RESP, {p[0], p[1], (uint8_t)(address >> 8), (uint8_t)address, 0x10, 0, 0, 0, 0}));
            } else if (type == opis::doip::DIAG && p.size() > 4) {
                uint16_t sa = (uint16_t)(p[0] << 8 | p[1]), ta = (uint16_t)(p[2] << 8 | p[3]);
                uint32_t tx = car.real(opis::Bus::DOIP_MARK | ta);
                std::vector<uint8_t> hdr = {(uint8_t)(ta >> 8), (uint8_t)ta, (uint8_t)(sa >> 8), (uint8_t)sa};
                if (!active || !car.ecus.count(tx)) {           // no routing activation / no such unit: refused by the gateway
                    std::vector<uint8_t> nk = hdr; nk.push_back(active ? 0x03 : 0x02); put(opis::doip::frame(opis::doip::DIAG_NACK, nk)); continue;
                }
                std::vector<uint8_t> ak = hdr; ak.push_back(0x00); put(opis::doip::frame(opis::doip::DIAG_ACK, ak));
                car.rx.clear(); car.handle(tx, p.data() + 4, p.size() - 4);
                uint32_t rid = car.resp[tx];
                while (!car.rx.empty()) {
                    auto m = car.rx.front(); car.rx.pop_front();
                    if (m.first != rid) continue;
                    std::vector<uint8_t> d = hdr; d.insert(d.end(), m.second.begin(), m.second.end()); put(opis::doip::frame(opis::doip::DIAG, d));
                }
            } else if (type == opis::doip::ALIVE_RESP) {
            } else put(opis::doip::frame(opis::doip::NACK, {0x01}));   // unknown payload type
        }
    }
    int read(uint8_t *b, int max) { int n = (int)std::min(out.size(), (size_t)max); std::copy(out.begin(), out.begin() + n, b); out.erase(out.begin(), out.begin() + n); return n; }
};

// The simulated car as a transport.
class SimBus : public opis::Bus, public opis::RawCan {
public:
    Car car; Tp20Ecu tpEcu{car}; opis::Tp20 tp{*this};
    SimBus() { fast = true; }
    bool open() override { return true; }
    void close() override { tp.close(); }
    bool rawOpen() override { return true; }
    void rawClose() override {}
    bool sendFrame(const opis::CanFrame &f) override { tpEcu.handle(f); return true; }
    bool recvFrame(opis::CanFrame &f, unsigned) override { if (tpEcu.out.empty()) return false; f = tpEcu.out.front(); tpEcu.out.pop_front(); return true; }
    bool target(uint32_t tx, uint32_t rx, int k = opis::LINK_CAN) override {
        car.rx.clear(); opis::Bus::target(tx, rx, k);
        if (k == opis::LINK_TP20) tp.open((uint8_t)tx); else tp.close();
        return true;
    }
    bool sendRaw(const std::vector<uint8_t> &p) override {
        if (kind == opis::LINK_TP20) return tp.sendMessage(p);
        car.handle(kind == opis::LINK_KLINE ? klineKey(txId) : txId, p.data(), p.size()); return true; }
    bool recvRaw(std::vector<uint8_t> &out, unsigned tmo) override {
        if (kind == opis::LINK_TP20) return tp.recvMessage(out, tmo > 50 ? 50 : tmo);
        while (!car.rx.empty()) {
            auto m = car.rx.front(); car.rx.pop_front();
            if (m.first == rxId) { out = m.second; return true; }
        }
        return false;
    }
};

} // namespace sim
