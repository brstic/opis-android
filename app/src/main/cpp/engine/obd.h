// Generic OBD-II (SAE J1979 / ISO 15031-5) over CAN, 11-bit: what every car since about 2001 (petrol) / 2004
// (diesel) offers for emissions, the same in every make. Nothing here comes from manufacturer data: the
// services, PIDs and formulas are the public standard.
//
//   mode 01  current data: monitor status (MIL, readiness), live values
//   mode 02  freeze frame of the fault that turned the MIL on
//   mode 03 / 07 / 0A  stored / pending / permanent fault codes
//   mode 04  clear the emission-related fault memory (also resets the readiness monitors)
//   mode 09  vehicle information: VIN, calibration ids (CALID), calibration verification numbers (CVN), ECU name
//
// The emission units answer on 7E8..7EF to requests on 7E0..7E7 (physical addressing); they are found by
// asking each for the PIDs it supports (01 00).
#pragma once
#include "bus.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace opis { namespace obd {

struct Pid { uint8_t id; const char *name, *unit; int bytes; double (*f)(const uint8_t *); };

inline double A(const uint8_t *d) { return d[0]; }
inline double AB(const uint8_t *d) { return d[0] * 256.0 + d[1]; }
// The standard live values (SAE J1979 annex B), the ones that are a single number.
inline const std::vector<Pid> &pids() {
    static const std::vector<Pid> t = {
        {0x04, "Calculated engine load", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x05, "Coolant temperature", "°C", 1, [](const uint8_t *d) { return A(d) - 40; }},
        {0x06, "Short term fuel trim bank 1", "%", 1, [](const uint8_t *d) { return (A(d) - 128) * 100 / 128; }},
        {0x07, "Long term fuel trim bank 1", "%", 1, [](const uint8_t *d) { return (A(d) - 128) * 100 / 128; }},
        {0x08, "Short term fuel trim bank 2", "%", 1, [](const uint8_t *d) { return (A(d) - 128) * 100 / 128; }},
        {0x09, "Long term fuel trim bank 2", "%", 1, [](const uint8_t *d) { return (A(d) - 128) * 100 / 128; }},
        {0x0A, "Fuel pressure", "kPa", 1, [](const uint8_t *d) { return A(d) * 3; }},
        {0x0B, "Intake manifold pressure", "kPa", 1, [](const uint8_t *d) { return A(d); }},
        {0x0C, "Engine speed", "rpm", 2, [](const uint8_t *d) { return AB(d) / 4; }},
        {0x0D, "Vehicle speed", "km/h", 1, [](const uint8_t *d) { return A(d); }},
        {0x0E, "Ignition timing advance", "°", 1, [](const uint8_t *d) { return A(d) / 2 - 64; }},
        {0x0F, "Intake air temperature", "°C", 1, [](const uint8_t *d) { return A(d) - 40; }},
        {0x10, "Air mass flow", "g/s", 2, [](const uint8_t *d) { return AB(d) / 100; }},
        {0x11, "Throttle position", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x1F, "Run time since engine start", "s", 2, [](const uint8_t *d) { return AB(d); }},
        {0x21, "Distance with MIL on", "km", 2, [](const uint8_t *d) { return AB(d); }},
        {0x22, "Fuel rail pressure (to manifold)", "kPa", 2, [](const uint8_t *d) { return AB(d) * 0.079; }},
        {0x23, "Fuel rail pressure", "kPa", 2, [](const uint8_t *d) { return AB(d) * 10; }},
        {0x2C, "Commanded EGR", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x2D, "EGR error", "%", 1, [](const uint8_t *d) { return (A(d) - 128) * 100 / 128; }},
        {0x2E, "Commanded evaporative purge", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x2F, "Fuel tank level", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x30, "Warm-ups since codes cleared", "", 1, [](const uint8_t *d) { return A(d); }},
        {0x31, "Distance since codes cleared", "km", 2, [](const uint8_t *d) { return AB(d); }},
        {0x33, "Barometric pressure", "kPa", 1, [](const uint8_t *d) { return A(d); }},
        {0x3C, "Catalyst temperature bank 1 sensor 1", "°C", 2, [](const uint8_t *d) { return AB(d) / 10 - 40; }},
        {0x3D, "Catalyst temperature bank 2 sensor 1", "°C", 2, [](const uint8_t *d) { return AB(d) / 10 - 40; }},
        {0x3E, "Catalyst temperature bank 1 sensor 2", "°C", 2, [](const uint8_t *d) { return AB(d) / 10 - 40; }},
        {0x42, "Control module voltage", "V", 2, [](const uint8_t *d) { return AB(d) / 1000; }},
        {0x43, "Absolute load", "%", 2, [](const uint8_t *d) { return AB(d) * 100 / 255; }},
        {0x44, "Commanded air-fuel ratio (lambda)", "", 2, [](const uint8_t *d) { return AB(d) * 2 / 65536; }},
        {0x45, "Relative throttle position", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x46, "Ambient air temperature", "°C", 1, [](const uint8_t *d) { return A(d) - 40; }},
        {0x47, "Absolute throttle position B", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x49, "Accelerator pedal position D", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x4A, "Accelerator pedal position E", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x4C, "Commanded throttle actuator", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x4D, "Time run with MIL on", "min", 2, [](const uint8_t *d) { return AB(d); }},
        {0x4E, "Time since codes cleared", "min", 2, [](const uint8_t *d) { return AB(d); }},
        {0x52, "Ethanol fuel", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x59, "Fuel rail absolute pressure", "kPa", 2, [](const uint8_t *d) { return AB(d) * 10; }},
        {0x5A, "Relative accelerator pedal position", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x5B, "Hybrid battery remaining life", "%", 1, [](const uint8_t *d) { return A(d) * 100 / 255; }},
        {0x5C, "Engine oil temperature", "°C", 1, [](const uint8_t *d) { return A(d) - 40; }},
        {0x5E, "Engine fuel rate", "l/h", 2, [](const uint8_t *d) { return AB(d) / 20; }},
        {0x61, "Driver's demand engine torque", "%", 1, [](const uint8_t *d) { return A(d) - 125; }},
        {0x62, "Actual engine torque", "%", 1, [](const uint8_t *d) { return A(d) - 125; }},
        {0x63, "Engine reference torque", "Nm", 2, [](const uint8_t *d) { return AB(d); }},
        {0xA6, "Odometer", "km", 4, [](const uint8_t *d) { return (d[0] * 16777216.0 + d[1] * 65536.0 + d[2] * 256.0 + d[3]) / 10; }},
    };
    return t;
}
inline const Pid *pidOf(uint8_t id) { for (auto &p : pids()) if (p.id == id) return &p; return nullptr; }

// "P0301" from the two code bytes.
inline std::string dtcText(uint8_t a, uint8_t b) {
    static const char sys[] = {'P', 'C', 'B', 'U'};
    char s[8]; snprintf(s, sizeof s, "%c%X%X%02X", sys[a >> 6], (a >> 4) & 3, a & 15, b); return s;
}

struct Monitor { std::string name; bool complete; };
struct Ecu {
    uint32_t tx = 0, rx = 0;
    std::vector<uint8_t> supported;            // mode 01 PIDs it has
    bool mil = false, diesel = false, statusRead = false; int dtcCount = 0;
    std::vector<Monitor> monitors;             // readiness of the monitors it supports
    std::vector<std::string> stored, pending, permanent;
    std::string vin, ecuName; std::vector<std::string> calId, cvn;
    std::string freezeDtc; std::vector<std::pair<std::string, std::string>> freeze;   // name -> "value unit"
};

inline bool has(const Ecu &e, uint8_t pid) { for (uint8_t p : e.supported) if (p == pid) return true; return false; }

inline std::string fmt(double v, const char *unit) {
    char s[48]; if (std::fabs(v - std::round(v)) < 1e-6 && std::fabs(v) < 1e9) snprintf(s, sizeof s, "%.0f", v);
    else snprintf(s, sizeof s, std::fabs(v) < 10 ? "%.2f" : "%.1f", v);
    return std::string(s) + (unit && *unit ? std::string(" ") + unit : std::string());
}

// The emission units that answer and the mode 01 PIDs each supports.
// Emission units answer on 7E0..7E7 (11-bit) or, on cars with 29-bit OBD, on 18DA10F1..18DA17F1 (ISO 15765-4).
// doip: on a DoIP link, the DoIP addresses of the units that may answer emission requests (engine, gearbox, drive motor)
inline std::vector<Ecu> find(Bus &b, const std::vector<uint32_t> &doip = {}) {
    std::vector<Ecu> out;
    auto probe = [&](uint32_t tx, uint32_t rx) {
        if (!b.target(tx, rx, LINK_CAN)) return false;
        Ecu e; e.tx = tx; e.rx = rx;
        for (int base = 0; base <= 0xE0; base += 0x20) {
            std::vector<uint8_t> r;
            if (!b.xfer({0x01, (uint8_t)base}, r, base == 0 ? 400 : 800) || r.size() < 6 || r[1] != base) break;
            uint32_t m = (uint32_t)r[2] << 24 | (uint32_t)r[3] << 16 | (uint32_t)r[4] << 8 | r[5];
            for (int i = 1; i <= 32; i++) if (m & (1u << (32 - i))) e.supported.push_back((uint8_t)(base + i));
            if (!(m & 1)) break;                                           // the next map is not there
        }
        if (!e.supported.empty()) out.push_back(e);
        return true;
    };
    if (b.reaches(Bus::DOIP_MARK | 0x1010)) { for (uint32_t a : doip) probe(a, a); return out; }
    for (uint32_t tx = 0x7E0; tx <= 0x7E7; tx++) if (!probe(tx, tx + 8)) break;
    if (out.empty())
        for (uint32_t a = 0x10; a <= 0x17; a++) if (!probe(0x18DA00F1 | a << 8, 0x18DAF100 | a)) break;
    return out;
}

inline void readCodes(Bus &b, uint8_t mode, std::vector<std::string> &into) {
    std::vector<uint8_t> r;
    if (!b.xfer({mode}, r, 1500) || r.size() < 2) return;
    size_t at = (r.size() - 1) % 2 ? 2 : 1;                     // on CAN the count byte comes first
    for (size_t i = at; i + 1 < r.size(); i += 2) if (r[i] || r[i + 1]) into.push_back(dtcText(r[i], r[i + 1]));
}

inline std::string text(const std::vector<uint8_t> &r, size_t from) {
    std::string s; for (size_t i = from; i < r.size(); i++) if (r[i] >= 0x20 && r[i] < 0x7F) s += (char)r[i];
    while (!s.empty() && s.back() == ' ') s.pop_back(); return s;
}

// Everything about one unit except live values: monitor status, fault codes, freeze frame, vehicle information.
inline void readAll(Bus &b, Ecu &e) {
    b.target(e.tx, e.rx, LINK_CAN);
    std::vector<uint8_t> r;
    if (has(e, 0x01) && b.xfer({0x01, 0x01}, r, 1000) && r.size() >= 6) {
        e.statusRead = true;
        uint8_t A_ = r[2], B = r[3], C = r[4], D = r[5];
        e.mil = A_ & 0x80; e.dtcCount = A_ & 0x7F; e.diesel = B & 0x08;
        static const char *cont[] = {"Misfire", "Fuel system", "Comprehensive components"};
        for (int i = 0; i < 3; i++) if (B & (1 << i)) e.monitors.push_back({cont[i], !(B & (1 << (i + 4)))});
        static const char *spark[] = {"Catalyst", "Heated catalyst", "Evaporative system", "Secondary air system", "A/C refrigerant",
                                      "Oxygen sensor", "Oxygen sensor heater", "EGR system"};
        static const char *ci[] = {"NMHC catalyst", "NOx / SCR aftertreatment", "", "Boost pressure", "", "Exhaust gas sensor",
                                   "Particulate filter", "EGR / VVT system"};
        for (int i = 0; i < 8; i++) if (C & (1 << i)) { const char *n = e.diesel ? ci[i] : spark[i]; if (*n) e.monitors.push_back({n, !(D & (1 << i))}); }
    }
    readCodes(b, 0x03, e.stored); readCodes(b, 0x07, e.pending); readCodes(b, 0x0A, e.permanent);
    // freeze frame 0
    if (has(e, 0x02) || e.mil) {
        if (b.xfer({0x02, 0x02, 0x00}, r, 1000) && r.size() >= 5 && (r[3] || r[4])) {
            e.freezeDtc = dtcText(r[3], r[4]);
            std::vector<uint8_t> fs;
            if (b.xfer({0x02, 0x00, 0x00}, r, 1000) && r.size() >= 7) {
                uint32_t m = (uint32_t)r[3] << 24 | (uint32_t)r[4] << 16 | (uint32_t)r[5] << 8 | r[6];
                for (int i = 1; i <= 32; i++) if (m & (1u << (32 - i))) fs.push_back((uint8_t)i);
            } else fs = {0x04, 0x05, 0x0C, 0x0D, 0x11};
            for (uint8_t p : fs) { const Pid *d = pidOf(p); if (!d) continue;
                if (b.xfer({0x02, p, 0x00}, r, 1000) && r.size() >= (size_t)(3 + d->bytes)) e.freeze.push_back({d->name, fmt(d->f(&r[3]), d->unit)}); }
        }
    }
    // vehicle information
    if (b.xfer({0x09, 0x02}, r, 1500) && r.size() > 3) e.vin = text(r, 3);
    if (b.xfer({0x09, 0x04}, r, 1500) && r.size() > 3) for (size_t i = 3; i + 16 <= r.size(); i += 16) {
        std::string c = text(std::vector<uint8_t>(r.begin() + (long)i, r.begin() + (long)i + 16), 0); if (!c.empty()) e.calId.push_back(c); }
    if (b.xfer({0x09, 0x06}, r, 1500) && r.size() > 3) for (size_t i = 3; i + 4 <= r.size(); i += 4) {
        char c[12]; snprintf(c, sizeof c, "%02X%02X%02X%02X", r[i], r[i + 1], r[i + 2], r[i + 3]); e.cvn.push_back(c); }
    if (b.xfer({0x09, 0x0A}, r, 1500) && r.size() > 3) e.ecuName = text(r, 3);
}

// One live value of one unit: "" when it does not answer.
inline bool live(Bus &b, const Ecu &e, uint8_t pid, double &v) {
    const Pid *d = pidOf(pid); if (!d) return false;
    b.target(e.tx, e.rx, LINK_CAN);
    std::vector<uint8_t> r;
    if (!b.xfer({0x01, pid}, r, 800) || r.size() < (size_t)(2 + d->bytes) || r[1] != pid) return false;
    v = d->f(&r[2]); return true;
}

// Mode 04 to every emission unit: clears the fault memory and resets the readiness monitors.
inline int clear(Bus &b, const std::vector<Ecu> &es) {
    int ok = 0; std::vector<uint8_t> r;
    for (auto &e : es) { b.target(e.tx, e.rx, LINK_CAN); if (b.xfer({0x04}, r, 3000)) ok++; }
    return ok;
}

}} // namespace opis::obd
