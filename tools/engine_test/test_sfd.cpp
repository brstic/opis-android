// Online authorization (SFD) end to end on a pack built from your own installation (it needs the "pvd" section):
//   c++ -std=c++17 -O1 -Iapp/src/main/cpp/engine -Iapp/src/main/cpp -Itools/elm-sim tools/engine_test/test_sfd.cpp -o /tmp/test_sfd
//   /tmp/test_sfd <pack.json> <report dir>   ->  "SFD TEST PASSED"
// The simulated units accept only the simulator's own test token; no real signature is involved.
#include "engine.h"
#include "sim.h"
#include <cstdio>
using namespace opis;
static int fails = 0;
#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)
static bool has(const std::string &a, const char *b) { return a.find(b) != std::string::npos; }
int main(int argc, char **argv) {
    Engine en; std::string err, out;
    en.quick = true; en.reportDir = argv[2];
    en.onOut = [&](const std::string &s) { out += s + "\n"; }; en.onLog = [&](const std::string &s) { out += s + "\n"; };
    CHECK(en.loadPack(argv[1], err)); CHECK(en.pack.pvd.ok);
    sim::SimBus bus; bus.car.fromPack(en.pack, "WVWZZZAUZKW000001", true);
    // a protected unit (the simulator protects 17 and 19) with an editable coding whose first setting is plain
    int ic = -1, cr = -1, writable = 0; Coding c;
    for (int want : {0x17, 0x19})
        for (int i = 0; i < (int)en.pack.mods.size() && ic < 0; i++) {
            const pk::Module &m = en.pack.mods[i];
            if (m.addr != want || m.link != 0 || !Engine::reachable(bus, m) || m.addr == bus.car.silent) continue;
            en.selectModule(i);
            for (int e = 0; e < (int)en.entries.size(); e++) {
                if (en.entries[e].cat != 'C' || en.codingEntry(i, en.entries[e].name) != e) continue;
                writable++;
                Coding t; if (!en.readCoding(bus, i, e, t) || t.fields.empty() || t.fields[0].text || t.fields[0].bits > 16) continue;
                ic = i; cr = e; c = t; break;
            }
        }
    // the pack's protected units have no coding that can be written at all: nothing to authorize here
    if (ic < 0 && writable == 0) { printf("SFD TEST N/A (no protected unit with a writable coding in this pack)\n"); return 0; }
    CHECK(ic >= 0);
    if (ic < 0) { printf("SFD TEST FAILED (no protected unit with a coding)\n"); return 1; }
    printf("testing with %s: %s\n", en.pack.S(en.pack.mods[ic].name).c_str(), en.entries[cr].name.c_str());
    en.selectModule(ic);
    // 1. protected, not unlocked: the write is refused with the way out
    auto st = en.pvdStatus(bus, ic); printf("status: %s\n", st.text.c_str());
    CHECK(st.read && st.mode == 3 && st.type == 0);
    out.clear(); uint64_t nv = c.fields[0].value ^ 1;
    CHECK(!en.writeCoding(bus, ic, cr, {{0, nv}})); CHECK(has(out, "Online authorization")); printf("--- refused:\n%s", out.c_str());
    // 2. challenge -> a wrong token -> the unit's verdict
    std::vector<uint8_t> ch; CHECK(en.pvdChallenge(bus, ic, 2, ch, err)); CHECK(ch.size() == 16);
    std::string res; CHECK(!en.pvdUnlock(bus, ic, {1, 2, 3, 4}, res)); printf("wrong token: %s\n", res.c_str()); CHECK(has(res, "Signature validation error"));
    // 3. a fresh challenge and the simulator's test token
    CHECK(en.pvdChallenge(bus, ic, 2, ch, err));
    std::vector<uint8_t> tok = {'S', 'I', 'M'}; for (uint8_t x : ch) tok.push_back(x ^ 0xA5);
    CHECK(en.pvdUnlock(bus, ic, tok, res)); printf("test token: %s\n", res.c_str()); CHECK(has(res, "Unlock successful"));
    st = en.pvdStatus(bus, ic); printf("status: %s\n", st.text.c_str()); CHECK(st.type == 1 && has(st.text, "90 min"));
    out.clear(); CHECK(en.writeCoding(bus, ic, cr, {{0, nv}})); CHECK(has(out, "written and read back"));
    // 4. lock again
    CHECK(en.pvdLock(bus, ic, res)); printf("lock: %s\n", res.c_str());
    st = en.pvdStatus(bus, ic); CHECK(st.type == 0);
    printf(fails ? "SFD TEST FAILED (%d)\n" : "SFD TEST PASSED\n", fails);
    return fails != 0;
}
