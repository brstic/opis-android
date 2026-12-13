// VW KWP 2000 measuring blocks ("measured value groups") of the older VW Group units (TP 2.0 and K-line):
//   request  21 <group>            response  61 <group> { <formula> <a> <b> } x up to 4
// Each value is a formula number and two bytes; the formulas are the long-standing VW convention every
// VW diagnostic tool decodes the same way. Unknown formulas are shown raw, never guessed.
#pragma once
#include "pack.h"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace opis {

struct VwVal { bool ok = true; double v = NAN; std::string text, unit; };

inline VwVal vwFormula(int f, int a, int b) {
    VwVal r; auto num = [&](double v, const char *u) { r.v = v; r.unit = u; };
    switch (f) {
    case 0x01: num(a * b / 5.0, "/min"); break;
    case 0x02: num(a * 0.002 * b, "%"); break;
    case 0x03: num(0.002 * a * b, "°"); break;
    case 0x04: num(std::abs(b - 127) * 0.01 * a, b < 127 ? "° ATDC" : "° BTDC"); break;
    case 0x05: num(a * (b - 100) * 0.1, "°C"); break;
    case 0x06: num(0.001 * a * b, "V"); break;
    case 0x07: num(0.01 * a * b, "km/h"); break;
    case 0x08: num(0.1 * a * b, ""); break;
    case 0x09: num((b - 127) * 0.02 * a, "°"); break;
    case 0x0A: r.text = b ? "warm" : "cold"; break;
    case 0x0B: num(0.0001 * a * (b - 128) + 1, ""); break;
    case 0x0C: num(0.001 * a * b, "Ω"); break;
    case 0x0D: num((b - 127) * 0.001 * a, "mm"); break;
    case 0x0E: num(0.005 * a * b, "bar"); break;
    case 0x0F: num(0.01 * a * b, "ms"); break;
    case 0x10: { char t[24]; snprintf(t, sizeof t, "%d%d%d%d%d%d%d%d", (b >> 7) & 1, (b >> 6) & 1, (b >> 5) & 1, (b >> 4) & 1, (b >> 3) & 1, (b >> 2) & 1, (b >> 1) & 1, b & 1);
                 r.text = t; break; }
    case 0x11: { char t[4] = {(char)a, (char)b, 0}; r.text = t; break; }
    case 0x12: num(0.04 * a * b, "mbar"); break;
    case 0x13: num(a * b * 0.01, "l"); break;
    case 0x14: num(a * (b - 128) / 128.0, "%"); break;
    case 0x15: num(0.001 * a * b, "V"); break;
    case 0x16: num(0.001 * a * b, "ms"); break;
    case 0x17: num(b / 256.0 * a, "%"); break;
    case 0x18: num(0.001 * a * b, "A"); break;
    case 0x19: num(b * 1.421 + a / 182.0, "g/s"); break;
    case 0x1A: num(b - a, "°C"); break;
    case 0x1B: num(std::abs(b - 128) * 0.01 * a, b < 128 ? "° ATDC" : "° BTDC"); break;
    case 0x1C: num(b - a, ""); break;
    case 0x1E: num(b / 12.0 * a, "° KW"); break;
    case 0x1F: num(b / 2560.0 * a, "°C"); break;
    case 0x21: num(a ? 100.0 * b / a : 0, "%"); break;
    case 0x22: num((b - 128) * 0.01 * a, "kW"); break;
    case 0x23: num(0.01 * a * b, "l/h"); break;
    case 0x24: num(a * 2560.0 + b * 10.0, "km"); break;
    case 0x25: { char t[16]; snprintf(t, sizeof t, "%02X %02X", a, b); r.text = t; break; }
    case 0x26: num((b - 128) * 0.001 * a, "° KW"); break;
    case 0x27: num(b / 256.0 * a, "mg/h"); break;
    case 0x28: num(b * 0.1 + 25.5 * a - 400, "A"); break;
    case 0x29: num(b + a * 255.0, "Ah"); break;
    case 0x2A: num(b * 0.1 + 25.5 * a - 400, "kW"); break;
    case 0x2B: num(b * 0.1 + 25.5 * a, "V"); break;
    case 0x2C: { char t[16]; snprintf(t, sizeof t, "%02d:%02d", a, b); r.text = t; break; }
    case 0x2F: num((b - 128) * a, "ms"); break;
    case 0x31: num(b / 4.0 * a * 0.1, "mg/h"); break;
    case 0x32: num(a ? (b - 128) / (0.01 * a) : 0, "mbar"); break;
    case 0x33: num((b - 128) / 255.0 * a, "mg/h"); break;
    case 0x34: num(b * 0.02 * a - a, "Nm"); break;
    case 0x35: num((b - 128) * 1.4222 + 0.006 * a, "g/s"); break;
    case 0x36: num(a * 256.0 + b, ""); break;
    case 0x37: num(a * b / 200.0, "s"); break;
    case 0x38: num(a * 256.0 + b, "WSC"); break;
    case 0x39: num(a * 256.0 + b + 65536, "WSC"); break;
    case 0x3B: num((a * 256.0 + b) / 32768.0, "%"); break;
    case 0x3C: num((a * 256.0 + b) * 0.01, "s"); break;
    case 0x3F: { char t[4] = {(char)a, (char)b, 0}; r.text = t; break; }
    case 0x40: num(a + b, "Ω"); break;
    case 0x41: num(0.01 * a * (b - 127), "mm"); break;
    case 0x42: num(a * b / 511.12, "V"); break;
    case 0x5E: num(a * 0.5 * (b - 128), "Nm"); break;
    default: { char t[24]; snprintf(t, sizeof t, "%d / %d", a, b); r.text = t; r.ok = false; break; }
    }
    if (r.text.empty()) r.text = pk::Pack::fmtNum(std::round(r.v * 1000.0) / 1000.0);
    return r;
}

// Decodes a measuring block answer (61 <group> ...) into values "Field 1".."Field 4".
inline bool vwDecodeBlock(const std::vector<uint8_t> &r, std::vector<pk::Value> &out) {
    out.clear();
    if (r.size() < 2 || r[0] != 0x61) return false;
    for (size_t p = 2, k = 1; p + 3 <= r.size() && k <= 4; p += 3, k++) {
        VwVal v = vwFormula(r[p], r[p + 1], r[p + 2]);
        pk::Value x; x.name = "Field " + std::to_string(k); x.text = v.text; x.unit = v.unit; x.num = v.v; x.raw = r[p + 1] * 256.0 + r[p + 2]; x.depth = 1;
        out.push_back(x);
    }
    return true;
}

} // namespace opis
