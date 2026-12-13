// DoIP (diagnostics over Ethernet, ISO 13400-2): the DoIP bus against the simulated car's DoIP entity. The demo pack's
// units get a DoIP address each (as the packs of newer cars carry it), the car answers on them as on CAN:
//   tools/engine_test/run.sh   (part of the engine tests)
#include "engine.h"
#include "sim.h"
#include "../../app/src/main/cpp/doip_bus.h"
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
using namespace opis;

int main(int argc, char **argv) {
    std::string packPath = argc > 1 ? argv[1] : "app/src/main/assets/demo/DEMO.json";
    std::string tmp = argc > 2 ? argv[2] : "/tmp";
    sim::installDemoKeys();

    // framing: header checks, a message split over reads, a broken header
    std::vector<uint8_t> f = doip::frame(doip::DIAG, {0x0E, 0x80, 0x10, 0x10, 0x22, 0xF1, 0x90}), buf;
    CHECK(f.size() == 15 && f[0] == 0x02 && f[1] == 0xFD && f[2] == 0x80 && f[3] == 0x01 && f[7] == 7);
    uint16_t type; std::vector<uint8_t> p; bool broken;
    buf.assign(f.begin(), f.begin() + 10); CHECK(!doip::take(buf, type, p, broken) && !broken);
    buf.insert(buf.end(), f.begin() + 10, f.end()); buf.insert(buf.end(), f.begin(), f.begin() + 3);
    CHECK(doip::take(buf, type, p, broken) && type == doip::DIAG && p.size() == 7 && buf.size() == 3);
    buf = {0x02, 0x02, 0, 0, 0, 0, 0, 0}; CHECK(!doip::take(buf, type, p, broken) && broken && buf.empty());

    Engine en; std::string err, out;
    en.quick = true; en.reportDir = tmp;
    en.onOut = [&](const std::string &s) { out += s + "\n"; };
    en.onLog = [&](const std::string &s) { out += s + "\n"; };
    CHECK(en.loadPack(packPath, err));

    // CAN first: DoIP addresses in the pack change nothing on a CAN adapter
    sim::SimBus can;
    uint16_t next = 0x4001;
    for (auto &m : en.pack.mods) if (m.link == 0 && !m.ids.empty()) {
        uint32_t d = Bus::DOIP_MARK | (m.addr == 0x19 ? 0x1010 : next++);
        can.car.alias[d] = m.ids[0].first; m.ids.push_back({d, d});
    }
    en.actScanAll(can);
    int canPresent = 0; for (auto &r : en.scan) if (r.present) canPresent++;
    CHECK(canPresent == 8);

    // the same car over DoIP: every CAN unit answers by its DoIP address, the TP 2.0 unit is not reachable that way
    sim::DoipEntity ent(can.car);
    UsbPipe pipe;
    pipe.write = [&](const uint8_t *b, int n) { ent.write(b, (size_t)n); return n; };
    pipe.read = [&](uint8_t *b, int n, int) { return ent.read(b, n); };
    DoipBus bus(pipe); bus.fast = true;
    std::string errs; bus.onError = [&](const std::string &s) { errs += s + "\n"; };
    CHECK(bus.open() && bus.gatewayAddress == "1010" && bus.entityId == (Bus::DOIP_MARK | 0x1010));
    std::string how; en.vin.clear();
    CHECK(en.readVin(bus) == sim::DEMO_VIN);
    out.clear(); en.actScanAll(bus);
    int present = 0, faults = 0, skipped = (int)en.scanSkipped.size();
    for (auto &r : en.scan) if (r.present) { present++; faults += (int)r.faults.size(); CHECK(Bus::isDoip(r.req)); }
    CHECK(present == 7 && faults == 4 && skipped == 1);
    if (present != 7) printf("%s\n%s", out.c_str(), errs.c_str());
    // emissions (OBD-II) over DoIP: the engine answers at its DoIP address
    CHECK(en.scanObd.size() == 1 && Bus::isDoip(en.scanObd.empty() ? 0 : en.scanObd[0].tx) && out.find("Readiness:") != std::string::npos);

    // a unit the gateway does not know: refused at once (NACK), not a timeout
    errs.clear(); std::vector<uint8_t> r;
    CHECK(bus.target(Bus::DOIP_MARK | 0x7777, Bus::DOIP_MARK | 0x7777) && !bus.xfer({0x22, 0xF1, 0x90}, r, 500) && errs.find("unknown target") != std::string::npos);
    // CAN ids are not DoIP addresses
    CHECK(!bus.reaches(0x7E0) && !bus.target(0x7E0, 0x7E8));
    // a unit's functions over DoIP: read the gateway's VIN identifier and the engine's fault memory
    int gw = -1; for (int i = 0; i < (int)en.pack.mods.size(); i++) if (en.pack.mods[i].addr == 0x19) gw = i;
    int proto = 0; CHECK(gw >= 0 && en.connectModule(bus, en.pack.mods[gw], proto) && proto == PROTO_UDS);

    printf(fails ? "DOIP TEST FAILED (%d)\n" : "DOIP TEST PASSED\n", fails);
    return fails ? 1 : 0;
}
