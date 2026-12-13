// End-to-end tests of the OPIS engine against the simulated VW car (engine/sim.h) and the demo data pack
// (app/src/main/assets/demo/DEMO.json, made up, see tools/packs/make_demo_pack.py). No adapter, no car:
//   tools/engine_test/run.sh   ->  "ALL ENGINE TESTS PASSED"
#include "engine.h"
#include "sim.h"
#include "trace.h"
#include "obd.h"
#include "elm_emu.h"
#include "../../app/src/main/cpp/elm_bus.h"
#include <fstream>
#include <sstream>
#include <unistd.h>
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
using namespace opis;

static std::string slurp(const std::string &p) { std::ifstream f(p); std::stringstream ss; ss << f.rdbuf(); return ss.str(); }
static bool has(const std::string &hay, const std::string &n) { return hay.find(n) != std::string::npos; }
static int modOf(Engine &en, const std::string &key) { return en.findModule(key); }
static int entryOf(Engine &en, int mi, const std::string &name) {
    en.selectModule(mi);
    for (int i = 0; i < (int)en.entries.size(); i++) if (en.entries[i].name == name) return i;
    return -1;
}
static int countEntries(Engine &en, int mi, const std::string &name) {
    en.selectModule(mi); int n = 0;
    for (auto &e : en.entries) if (e.name == name) n++;
    return n;
}
static std::string section(const char *name, int f0) { char b[80]; snprintf(b, sizeof b, "%-40s %s", name, fails == f0 ? "ok" : "FAILED"); return b; }

int main(int argc, char **argv) {
    std::string here = argc > 0 ? std::string(argv[0]) : ".";
    std::string packPath = argc > 1 ? argv[1] : "app/src/main/assets/demo/DEMO.json";
    std::string tmp = argc > 2 ? argv[2] : "/tmp";
    Engine en; std::string err, out;
    en.quick = true; en.reportDir = tmp;
    en.onOut = [&](const std::string &s) { out += s + "\n"; };
    en.onLog = [&](const std::string &s) { out += s + "\n"; };
    CHECK(en.loadPack(packPath, err)); if (!err.empty()) printf("%s\n", err.c_str());
    printf("pack %s: %zu units, %zu functions\n", en.pack.platform.c_str(), en.pack.mods.size(), en.functionCount());
    sim::installDemoKeys();

    // ---- 1. scan: every unit, VIN, fault texts, environment and snapshot data, both reports
    int f0 = fails;
    sim::SimBus bus; TraceWriter tw; std::string tracePath = tmp + "/opis_test_trace.otrace"; remove(tracePath.c_str());
    CHECK(tw.open(tracePath)); tw.attach(bus);
    en.actScanAll(bus);
    int present = 0, faults = 0; const ScanRow *eng = nullptr, *cc = nullptr;
    for (auto &r : en.scan) { if (r.present) { present++; faults += (int)r.faults.size(); }
        if (r.req == 0x7E0) eng = &r; if (r.req == 0x46) cc = &r; }
    CHECK(present == 8 && faults == 5);
    CHECK(en.vin == sim::DEMO_VIN);
    CHECK(eng && eng->proto == PROTO_UDS && eng->faults.size() == 1);
    if (eng && !eng->faults.empty()) {
        const FaultRow &f = eng->faults[0];
        CHECK(dtcName(f.d) == "P0301 00" && f.text == "Cylinder 1: misfire detected");
        CHECK(has(f.env, "Frequency counter 3") && has(f.env, "Mileage 123456 km") && has(f.env, "2024-06-15 14:30:05"));
        CHECK(has(f.env, "snapshot: ") && has(f.env, "Engine speed 750 rpm") && has(f.env, "Coolant temperature 90 °C"));
        CHECK(has(eng->ident, "OPS906000A"));
    }
    CHECK(cc && cc->proto == PROTO_KWP && cc->faults.size() == 1 && has(cc->ident, "Comfort system"));        // VW TP 2.0
    if (cc && !cc->faults.empty()) { CHECK(dtcName(cc->faults[0].d) == "00334"); CHECK(cc->faults[0].text == "Interior monitoring sensor: no signal"); }
    CHECK(!en.lastTxt.empty() && !en.lastHtml.empty());
    std::string html = slurp(en.lastHtml), txt = slurp(en.lastTxt);
    CHECK(has(html, "P0301") && has(html, sim::DEMO_VIN) && has(html, "Mileage 123456 km"));
    CHECK(has(txt, "Modules answering: 8   Faults: 5"));
    // the emission part (SAE J1979) is in both reports
    CHECK(has(txt, "Emissions (OBD-II) 7E8") && has(txt, "Readiness: 5 of 7 monitors complete") && has(txt, "stored P0171"));
    CHECK(has(html, "Emissions (OBD-II)") && has(html, "readiness monitors complete") && has(html, "P0420"));
    tw.close(); bus.tap = nullptr;
    printf("%s\n", section("scan, faults, environment, reports", f0).c_str());

    // ---- 2. ECU variant: the instruments report 002; only that variant's fuel level is offered and decoded
    f0 = fails;
    int ic = modOf(en, "DEMO_Dash");
    CHECK(ic >= 0 && en.variantOf(ic) == 1);
    CHECK(countEntries(en, ic, "Fuel level") == 1);
    int fuel = entryOf(en, ic, "Fuel level");
    out.clear(); CHECK(en.runFunction(bus, ic, fuel, {})); CHECK(has(out, "Fuel level = 41 l"));
    {   Engine e2; e2.quick = true; e2.loadPack(packPath, err);        // variant not known yet: one definition listed
        CHECK(countEntries(e2, e2.findModule("DEMO_Dash"), "Fuel level") == 1); }
    printf("%s\n", section("ECU variant (F19E / F1A2)", f0).c_str());

    // ---- 3. live data: several values, repeatedly, numbers for the graph
    f0 = fails;
    int em = modOf(en, "DEMO_Engine");
    std::vector<int> sel = {entryOf(en, em, "Engine speed"), entryOf(en, em, "Coolant temperature"), entryOf(en, em, "Battery voltage")};
    CHECK(sel[0] >= 0 && sel[1] >= 0 && sel[2] >= 0);
    int liveCalls = 0; double lastRpm = -1; bool moved = false;
    en.onLive = [&](const std::string &fn, const std::vector<pk::Value> &vs) {
        liveCalls++;
        if (fn == "Engine speed" && !vs.empty()) { if (lastRpm >= 0 && vs[0].num != lastRpm) moved = true; lastRpm = vs[0].num; }
    };
    en.runLive(bus, em, sel, {}, 4);
    CHECK(liveCalls == 12 && moved && lastRpm >= 800 && lastRpm < 2300);
    en.onLive = nullptr;
    printf("%s\n", section("live data", f0).c_str());

    // ---- 3b. VW KWP measuring block over TP 2.0, decoded with the VW formulas
    f0 = fails;
    {   int cm = modOf(en, "DEMO_Comfort"); int mb = entryOf(en, cm, "Measuring block 001");
        out.clear(); CHECK(mb >= 0 && en.runFunction(bus, cm, mb, {}));
        CHECK(has(out, "Field 1 = 400 /min") && has(out, "Field 2 = 38 °C"));
        out.clear(); CHECK(!en.runFunction(bus, cm, entryOf(en, cm, "Measuring block 002"), {})); }
    printf("%s\n", section("VW measuring blocks (TP 2.0)", f0).c_str());

    // ---- 4. routines: followed until the unit reports the end
    f0 = fails;
    out.clear(); CHECK(en.runFunction(bus, ic, entryOf(en, ic, "Reset service interval"), {}));
    CHECK(has(out, "[OK] routine finished"));
    int eps = modOf(en, "DEMO_Steering");
    out.clear(); CHECK(en.runFunction(bus, eps, entryOf(en, eps, "Steering angle sensor basic setting"), {}));
    CHECK(has(out, "Routine status = Running") && has(out, "[OK] routine finished"));
    printf("%s\n", section("routines / basic settings", f0).c_str());

    // ---- 5. actuator test: switched on, held, control handed back
    f0 = fails;
    int bcm = modOf(en, "DEMO_BCM");
    int horn = entryOf(en, bcm, "Horn");
    CHECK(horn >= 0 && en.entries[horn].cat == 'A' && en.entries[horn].ret >= 0);
    en.autoMode = true;
    out.clear(); CHECK(en.runFunction(bus, bcm, horn, {1}));
    CHECK(has(out, "State = On") && has(out, "[OK] control returned to the module"));
    CHECK(bus.car.ecus[0x70E].io[0x0710] == 0);
    printf("%s\n", section("actuator test", f0).c_str());

    // ---- 6. adaptation write: extended session + security access with the key file, read back
    f0 = fails;
    int ch = -1; en.selectModule(bcm);
    for (int i = 0; i < (int)en.entries.size(); i++) if (en.entries[i].name == "Coming home duration" && en.entries[i].cat == 'W') ch = i;
    CHECK(ch >= 0);
    out.clear(); CHECK(en.runFunction(bus, bcm, ch, {30}));
    CHECK(has(out, "Current value:") && has(out, "Coming home duration = 20 s") && has(out, "[UNLOCKED]") && has(out, "Coming home duration = 30 s"));
    CHECK(bus.car.ecus[0x70E].dids[0x0601].v == std::vector<uint8_t>({30}));
    // a wrong key is never retried: with other key constants the unit stays locked and nothing is written
    sk::keys()["DEMO_SA4"].K ^= 1;
    bus.car.ecus[0x70E].session = 1;
    out.clear(); CHECK(!en.runFunction(bus, bcm, ch, {45}));
    CHECK(has(out, "key rejected") && bus.car.ecus[0x70E].dids[0x0601].v == std::vector<uint8_t>({30}) && bus.car.ecus[0x70E].badKeys == 1);
    sim::installDemoKeys(); bus.car.ecus[0x70E].badKeys = 0;
    // coding as hex bytes
    int cw = -1; en.selectModule(ic);
    for (int i = 0; i < (int)en.entries.size(); i++) if (en.entries[i].name == "Coding" && en.entries[i].cat == 'W') cw = i;
    pk::Inputs in; in.add(0, "01 0A 00 35 10 00");
    out.clear(); CHECK(cw >= 0 && en.runFunction(bus, ic, cw, in));
    CHECK(bus.car.ecus[0x714].dids[0x0600].v == std::vector<uint8_t>({0x01, 0x0A, 0x00, 0x35, 0x10, 0x00}));
    // long coding field by field: read, show the meanings, change two fields and the country, write, read back
    {   int cr = -1; en.selectModule(ic);
        for (int i = 0; i < (int)en.entries.size(); i++) if (en.entries[i].name == "Coding" && en.entries[i].cat == 'C') cr = i;
        Coding c; CHECK(cr >= 0 && en.readCoding(bus, ic, cr, c));
        auto fi = [&](const char *n) { for (size_t i = 0; i < c.fields.size(); i++) if (c.fields[i].name == n) return (int)i; return -1; };
        int belt = fi("Seat belt warning"), dist = fi("Distance unit"), ctry = fi("Country"), lap = fi("Lap timer");
        CHECK(c.fields.size() == 6 && belt >= 0 && dist >= 0 && ctry >= 0 && lap >= 0 && fi("reserved 1") < 0);
        if (belt >= 0 && lap >= 0 && ctry >= 0) {
            CHECK(c.fields[belt].value == 0 && c.fields[belt].choices.size() == 4 && c.fields[lap].value == 1 && c.fields[ctry].value == 0x35);
            out.clear(); CHECK(en.writeCoding(bus, ic, cr, {{belt, 2}, {dist, 1}, {ctry, 0x34}}));
            CHECK(has(out, "Seat belt warning: off  ->  driver and passenger") && has(out, "Distance unit: km  ->  miles") && has(out, "[OK] coding written and read back"));
            CHECK(bus.car.ecus[0x714].dids[0x0600].v == std::vector<uint8_t>({0x09, 0x0B, 0x00, 0x34, 0x10, 0x00}));
            out.clear(); CHECK(!en.writeCoding(bus, ic, cr, {{belt, 9}}) && has(out, "value too large"));
        }
    }
    // VW login (LoginCode layer). The pack lists this unit's login code, so the write goes through with
    // nothing entered; a code the user enters overrides it and a wrong one is still rejected; and with no
    // code known or entered the unit says it needs one.
    {   int ab = modOf(en, "DEMO_Brake"); int tw = -1; en.selectModule(ab);
        for (int i = 0; i < (int)en.entries.size(); i++) if (en.entries[i].name == "Tyre circumference adaptation" && en.entries[i].cat == 'W') tw = i;
        out.clear(); CHECK(tw >= 0 && en.runFunction(bus, ab, tw, {130}));                    // known code, nothing entered
        CHECK(has(out, "[UNLOCKED]") && has(out, "Tyre circumference adaptation = 130 mm"));
        en.login[ab] = 20103; bus.car.ecus[0x713].session = 1;                               // the same code entered by hand
        out.clear(); CHECK(en.runFunction(bus, ab, tw, {140}) && has(out, "Tyre circumference adaptation = 140 mm"));
        en.login[ab] = 11111; bus.car.ecus[0x713].session = 1;                               // a wrong override wins over the known code
        out.clear(); CHECK(!en.runFunction(bus, ab, tw, {150}) && has(out, "login code rejected"));
        en.login.erase(ab);
        auto saved = en.pack.mods[ab].logins; en.pack.mods[ab].logins.clear();               // no code known and none entered
        bus.car.ecus[0x713].session = 1;
        out.clear(); CHECK(!en.runFunction(bus, ab, tw, {160}) && (has(out, "enter its login code") || has(out, "login code")));
        en.pack.mods[ab].logins = saved; }
    // learn an additive login from a recorded session: code = key - seed, derived from the 27 03/27 04 bytes
    {   std::string tp = tmp + "/learn_login.otrace";
        std::ofstream(tp) << "# OPIS trace v1\n@ 713 77D 0\nT 10 03\nR 50 03\nT 27 03\nR 67 03 00 00 10 00\nT 27 04 00 00 5E 87\nR 67 04\n";
        auto learned = en.learnLoginsFromTrace(tp);
        CHECK(learned.size() == 1);
        if (learned.size() == 1) CHECK(learned[0].code == 20103 && learned[0].level == 3 && learned[0].seedBytes == 4
                                       && learned[0].mod == modOf(en, "DEMO_Brake"));
        remove(tp.c_str()); }
    printf("%s\n", section("adaptation and coding writes, login", f0).c_str());

    // ---- 7. clear all faults, scan again
    f0 = fails;
    en.actClearAll(bus); en.actScanAll(bus);
    int left = 0; for (auto &r : en.scan) left += (int)r.faults.size();
    CHECK(left == 0);
    printf("%s\n", section("clear all faults", f0).c_str());

    // ---- 8. replay the recorded session: same result without the car, VIN redacted in the report
    f0 = fails;
    {   ReplayBus rb; CHECK(rb.load(tracePath)); CHECK(rb.open());
        Engine e2; e2.quick = true; e2.reportDir = tmp; e2.redactVin = true; CHECK(e2.loadPack(packPath, err));
        e2.actScanAll(rb);
        int p2 = 0, f2 = 0; for (auto &r : e2.scan) if (r.present) { p2++; f2 += (int)r.faults.size(); }
        CHECK(p2 == 8 && f2 == 5 && e2.vin == sim::DEMO_VIN);
        std::string h2 = slurp(e2.lastHtml);
        CHECK(!has(h2, sim::DEMO_VIN) && has(h2, "WVWZZZAUZHW******"));
        remove(e2.lastHtml.c_str()); remove(e2.lastTxt.c_str());
    }
    remove(tracePath.c_str()); remove(en.lastHtml.c_str()); remove(en.lastTxt.c_str());
    printf("%s\n", section("record, then replay", f0).c_str());

    // ---- 9. vehicle detection: VIN model code -> pack; part numbers when there is no VIN
    f0 = fails;
    {   std::vector<PackInfo> packs; PackInfo a; a.id = "VW36X"; a.title = "Golf 5 / 6"; a.vin = {"1K", "5K"}; a.pn = {"1K0"}; packs.push_back(a);
        PackInfo d; CHECK(readPackHead(packPath, d)); CHECK(d.id == "DEMO" && !d.vin.empty()); packs.push_back(d);
        std::string how; int k = en.detectVehicle(bus, packs, how);
        CHECK(k == 1 && has(how, "model type AU"));
        CHECK(en.identifyByPartNumbers(bus, packs) == "DEMO");
    }
    printf("%s\n", section("vehicle detection", f0).c_str());

    // ---- 10. the same through the app's ELM327 bus in front of the ELM327 emulator (UDS units)
    for (int kind = 0; kind < 3; kind++) {
        f0 = fails;
        sim::SimBus car; car.open();
        ElmEmu emu(car); emu.stnChip = kind == 1; emu.clone = kind == 2;
        emu.replyId = [&car](uint32_t tx) { auto it = car.car.resp.find(tx); return it == car.car.resp.end() ? 0u : it->second; };
        UsbPipe pipe;
        pipe.write = [&](const uint8_t *b, int n) { emu.write(b, n); return n; };
        pipe.read = [&](uint8_t *b, int n, int) { return emu.read(b, n, 0); };
        ElmBus elm(pipe); std::string errs; elm.onError = [&](const std::string &s) { errs += s + "\n"; };
        CHECK(elm.open());
        Engine e3; e3.quick = true; e3.envOnScan = true; CHECK(e3.loadPack(packPath, err));
        ScanRow row; CHECK(e3.scanOne(elm, e3.findModule("DEMO_Engine"), true, row));
        CHECK(row.present && row.faults.size() == 1 && has(row.faults[0].env, "Engine speed 750 rpm"));
        CHECK(e3.readVin(elm) == sim::DEMO_VIN);
        int dm = e3.findModule("DEMO_Dash"); ScanRow r2; CHECK(e3.scanOne(elm, dm, true, r2) && e3.variantOf(dm) == 1);
        printf("%s\n", section(kind == 0 ? "ELM327 v1.5" : kind == 1 ? "ELM327 STN / vLinker" : "ELM327 clone", f0).c_str());
        if (fails != f0 && !errs.empty()) printf("%s", errs.c_str());
    }

    // ---- 11. generic OBD-II (SAE J1979): units, readiness, codes, freeze frame, information, live values, clear
    for (int viaElm = 0; viaElm < 2; viaElm++) {
        f0 = fails;
        sim::SimBus car; car.open();
        ElmEmu emu(car); emu.stnChip = true;
        emu.replyId = [&car](uint32_t tx) { auto it = car.car.resp.find(tx); return it == car.car.resp.end() ? 0u : it->second; };
        UsbPipe pipe;
        pipe.write = [&](const uint8_t *b, int n) { emu.write(b, n); return n; };
        pipe.read = [&](uint8_t *b, int n, int) { return emu.read(b, n, 0); };
        ElmBus elm(pipe); if (viaElm) CHECK(elm.open());
        Bus &b = viaElm ? (Bus &)elm : (Bus &)car;
        auto es = obd::find(b);
        CHECK(es.size() == 1 && es[0].rx == 0x7E8 && obd::has(es[0], 0x0C) && obd::has(es[0], 0x5C) && !obd::has(es[0], 0x0A));
        if (es.size() == 1) {
            obd::readAll(b, es[0]); auto &u = es[0];
            CHECK(u.statusRead && u.mil && u.dtcCount == 2 && !u.diesel);
            int incomplete = 0; for (auto &m : u.monitors) if (!m.complete) incomplete++;
            CHECK(u.monitors.size() == 7 && incomplete == 2);
            CHECK(u.stored.size() == 2 && u.stored[0] == "P0301" && u.stored[1] == "P0171");
            CHECK(u.pending.size() == 1 && u.pending[0] == "P0420" && u.permanent.size() == 1);
            CHECK(u.freezeDtc == "P0301" && u.freeze.size() >= 5);
            bool rpm = false; for (auto &f : u.freeze) if (f.first == "Engine speed" && f.second == "750 rpm") rpm = true; CHECK(rpm);
            CHECK(u.vin == sim::DEMO_VIN && u.calId.size() == 1 && u.calId[0] == "SIMCAL0001" && u.cvn.size() == 1 && u.cvn[0] == "1A2B3C4D");
            CHECK(u.ecuName == "ECM-EngineControl");
            double v = 0; CHECK(obd::live(b, u, 0x05, v) && v == 90); CHECK(obd::live(b, u, 0x0C, v) && v >= 780 && v < 830);
            CHECK(obd::clear(b, es) == 1);
            obd::Ecu again = u; again.monitors.clear(); again.stored.clear(); again.pending.clear(); again.permanent.clear(); again.freeze.clear(); again.freezeDtc.clear();
            obd::readAll(b, again); CHECK(!again.mil && again.stored.empty() && again.freezeDtc.empty());
        }
        printf("%s\n", section(viaElm ? "OBD-II through ELM327" : "OBD-II", f0).c_str());
    }

    if (fails) { printf("%d FAILURE(S)\n", fails); return 1; }
    printf("ALL ENGINE TESTS PASSED\n");
    return 0;
}
