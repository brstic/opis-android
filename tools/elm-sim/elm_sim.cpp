// A Wi-Fi ELM327 on your computer: the ELM327 emulator (elm_emu.h) in front of OPIS's demo car, on TCP.
// Point the app at it (Connect ▸ ELM327 ▸ Wi-Fi ▸ this computer's IP, port 35000) to test the whole ELM path
// (AT setup, headers, flow control, multi-frame answers) without an adapter or a car.
//   tools/elm-sim/run.sh [port] [--stn] [--clone] [--pack <data pack.json> [--vin <VIN>] [--sfd]]
// With --pack the car is built from a data pack (every unit answers everything with plausible bytes), to try
// the app with real vehicle data at the desk. --sfd protects the gateway and the instruments with a simulated
// online authorization: it accepts only the simulator's own test token, which it prints for each challenge.
// --doip: instead of an ELM327, the car's DoIP entity (diagnostics over Ethernet, ISO 13400) on port 13400 (or the
// port given): Connect ▸ Ethernet (DoIP) with this computer's address. Units are reached by their DoIP addresses.
#include "engine/sim.h"
#include "elm_emu.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <thread>

int main(int argc, char **argv) {
    int port = 0; bool stn = false, clone = false, sfd = false, doip = false; std::string packPath, vin;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--doip")) doip = true; else if (!strcmp(argv[i], "--sfd")) sfd = true; else if (!strcmp(argv[i], "--stn")) stn = true; else if (!strcmp(argv[i], "--clone")) clone = true;
        else if (!strcmp(argv[i], "--pack") && i + 1 < argc) packPath = argv[++i];
        else if (!strcmp(argv[i], "--vin") && i + 1 < argc) vin = argv[++i];
        else port = atoi(argv[i]);
    }
    if (!port) port = doip ? 13400 : 35000;
    pk::Pack pack; std::string err;
    if (!packPath.empty()) {
        FILE *pf = fopen(packPath.c_str(), "rb"); std::string text;
        if (pf) { char b[65536]; size_t k; while ((k = fread(b, 1, sizeof b, pf)) > 0) text.append(b, k); fclose(pf); }
        if (!pack.load(text, err)) { fprintf(stderr, "%s: %s\n", packPath.c_str(), err.c_str()); return 1; }
        if (vin.empty()) {                       // a VIN with the pack's first model code
            std::string code = pack.vin.empty() ? "ZZ" : pack.vin[0];
            vin = std::string(pack.platform.compare(0, 2, "AU") == 0 ? "WAUZZZ" : pack.platform.compare(0, 2, "SK") == 0 ? "TMBZZZ" :
                              pack.platform.compare(0, 2, "SE") == 0 ? "VSSZZZ" : "WVWZZZ") + code + "ZKW000001";
        }
        printf("car from %s (%zu units), VIN %s\n", pack.platform.c_str(), pack.mods.size(), vin.c_str());
    }
    int srv = socket(AF_INET, SOCK_STREAM, 0); int one = 1; setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = INADDR_ANY;
    if (bind(srv, (sockaddr *)&a, sizeof a) < 0 || listen(srv, 1) < 0) { perror("bind"); return 1; }
    if (doip) printf("DoIP entity (gateway 1010) of the OPIS simulated car on port %d\n", port);
    // vehicle identification (UDP, same port): answers the app's search with the VIN and the gateway's address
    if (doip) std::thread([port, vin]() {
        int u = socket(AF_INET, SOCK_DGRAM, 0); int on = 1; setsockopt(u, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
        sockaddr_in ua{}; ua.sin_family = AF_INET; ua.sin_port = htons(port); ua.sin_addr.s_addr = INADDR_ANY;
        if (bind(u, (sockaddr *)&ua, sizeof ua) < 0) { perror("udp bind"); return; }
        for (;;) {
            uint8_t b[512]; sockaddr_in from{}; socklen_t fl = sizeof from;
            ssize_t n = recvfrom(u, b, sizeof b, 0, (sockaddr *)&from, &fl);
            if (n < 8 || b[2] != 0x00 || b[3] != 0x01) continue;
            std::string v = vin.empty() ? "WVWZZZ00000000000" : vin; v.resize(17, '0');
            std::vector<uint8_t> pl(v.begin(), v.end());
            pl.insert(pl.end(), {0x10, 0x10, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0x00});
            std::vector<uint8_t> f = opis::doip::frame(opis::doip::VID_RESP, pl);
            sendto(u, f.data(), f.size(), 0, (sockaddr *)&from, fl);
            printf("vehicle identification answered\n"); fflush(stdout);
        }
    }).detach();
    else printf("ELM327 emulator (%s) for the OPIS demo car on port %d\n", stn ? "STN / vLinker" : clone ? "cheap clone" : "ELM327 v1.5", port);
    fflush(stdout);
    for (;;) {
        int c = accept(srv, nullptr, nullptr); if (c < 0) continue;
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        printf("client connected\n"); fflush(stdout);
        sim::SimBus car; car.open();
        if (!packPath.empty()) { car.car.fromPack(pack, vin, sfd); car.car.pvdLog = sfd; }
        if (doip) {
            sim::DoipEntity ent(car.car); uint8_t buf[4096];
            for (;;) {
                ssize_t n = recv(c, buf, sizeof buf, 0); if (n <= 0) break;
                ent.write(buf, (size_t)n);
                int m; uint8_t o[8192]; while ((m = ent.read(o, sizeof o)) > 0) send(c, o, m, 0);
            }
            close(c); printf("client gone\n"); fflush(stdout); continue;
        }
        opis::ElmEmu emu(car); emu.stnChip = stn; emu.clone = clone;
        emu.replyId = [&car](uint32_t tx) { auto it = car.car.resp.find(tx); return it == car.car.resp.end() ? 0u : it->second; };
        uint8_t buf[512]; std::string line;
        for (;;) {
            ssize_t n = recv(c, buf, sizeof buf, 0); if (n <= 0) break;
            for (ssize_t i = 0; i < n; i++) { if (buf[i] == '\r') { printf("> %s\n", line.c_str()); fflush(stdout); line.clear(); } else line += (char)buf[i]; }
            emu.write(buf, (int)n);
            opis::sleepMs(15);                              // a real adapter is never instant
            int m; uint8_t o[4096]; while ((m = emu.read(o, sizeof o, 0)) > 0) send(c, o, m, 0);
        }
        close(c); printf("client gone\n"); fflush(stdout);
    }
}
