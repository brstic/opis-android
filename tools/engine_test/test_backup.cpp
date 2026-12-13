// Coding backup end to end on a pack built from your own installation:
//   c++ -std=c++17 -O1 -Iapp/src/main/cpp/engine -Iapp/src/main/cpp tools/engine_test/test_backup.cpp -o /tmp/test_backup
//   /tmp/test_backup <pack.json> <report dir>   ->  "BACKUP TEST PASSED"
#include "engine.h"
#include "sim.h"
#include <cstdio>
using namespace opis;
static int fails = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)
static bool has(const std::string &a, const char *b) { return a.find(b) != std::string::npos; }
static std::vector<uint8_t> unhex(const std::string &t) { std::vector<uint8_t> r; int hi = -1;
    for (char c : t) { int v = isxdigit((unsigned char)c) ? (c <= '9' ? c - '0' : (c | 32) - 'a' + 10) : -1; if (v < 0) continue;
        if (hi < 0) hi = v; else { r.push_back((uint8_t)(hi << 4 | v)); hi = -1; } } return r; }
int main(int, char **argv) {
    Engine en; std::string err, out;
    en.quick = true; en.reportDir = argv[2];
    en.onOut = [&](const std::string &s) { out += s + "\n"; }; en.onLog = [&](const std::string &s) { out += s + "\n"; };
    CHECK(en.loadPack(argv[1], err));
    sim::SimBus bus; bus.car.fromPack(en.pack, "WVWZZZAUZKW000001");
    en.actScanAll(bus);
    std::string j; int n = en.backupCoding(bus, j);
    printf("backup: %d codings, %zu bytes\n%s", n, j.size(), out.substr(out.rfind("Saved")).c_str());
    CHECK(n >= 1); CHECK(has(j, "\"format\":\"opis-coding-backup-1\""));
    // one coding of the backup with a plain (not text) first setting: the backup's raw value for it
    int ic = -1, cr = -1; std::string name, cname; std::vector<uint8_t> want;
    for (int i = 0; i < (int)en.pack.mods.size() && ic < 0; i++) {
        const pk::Module &m = en.pack.mods[i];
        if (m.link != 0 || m.ids.empty() || m.addr < 0) continue;
        size_t u = j.find("\"module\":" + Engine::jq(en.pack.S(m.name)) + ",\"codings\":["); if (u == std::string::npos) continue;
        size_t end = j.find("]}", u);
        en.selectModule(i);
        for (size_t r = j.find("{\"name\":", u); r != std::string::npos && r < end; r = j.find("{\"name\":", r + 1)) {
            size_t a = r + 9, b = j.find('"', a); std::string nm = j.substr(a, b - a);
            int e = en.codingEntry(i, nm); if (e < 0) continue;
            Coding c; if (!en.readCoding(bus, i, e, c) || c.fields.empty() || c.fields[0].text || c.fields[0].bits > 16) continue;
            size_t x = j.find("\"raw\":\"", b) + 7;
            ic = i; cr = e; name = en.pack.S(m.name); cname = nm; want = unhex(j.substr(x, j.find('"', x) - x)); break;
        }
    }
    CHECK(ic >= 0);
    if (ic < 0) { printf("BACKUP TEST FAILED (no coding to test with)\n"); return 1; }
    printf("testing with %s: %s\n", name.c_str(), cname.c_str());
    std::vector<std::string> diff;
    CHECK(en.restoreCoding(bus, en.findModule(name, en.pack.mods[ic].addr), cname, want, false, diff) == 0);
    // change one setting, the comparison shows it, putting the backup back undoes it
    en.selectModule(ic);
    Coding c; CHECK(en.readCoding(bus, ic, cr, c));
    CHECK(en.writeCoding(bus, ic, cr, {{0, c.fields[0].value ^ 1}}));
    diff.clear(); CHECK(en.restoreCoding(bus, ic, cname, want, false, diff) == 1);
    for (auto &d : diff) printf("changed: %s\n", d.c_str());
    CHECK(diff.size() == 1);
    diff.clear(); out.clear(); CHECK(en.restoreCoding(bus, ic, cname, want, true, diff) == 1); CHECK(has(out, "written and read back"));
    diff.clear(); CHECK(en.restoreCoding(bus, ic, cname, want, false, diff) == 0);
    // a backup of another part (other length) is not written
    std::vector<uint8_t> shorter(want.begin(), want.end() - 1);
    diff.clear(); CHECK(en.restoreCoding(bus, ic, cname, shorter, true, diff) == -1);
    // a text setting (the battery's serial number in the gateway): written as text, read back the same
    // (a gateway reached only over Ethernet / DoIP is not on this CAN bus: skipped)
    int gw = -1; for (int i = 0; i < (int)en.pack.mods.size(); i++)
        if (en.pack.mods[i].addr == 0x19 && en.pack.mods[i].link == 0 && Engine::reachable(bus, en.pack.mods[i])) { gw = i; break; }
    int ba = -1; if (gw >= 0) { en.selectModule(gw); ba = en.codingEntry(gw, "Battery Adaption"); }
    if (ba >= 0) {
        Coding b1; CHECK(en.readCoding(bus, gw, ba, b1));
        int tf = -1; for (int i = 0; i < (int)b1.fields.size(); i++) if (b1.fields[i].text && b1.fields[i].name.find("serial") != std::string::npos) tf = i;
        CHECK(tf >= 0);
        out.clear(); CHECK(en.writeCoding(bus, gw, ba, {}, {{tf, "TEST4711"}})); CHECK(has(out, "written and read back"));
        Coding b2; CHECK(en.readCoding(bus, gw, ba, b2)); CHECK(tf >= 0 && b2.fields[tf].str == "TEST4711");
        CHECK(!en.writeCoding(bus, gw, ba, {}, {{tf, "MUCH TOO LONG FOR IT"}}));
        printf("battery serial: \"%s\"\n", tf >= 0 ? b2.fields[tf].str.c_str() : "");
        // the whole coding typed in: compared first (nothing written), then written; a wrong length is refused
        std::vector<uint8_t> want = b2.data; want[b2.off] ^= 0x01;
        std::vector<std::string> d1; CHECK(en.restoreCodingAt(bus, gw, ba, want, false, d1, "whole") == 1); CHECK(!d1.empty());
        Coding b3; CHECK(en.readCoding(bus, gw, ba, b3)); CHECK(b3.data == b2.data);
        std::vector<std::string> d2; CHECK(en.restoreCodingAt(bus, gw, ba, want, true, d2, "whole") == 1);
        Coding b4; CHECK(en.readCoding(bus, gw, ba, b4)); CHECK(b4.data == want);
        std::vector<std::string> d3; CHECK(en.restoreCodingAt(bus, gw, ba, want, false, d3, "whole") == 0);
        std::vector<uint8_t> shortc(want.begin(), want.end() - 1); std::vector<std::string> d4;
        CHECK(en.restoreCodingAt(bus, gw, ba, shortc, true, d4, "whole") == -1);
        printf("whole coding: %s\n", d1.empty() ? "" : d1[0].c_str());
    } else printf("(no Battery Adaption in this pack)\n");
    printf(fails ? "BACKUP TEST FAILED (%d)\n" : "BACKUP TEST PASSED\n", fails);
    return fails != 0;
}
