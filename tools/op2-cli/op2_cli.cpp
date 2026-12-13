// Bench / desktop CLI: the OPIS core against a real Tactrix OpenPort 2.0 over its serial port (macOS
// /dev/cu.usbmodem*, Linux /dev/ttyACM*). Same transports as the app (op2_bus.h + the vendored op2lib/op2.c, built
// with -DOP2_ANDROID_USB) with a POSIX serial byte pipe behind the op2_usb_* hooks: a faithful on-hardware test.
//   build:  tools/op2-cli/build.sh
//   usage:  op2-cli <serial-port> [probe|ident]      probe = the adapter and its CAN channel only, ident = VIN and main units
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>

#include "engine/engine.h"
#include "op2_bus.h"

using namespace opis;

static int g_fd = -1;
extern "C" {
int op2_usb_isopen(void) { return g_fd >= 0; }
int op2_usb_write(const void *buf, int len) {
    const char *p = (const char *)buf; int done = 0;
    while (done < len) { ssize_t n = ::write(g_fd, p + done, len - done); if (n < 0) { if (errno == EINTR) continue; return 0; } done += (int)n; }
    return 1;
}
int op2_usb_read(void *buf, int max, int timeout_ms) {
    struct pollfd pf = {g_fd, POLLIN, 0};
    int pr = poll(&pf, 1, timeout_ms); if (pr <= 0) return pr < 0 ? -1 : 0;
    ssize_t n = ::read(g_fd, buf, max); return n < 0 ? -1 : (int)n;
}
}

static bool openSerial(const char *dev) {
    g_fd = ::open(dev, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (g_fd < 0) { perror("open"); return false; }
    struct termios t; if (tcgetattr(g_fd, &t) != 0) return false;
    cfmakeraw(&t); cfsetispeed(&t, B115200); cfsetospeed(&t, B115200);
    t.c_cflag |= (CLOCAL | CREAD); t.c_cflag &= ~CRTSCTS;
    t.c_cc[VMIN] = 0; t.c_cc[VTIME] = 0;
    tcsetattr(g_fd, TCSANOW, &t);
    int bits = TIOCM_DTR | TIOCM_RTS; ioctl(g_fd, TIOCMBIS, &bits);
    tcflush(g_fd, TCIOFLUSH);
    return true;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: %s <serial-port> [probe|ident]\n", argv[0]); return 2; }
    std::string cmd = argc > 2 ? argv[2] : "ident";
    if (!openSerial(argv[1])) return 1;

    UsbPipe pipe;
    pipe.write = [](const uint8_t *d, int n) { return op2_usb_write(d, n) ? n : -1; };
    pipe.read = [](uint8_t *d, int n, int t) { return op2_usb_read(d, n, t); };
    Op2Bus bus(pipe);
    bus.onError = [](const std::string &s) { printf("%s\n", s.c_str()); };

    printf("Opening the OpenPort 2.0 on %s ...\n", argv[1]);
    if (!bus.open()) { printf("The adapter did not come up.\n"); return 1; }
    printf("CAN channel up (500 kbit/s).\n");
    if (cmd == "probe") { bus.close(); return 0; }

    // ident: the VIN, then part number, software version and system name of the units most cars have
    Engine en; en.onOut = [](const std::string &s) { printf("%s\n", s.c_str()); };
    std::string vin = en.readVin(bus);
    printf("\nVIN       %s\n", vin.empty() ? "- (no answer)" : vin.c_str());
    static const struct { const char *name; uint32_t tx, rx; } U[] = {{"Engine", 0x7E0, 0x7E8}, {"Gateway", 0x710, 0x77A},
        {"Instruments", 0x714, 0x77E}, {"Brakes", 0x713, 0x77D}, {"Airbag", 0x715, 0x77F}, {"Steering", 0x712, 0x77C}};
    auto txt = [](const std::vector<uint8_t> &r) { std::string t; for (size_t i = 3; i < r.size(); i++) if (r[i] >= 32 && r[i] < 127) t += (char)r[i]; return t; };
    for (auto &u : U) {
        if (!bus.target(u.tx, u.rx, LINK_CAN)) continue;
        std::vector<uint8_t> r; std::string pn, sw, sys;
        if (bus.xfer({0x22, 0xF1, 0x87}, r, 500)) pn = txt(r); else if (!bus.gotAnswer) { printf("%-12s %03X  no answer\n", u.name, u.tx); continue; }
        if (bus.xfer({0x22, 0xF1, 0x89}, r, 500)) sw = txt(r);
        if (bus.xfer({0x22, 0xF1, 0x97}, r, 500)) sys = txt(r);
        printf("%-12s %03X  part %s  sw %s  %s\n", u.name, u.tx, pn.empty() ? "-" : pn.c_str(), sw.empty() ? "-" : sw.c_str(), sys.c_str());
    }
    bus.close();
    return 0;
}
