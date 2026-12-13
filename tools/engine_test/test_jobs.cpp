// Runs every guided job of a user-built pack against the simulated car (the simulator answers from the same pack).
//   c++ -std=c++17 -O1 -Iapp/src/main/cpp/engine -Iapp/src/main/cpp tools/engine_test/test_jobs.cpp -o /tmp/test_jobs
//   /tmp/test_jobs ~/opis-data/packs/VW37X.json /tmp/rep [--doip]    -> "JOBS TEST PASSED"
// --doip: over DoIP (Ethernet) instead of CAN, for packs whose units have DoIP addresses.
#include "engine.h"
#include "sim.h"
#include "doip_bus.h"
#include <cstring>
#include <cstdio>
#include <algorithm>
using namespace opis;
int main(int argc, char **argv) {
    Engine en; std::string err, out; en.quick = true; en.reportDir = argv[2];
    en.onOut = [&](const std::string &s) { out += s + "\n"; }; en.onLog = [&](const std::string &) {};
    en.loadPack(argv[1], err);
    sim::SimBus can; can.car.fromPack(en.pack, "WVWZZZAUZKW000001");
    bool doip = argc > 3 && !strcmp(argv[3], "--doip");
    sim::DoipEntity ent(can.car); UsbPipe pipe;
    pipe.write = [&](const uint8_t *b, int n) { ent.write(b, (size_t)n); return n; };
    pipe.read = [&](uint8_t *b, int n, int) { return ent.read(b, n); };
    DoipBus dbus(pipe); dbus.fast = true;
    if (doip && !dbus.open()) { printf("JOBS TEST FAILED (DoIP did not open)\n"); return 1; }
    Bus &bus = doip ? (Bus &)dbus : (Bus &)can;
    int fails = 0;
    for (auto &j : en.pack.jobs) {
        out.clear(); std::vector<pk::Inputs> ins(j.steps.size());
        bool ok = j.steps.size() == 1 && j.steps[0].svc >= 0 && en.pack.mods[j.steps[0].mod].svc[j.steps[0].svc].cls == "C" ? true : en.runJob(bus, j, ins);
        std::string last = out.empty() ? "(setting, opened in the coding)" : out.substr(out.rfind('\n', out.size() - 2) + 1);
        // not a fault of the job: the simulated unit is another version without that function, or the one kept silent
        bool na = !ok && (out.find("[NOT OFFERED]") != std::string::npos ||
                          (can.car.silent >= 0 && std::any_of(j.steps.begin(), j.steps.end(), [&](const pk::JobStep &st) { return en.pack.mods[st.mod].addr == can.car.silent; })));
        printf("%-14s %s  %s", j.id.c_str(), ok ? "OK  " : na ? "N/A " : "FAIL", last.c_str()); if (out.empty()) printf("\n"); if (!ok && !na) fails++;
    }
    printf(fails ? "JOBS TEST FAILED (%d)\n" : "JOBS TEST PASSED\n", fails); return fails ? 1 : 0;
}
