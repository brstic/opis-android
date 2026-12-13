// Sanity check of a built data pack with the real engine code: it loads, every unit's function list builds, every
// request can be built (inputs at their minimum), and every response layout decodes a zero-filled answer.
//   c++ -std=c++17 -O2 -Iapp/src/main/cpp/engine tools/engine_test/check_pack.cpp -o /tmp/check_pack && /tmp/check_pack pack.json
#include "engine.h"
#include <chrono>
using namespace opis;

int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: check_pack <pack.json>\n"); return 2; }
    auto t0 = std::chrono::steady_clock::now();
    Engine en; std::string err;
    if (!en.loadPack(argv[1], err)) { printf("LOAD FAILED: %s\n", err.c_str()); return 1; }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    printf("%s: %zu units, %zu functions, %zu jobs, loaded in %.0f ms\n", en.pack.platform.c_str(), en.pack.mods.size(), en.functionCount(), en.pack.jobs.size(), ms);
    size_t entries = 0, reqFail = 0, decFail = 0, noReq = 0; std::map<char, int> cats;
    for (int mi = 0; mi < (int)en.pack.mods.size(); mi++) {
        const pk::Module &m = en.pack.mods[mi];
        for (int v = -1; v < (int)m.vars.size(); v++) {            // every variant's list must build
            auto es = en.buildEntries(m, v);
            if (v == -1) { entries += es.size(); for (auto &e : es) cats[e.cat]++; }
        }
        for (auto &s : m.svc) {
            std::vector<std::pair<int, int>> in; en.pack.inputsOf(s, in);
            pk::Inputs inputs, inputs2;
            for (auto &x : in) {                                        // character fields "0", byte fields "00", numbers 0
                const pk::Dop &d = en.pack.dops[x.second];
                bool chars = d.base == pk::B_ASCII || d.base == pk::B_UTF8 || d.base == pk::B_UNI;
                inputs.add(0, chars ? "0" : "00"); inputs2.add(0, chars ? "" : "0000");
            }
            std::vector<uint8_t> rq;
            if (!en.pack.buildRequest(s, inputs, rq, err) && !en.pack.buildRequest(s, inputs2, rq, err)) { if (reqFail++ < 5) printf("  request %s / %s: %s\n", m.key.c_str(), en.pack.S(s.name).c_str(), err.c_str()); continue; }
            if (rq.empty()) { noReq++; continue; }
            if (s.sem == "VWMB" || s.rs.empty()) continue;
            std::vector<uint8_t> r(64, 0);                          // positive answer: the constants of the response, zeros elsewhere
            for (auto &p : s.rs) if (p.hasConst && p.bits <= 32 && p.bit == 0 && p.bits % 8 == 0)
                for (int b = 0; b < (p.bits ? p.bits : 8) / 8; b++) r[p.byte + b] = (uint8_t)((uint64_t)p.cval >> (8 * ((p.bits ? p.bits : 8) / 8 - 1 - b)));
            std::vector<pk::Value> vals;
            if (!en.pack.decode(s, r, vals, err)) { if (decFail++ < 8) printf("  decode %s / %s [%s] rq %s rs %s: %s\n", m.key.c_str(), en.pack.S(s.name).c_str(), s.sem.c_str(),
                hexStr(rq).c_str(), hexStr(std::vector<uint8_t>(r.begin(), r.begin() + 8)).c_str(), err.c_str());
                if (decFail <= 2) for (auto &p : s.rs) printf("     %s byte %d bit %d bits %d const %d %.0f dop %d\n", en.pack.S(p.name).c_str(), p.byte, p.bit, p.bits, p.hasConst, p.cval, p.dop); }
        }
    }
    printf("function list: %zu entries (", entries);
    for (auto &c : cats) printf("%c %d  ", c.first, c.second);
    printf(")\nrequests that could not be built: %zu, empty: %zu, responses that did not decode: %zu\n", reqFail, noReq, decFail);
    for (auto &j : en.pack.jobs) printf("job: %s (%zu steps)\n", j.title.c_str(), j.steps.size());
    return reqFail || decFail ? 1 : 0;
}
