// JNI bridge: the portable OPIS engine (engine/*.h) + the OpenPort 2.0 and ELM327 transports exposed to
// Kotlin. The engine runs in native code; USB I/O and UI callbacks cross back to Kotlin. All native
// methods are called from a single background thread (Kotlin coroutine), which is JVM-attached, so the
// upcalls (USB read/write, log/live) use that thread's JNIEnv.
#include <jni.h>
#include <cmath>
#include <memory>
#include <string>
#include <vector>
#include "engine/engine.h"
#include "engine/sim.h"
#include "engine/trace.h"
#include "engine/obd.h"
#include "op2_bus.h"
#include "elm_bus.h"
#include "doip_bus.h"

using namespace opis;

static JavaVM *g_vm = nullptr;
static jobject g_usb = nullptr;          // Kotlin UsbLink: int write(byte[]), byte[] read(int,int)
static jobject g_cb = nullptr;           // Kotlin NativeCallbacks: onLog/onOut/onLive
static jmethodID m_write = nullptr, m_read = nullptr, m_onLog = nullptr, m_onOut = nullptr, m_onLive = nullptr;
static jobject g_link = nullptr;         // Kotlin UsbLink of an ELM327 / vLinker (USB-serial, Bluetooth, BLE, Wi-Fi)
static jmethodID m_lwrite = nullptr, m_lread = nullptr;

static Engine g_en;
static std::unique_ptr<Op2Bus> g_op2;
static std::unique_ptr<ReplayBus> g_replay;
// A job as it will run on this car: steps with variants resolved against the connected unit (see
// Engine::resolveJob), chosen when its values are asked for, so the questions match what gets written.
static std::map<std::string, pk::Job> g_jobUse;
static std::unique_ptr<ElmBus> g_elm;
static std::unique_ptr<DoipBus> g_doip;     // DoIP (Ethernet) to the car's gateway
static std::unique_ptr<sim::SimBus> g_sim;     // demo mode: the simulated car
static TraceWriter g_rec; static bool g_recording = false;
// Demo mode: the simulated car unlocks only with its made-up test keys (sim::demoKey). While it runs, the real keys
// are put aside and only the demo pack's test keys are known; the real keys come back when the demo ends.
static std::map<std::string, sk::Key> g_realKeys; static bool g_demoKeys = false, g_realLoaded = false;
static void useDemoKeys(bool on) {
    if (on == g_demoKeys) return;
    if (on) { g_realKeys = sk::keys(); g_realLoaded = sk::loaded(); sim::installDemoKeys(); }
    else { sk::keys() = g_realKeys; sk::loaded() = g_realLoaded; g_realKeys.clear(); }
    g_demoKeys = on;
}
static Bus *bus() { if (g_replay) return g_replay.get(); if (g_sim) return g_sim.get(); if (g_elm) return g_elm.get(); if (g_doip) return g_doip.get(); return g_op2.get(); }
static std::vector<PackInfo> g_packs;    // pack heads for VIN detection

static JNIEnv *env() {
    void *p = nullptr;
    if (g_vm->GetEnv(&p, JNI_VERSION_1_6) == JNI_OK) return (JNIEnv *)p;
    JNIEnv *e = nullptr;
#ifdef __ANDROID__
    g_vm->AttachCurrentThread(&e, nullptr);
#else
    g_vm->AttachCurrentThread((void **)&e, nullptr);
#endif
    return e;
}

// ---- helpers ----
static std::string jToStr(JNIEnv *e, jstring s) {
    if (!s) return "";
    const char *c = e->GetStringUTFChars(s, nullptr); std::string r = c ? c : ""; e->ReleaseStringUTFChars(s, c); return r;
}
static jstring toJ(JNIEnv *e, const std::string &s) { return e->NewStringUTF(s.c_str()); }
static std::string esc(const std::string &s) {
    std::string o; for (char c : s) {
        switch (c) { case '"': o += "\\\""; break; case '\\': o += "\\\\"; break; case '\n': o += "\\n"; break;
            case '\r': break; case '\t': o += "\\t"; break;
            default: if ((unsigned char)c < 0x20) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; } else o += c; }
    }
    return o;
}
static std::string q(const std::string &s) { return "\"" + esc(s) + "\""; }

// ---- USB pipe backed by the Kotlin UsbLink ----
static int usbWrite(const uint8_t *d, int n) {
    JNIEnv *e = env();
    jbyteArray a = e->NewByteArray(n); e->SetByteArrayRegion(a, 0, n, (const jbyte *)d);
    int r = e->CallIntMethod(g_usb, m_write, a); e->DeleteLocalRef(a);
    if (e->ExceptionCheck()) { e->ExceptionClear(); return -1; }
    return r;
}
static int usbRead(uint8_t *buf, int max, int timeoutMs) {
    JNIEnv *e = env();
    jbyteArray a = (jbyteArray)e->CallObjectMethod(g_usb, m_read, (jint)max, (jint)timeoutMs);
    if (e->ExceptionCheck()) { e->ExceptionClear(); return -1; }
    if (!a) return 0;
    int n = e->GetArrayLength(a); if (n > max) n = max;
    if (n > 0) e->GetByteArrayRegion(a, 0, n, (jbyte *)buf);
    e->DeleteLocalRef(a);
    return n;
}
// ---- byte link of an ELM327 (set by nativeSetLink). A closed link throws in Kotlin: reported as -1 (adapter lost).
static int linkWrite(const uint8_t *d, int n) {
    if (!g_link) return -1;
    JNIEnv *e = env(); jbyteArray a = e->NewByteArray(n); e->SetByteArrayRegion(a, 0, n, (const jbyte *)d);
    int r = e->CallIntMethod(g_link, m_lwrite, a); e->DeleteLocalRef(a);
    if (e->ExceptionCheck()) { e->ExceptionClear(); return -1; }
    return r;
}
static int linkRead(uint8_t *buf, int max, int timeoutMs) {
    if (!g_link) return -1;
    JNIEnv *e = env();
    jbyteArray a = (jbyteArray)e->CallObjectMethod(g_link, m_lread, (jint)max, (jint)timeoutMs);
    if (e->ExceptionCheck()) { e->ExceptionClear(); return -1; }
    if (!a) return -1;
    int n = e->GetArrayLength(a); if (n > max) n = max;
    if (n > 0) e->GetByteArrayRegion(a, 0, n, (jbyte *)buf);
    e->DeleteLocalRef(a); return n;
}
static void dropBuses() {
    g_jobUse.clear(); g_en.stop = false;     // the Stop that ended the old connection is spent
    if (g_recording) { g_rec.close(); g_recording = false; }
    g_replay.reset(); g_sim.reset(); useDemoKeys(false);
    if (g_elm) { g_elm->close(); g_elm.reset(); }
    if (g_doip) { g_doip->close(); g_doip.reset(); }
    if (g_op2) { g_op2->close(); g_op2.reset(); }
}
static void cbLog(const std::string &s) { JNIEnv *e = env(); jstring j = toJ(e, s); e->CallVoidMethod(g_cb, m_onLog, j); e->DeleteLocalRef(j); }
static void cbOut(const std::string &s) { JNIEnv *e = env(); jstring j = toJ(e, s); e->CallVoidMethod(g_cb, m_onOut, j); e->DeleteLocalRef(j); }

static void wireCallbacks() {
    g_en.onLog = [](const std::string &s) { cbLog(s); };
    g_en.onOut = [](const std::string &s) { cbOut(s); };
    g_en.onLive = [](const std::string &fn, const std::vector<pk::Value> &vs) {
        JNIEnv *e = env();
        std::vector<float> nums; std::vector<std::string> names;
        for (auto &v : vs) if (!std::isnan(v.num)) { nums.push_back((float)v.num); names.push_back(v.unit.empty() ? v.name : v.name + "\x1f" + v.unit); }   // name <US> unit, split in Kotlin
        jfloatArray fa = e->NewFloatArray((jsize)nums.size()); if (!nums.empty()) e->SetFloatArrayRegion(fa, 0, (jsize)nums.size(), nums.data());
        jclass sc = e->FindClass("java/lang/String");
        jobjectArray na = e->NewObjectArray((jsize)names.size(), sc, nullptr);
        for (size_t i = 0; i < names.size(); i++) { jstring s = toJ(e, names[i]); e->SetObjectArrayElement(na, (jsize)i, s); e->DeleteLocalRef(s); }
        jstring jf = toJ(e, fn);
        e->CallVoidMethod(g_cb, m_onLive, jf, fa, na);
        e->DeleteLocalRef(jf); e->DeleteLocalRef(fa); e->DeleteLocalRef(na); e->DeleteLocalRef(sc);
    };
}

// One scanned unit as JSON: its module index, name, protocol, identification and faults (with severity:
// 2 = active now, 1 = stored / earlier) and their freeze-frame data.
static std::string rowJson(const ScanRow &r) {
    std::string o = "{\"mod\":" + std::to_string(r.mod) + ",\"name\":" + q(r.name) + ",\"id\":" + std::to_string(r.req) +
        ",\"present\":" + (r.present ? "true" : "false") + ",\"missing\":" + (r.missing ? "true" : "false") +
        ",\"proto\":" + q(r.proto == PROTO_KWP ? "KWP" : r.proto == PROTO_UDS ? "UDS" : "") +
        ",\"ident\":" + q(r.ident) + ",\"note\":" + q(r.note) + ",\"faults\":[";
    bool f1 = true;
    for (auto &f : r.faults) {
        if (!f1) o += ","; f1 = false;
        std::string st = statusText(f.d);
        int sev = st.find("active now") != std::string::npos ? 2 : 1;
        std::string detail = f.d.bits == 24 ? udsStatusDetail(f.d.status) : st;
        o += "{\"code\":" + q(dtcName(f.d)) + ",\"text\":" + q(f.text) + ",\"status\":" + q(st) + ",\"detail\":" + q(detail) +
             ",\"sev\":" + std::to_string(sev) + ",\"env\":" + q(f.env) + "}";
    }
    return o + "]}";
}
static std::string scanJson() {
    std::string o = "["; bool first = true;
    for (auto &r : g_en.scan) { if (!r.present && !r.missing) continue; if (!first) o += ","; first = false; o += rowJson(r); }
    return o + "]";
}

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *) { g_vm = vm; return JNI_VERSION_1_6; }

// ---- USB byte I/O hooks called by the vendored op2.c (built with -DOP2_ANDROID_USB) ----
int op2_usb_write(const void *buf, int len) {
    UsbPipe *p = op2ActivePipe(); if (!p || !p->write) return 0;
    int w = p->write((const uint8_t *)buf, len); return (w == len) ? 1 : 0;
}
int op2_usb_read(void *buf, int max, int timeout_ms) {
    UsbPipe *p = op2ActivePipe(); if (!p || !p->read) return -1;
    return p->read((uint8_t *)buf, max, timeout_ms);
}
int op2_usb_isopen(void) { return op2ActivePipe() ? 1 : 0; }

// Register the Kotlin UsbLink and NativeCallbacks objects (global refs) and cache their method ids.
JNIEXPORT void JNICALL Java_com_opis_diag_Native_nativeRegister(JNIEnv *e, jclass, jobject usb, jobject cb) {
    if (g_usb) e->DeleteGlobalRef(g_usb);
    if (g_cb) e->DeleteGlobalRef(g_cb);
    g_usb = e->NewGlobalRef(usb); g_cb = e->NewGlobalRef(cb);
    jclass uc = e->GetObjectClass(usb);
    m_write = e->GetMethodID(uc, "write", "([B)I");
    m_read = e->GetMethodID(uc, "read", "(II)[B");
    jclass cc = e->GetObjectClass(cb);
    m_onLog = e->GetMethodID(cc, "onLog", "(Ljava/lang/String;)V");
    m_onOut = e->GetMethodID(cc, "onOut", "(Ljava/lang/String;)V");
    m_onLive = e->GetMethodID(cc, "onLive", "(Ljava/lang/String;[F[Ljava/lang/String;)V");
    wireCallbacks();
}

// Load the key file (coding unlock) and the pack heads from a data directory. Returns a JSON array of packs.
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeSetup(JNIEnv *e, jclass, jstring dataDir, jstring keyFile, jstring reportDir) {
    std::string dir = jToStr(e, dataDir), key = jToStr(e, keyFile), rep = jToStr(e, reportDir);
    g_en.reportDir = rep;
    if (!key.empty()) { bool d = g_demoKeys; useDemoKeys(false); sk::load(key); useDemoKeys(d); }   // keep demo keys in place during a demo
    g_packs.clear();
    // the Kotlin side passes the list of pack file paths, newline-separated, in dataDir
    std::string list = dir; size_t p = 0;
    while (p < list.size()) {
        size_t nl = list.find('\n', p); std::string path = list.substr(p, nl == std::string::npos ? std::string::npos : nl - p);
        p = nl == std::string::npos ? list.size() : nl + 1;
        if (path.empty()) continue;
        PackInfo pi; if (readPackHead(path, pi)) g_packs.push_back(pi);
    }
    std::string o = "["; for (size_t i = 0; i < g_packs.size(); i++) { if (i) o += ",";
        o += "{\"id\":" + q(g_packs[i].id) + ",\"title\":" + q(g_packs[i].title) + ",\"path\":" + q(g_packs[i].path) + "}"; }
    o += "]";
    return toJ(e, o);
}

JNIEXPORT jint JNICALL Java_com_opis_diag_Native_nativeKeyCount(JNIEnv *, jclass) { return (jint)sk::keys().size(); }

JNIEXPORT jboolean JNICALL Java_com_opis_diag_Native_nativeConnect(JNIEnv *, jclass) {
    UsbPipe pipe; pipe.write = usbWrite; pipe.read = usbRead;
    dropBuses();
    if (!g_en.reportDir.empty()) {       // raw adapter log next to the session log, for adapter-level faults
        char ts[32]; time_t t = time(nullptr); strftime(ts, sizeof ts, "%Y%m%d_%H%M%S", localtime(&t));
        setenv("OP2_J2534_LOG", (g_en.reportDir + "/OPIS_op2_" + ts + ".log").c_str(), 1);
    }
    g_op2.reset(new Op2Bus(pipe));
    g_op2->onError = [](const std::string &s) { cbOut(s); };   // also into the run card: it is often the reason a step failed
    return g_op2->open() ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT void JNICALL Java_com_opis_diag_Native_nativeDisconnect(JNIEnv *, jclass) { dropBuses(); }

// The byte link an ELM327 / vLinker is reached through (call before nativeConnectElm; null clears it).
JNIEXPORT void JNICALL Java_com_opis_diag_Native_nativeSetLink(JNIEnv *e, jclass, jobject link) {
    if (g_link) { e->DeleteGlobalRef(g_link); g_link = nullptr; }
    if (!link) return;
    g_link = e->NewGlobalRef(link);
    jclass c = e->GetObjectClass(link);
    m_lwrite = e->GetMethodID(c, "write", "([B)I");
    m_lread = e->GetMethodID(c, "read", "(II)[B");
}
// Talk to an ELM327 over the link. Returns its version text, or "" when nothing answered.
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeConnectElm(JNIEnv *e, jclass) {
    dropBuses();
    if (!g_link) return toJ(e, "");
    UsbPipe p; p.write = linkWrite; p.read = linkRead;
    g_elm.reset(new ElmBus(p));
    g_elm->onError = [](const std::string &s) { cbOut(s); };   // out also goes into the session log
    g_elm->trace = [](const std::string &s) { cbLog(s); };       // AT exchanges of the bring-up into the session log
    if (!g_elm->open()) { g_elm.reset(); return toJ(e, ""); }
    g_elm->trace = nullptr;                                       // afterwards only errors, so the log stays readable
    cbLog("ELM327 adapter: " + g_elm->adapterVersion());
    return toJ(e, g_elm->adapterVersion().empty() ? "ELM327" : g_elm->adapterVersion());
}
// Talk DoIP (ISO 13400) over the link (a TCP connection to the car's DoIP entity, port 13400). Returns the gateway's
// logical address as hex, or "" when the vehicle did not open diagnostics (the reason went to the session log).
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeConnectDoip(JNIEnv *e, jclass, jint tester) {
    dropBuses();
    if (!g_link) return toJ(e, "");
    UsbPipe p; p.write = linkWrite; p.read = linkRead;
    g_doip.reset(new DoipBus(p));
    if (tester > 0) g_doip->tester = (uint16_t)tester;
    std::string why; g_doip->onError = [&why](const std::string &s) { why = s; cbOut(s); };
    if (!g_doip->open()) { g_doip.reset(); cbLog(why); return toJ(e, ""); }
    g_doip->onError = [](const std::string &s) { cbOut(s); };
    cbLog("DoIP: diagnostics open, gateway " + g_doip->gatewayAddress);
    return toJ(e, g_doip->gatewayAddress);
}
// Demo mode: the simulated VW car of the engine tests answers (no adapter, nothing sent anywhere), with the
// made-up demo data pack that ships with the app. Returns the vehicle as JSON {vin,packId,title} ("{}" on failure).
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeUseSimulator(JNIEnv *e, jclass, jstring demoPack) {
    dropBuses(); g_sim.reset(new sim::SimBus()); g_sim->open(); useDemoKeys(true);
    cbLog("Demo mode: a simulated car answers. Nothing is sent to a real vehicle.");
    g_jobUse.clear(); std::string err;
    if (!g_en.loadPack(jToStr(e, demoPack), err)) { cbLog(err); return toJ(e, "{}"); }
    g_en.vin = g_en.readVin(*g_sim);
    return toJ(e, "{\"vin\":" + q(g_en.vin) + ",\"packId\":" + q(g_en.pack.platform) + ",\"title\":" + q(g_en.pack.title) + "}");
}
// True when the last VIN search found that the adapter sees no vehicle bus (powered, but not on a car / ignition off).
JNIEXPORT jboolean JNICALL Java_com_opis_diag_Native_nativeNoBus(JNIEnv *, jclass) { return bus() && bus()->noBus ? JNI_TRUE : JNI_FALSE; }
JNIEXPORT jboolean JNICALL Java_com_opis_diag_Native_nativeIsStn(JNIEnv *, jclass) { return g_elm && g_elm->isStn() ? JNI_TRUE : JNI_FALSE; }

JNIEXPORT jboolean JNICALL Java_com_opis_diag_Native_nativeLoadPack(JNIEnv *e, jclass, jstring path) {
    g_jobUse.clear(); std::string err; bool ok = g_en.loadPack(jToStr(e, path), err); if (!err.empty()) cbLog(err); return ok ? JNI_TRUE : JNI_FALSE;
}

// Detect the car from the VIN, load the matching pack. Returns JSON {vin,packId,title} or {} on failure.
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeDetect(JNIEnv *e, jclass) {
    if (!bus()) return toJ(e, "{}");
    g_en.stop = false;                       // a Stop / Disconnect earlier must not cut the next VIN search short
    std::string how; int k = g_en.detectVehicle(*bus(), g_packs, how);
    cbLog(how);
    if (k < 0 || k >= (int)g_packs.size()) return toJ(e, "{}");
    g_jobUse.clear(); std::string err; g_en.loadPack(g_packs[k].path, err);
    std::string o = "{\"vin\":" + q(g_en.vin) + ",\"packId\":" + q(g_packs[k].id) + ",\"title\":" + q(g_packs[k].title) + "}";
    return toJ(e, o);
}

// The units the last scan could not ask with this adapter, and why: {"why":"...","units":["..."]}.
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeScanSkipped(JNIEnv *e, jclass) {
    std::string o = "{\"why\":" + q(g_en.scanSkippedWhy) + ",\"units\":[";
    for (size_t i = 0; i < g_en.scanSkipped.size(); i++) o += (i ? "," : "") + q(g_en.scanSkipped[i]);
    return toJ(e, o + "]}");
}
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeScan(JNIEnv *e, jclass) {
    if (!bus() || !g_en.packOk) return toJ(e, "[]");
    g_en.stop = false; g_en.actScanAll(*bus());
    return toJ(e, scanJson());
}
JNIEXPORT void JNICALL Java_com_opis_diag_Native_nativeClearAll(JNIEnv *, jclass) { if (bus() && g_en.packOk) { g_en.stop = false; g_en.actClearAll(*bus()); } }

// Control units of the loaded vehicle with how many functions of each kind they have (for the unit tabs):
// L live data, A actuator tests, R routines / basic settings, W coding writes, C coding reads, I identification.
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeModules(JNIEnv *e, jclass) {
    std::string o = "[";
    for (size_t i = 0; i < g_en.pack.mods.size(); i++) {
        const pk::Module &m = g_en.pack.mods[i];
        int n[128] = {0};
        for (auto &sv : m.svc) if (!sv.cls.empty() && sv.cls != "E") n[(unsigned char)sv.cls[0] & 127]++;
        if (i) o += ",";
        o += "{\"i\":" + std::to_string(i) + ",\"key\":" + q(m.key) + ",\"name\":" + q(g_en.modName(m)) + ",\"addr\":" + std::to_string(m.addr) +
             ",\"link\":" + std::to_string(m.link) + ",\"live\":" + std::to_string(n['L']) + ",\"tests\":" + std::to_string(n['A']) +
             ",\"routines\":" + std::to_string(n['R']) + ",\"coding\":" + std::to_string(n['W'] + n['C']) +
             ",\"ids\":" + std::to_string(n['I']) + ",\"dtcs\":" + std::to_string(m.dtc.size()) + "}";
    }
    return toJ(e, o + "]");
}

// Read one control unit: identification + faults with freeze-frame data (JSON row, "present":false if silent).
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeUnit(JNIEnv *e, jclass, jint mi) {
    if (!bus() || !g_en.packOk || mi < 0 || mi >= (int)g_en.pack.mods.size()) return toJ(e, "{}");
    g_en.stop = false;
    ScanRow row; g_en.scanOne(*bus(), mi, true, row);
    for (auto &r : g_en.scan) if (r.mod == mi) r = row;          // keep the last full check in step
    return toJ(e, rowJson(row));
}
// Clear one control unit's fault memory.
JNIEXPORT jboolean JNICALL Java_com_opis_diag_Native_nativeClearUnit(JNIEnv *, jclass, jint mi) {
    if (!bus() || !g_en.packOk || mi < 0 || mi >= (int)g_en.pack.mods.size()) return JNI_FALSE;
    int proto = 0; const pk::Module &m = g_en.pack.mods[mi];
    if (!g_en.connectModule(*bus(), m, proto)) { cbLog("[FAIL] " + g_en.modName(m) + " does not answer"); return JNI_FALSE; }
    bool ok = g_en.clearFaults(*bus(), proto);
    cbLog(std::string(ok ? "[OK] fault memory cleared: " : "[FAIL] could not clear: ") + g_en.modName(m) + (ok ? "" : " (" + nrcText(bus()->lastNrc) + ")"));
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeFunctions(JNIEnv *e, jclass, jint mi, jstring filter) {
    // a unit whose functions differ between data variants: read which variant it is first (VW F19E / F1A2)
    if (bus() && mi >= 0 && mi < (int)g_en.pack.mods.size() && !g_en.pack.mods[mi].vars.empty() && !g_en.modVar.count(mi)) {
        int proto = 0; g_en.stop = false;
        if (g_en.connectModule(*bus(), g_en.pack.mods[mi], proto) && proto == PROTO_UDS) g_en.readVariant(*bus(), mi);
    }
    g_en.selectModule(mi); std::string f = jToStr(e, filter);
    std::string o = "["; bool first = true;
    for (size_t i = 0; i < g_en.entries.size(); i++) { const Entry &en = g_en.entries[i];
        if (!f.empty() && en.name.find(f) == std::string::npos) continue;
        if (!first) o += ","; first = false;
        Coding c; bool coding = g_en.codingLayout(g_en.pack.mods[mi], en, c) && c.write >= 0;
        o += "{\"i\":" + std::to_string(i) + ",\"cat\":\"" + std::string(1, en.cat) + "\",\"name\":" + q(en.name) +
             (coding ? ",\"coding\":" + std::to_string(c.fields.size()) : std::string()) + "}"; }
    o += "]"; return toJ(e, o);
}

// What a function asks for before it runs, in order: [{name, unit, kind: number|choice|text|bytes, choices, min, max}].
// Numbers are physical values; a choice sends its code; text / bytes go as strings (see pk::Pack::encode).
// One request input as JSON: {name, unit, kind: number|choice|text|bytes, choices, min, max}. Numbers are physical
// values; a choice sends its code; text / bytes go as strings (see pk::Pack::encode).
static std::string inputJson(const pk::Pack &pk_, int nameIdx, int dopIdx) {
    const pk::Dop &d = pk_.dops[dopIdx];
    std::string kind = pk::Pack::isTextual(d) ? ((d.base == pk::B_ASCII || d.base == pk::B_UTF8 || d.base == pk::B_UNI) ? "text" : "bytes")
                     : d.cat == pk::C_TEXT ? "choice" : "number";
    std::string ch = "[";
    if (kind == "choice") { bool f = true;
        for (auto &sc : d.sc) if (sc.text >= 0 && sc.hasLo) { if (!f) ch += ","; f = false;
            ch += "{\"v\":" + std::to_string((long long)sc.lo) + ",\"label\":" + q(pk_.S(sc.text)) + "}"; } }
    ch += "]";
    double mn = 0, mx = 0;
    if (kind == "number" && d.bits > 0 && d.bits <= 32) {
        double rlo = d.base == pk::B_INT ? -std::pow(2.0, d.bits - 1) : 0, rhi = d.base == pk::B_INT ? std::pow(2.0, d.bits - 1) - 1 : std::pow(2.0, d.bits) - 1;
        mn = rlo; mx = rhi;
        if ((d.cat == pk::C_LINEAR || d.cat == pk::C_SCALE) && !d.sc.empty() && d.sc[0].lin && d.sc[0].den != 0) {
            double a = (d.sc[0].n0 + d.sc[0].n1 * rlo) / d.sc[0].den, b = (d.sc[0].n0 + d.sc[0].n1 * rhi) / d.sc[0].den;
            mn = std::min(a, b); mx = std::max(a, b);
        }
    }
    return "{\"name\":" + q(pk_.S(nameIdx)) + ",\"unit\":" + q(d.unit >= 0 ? pk_.S(d.unit) : "") + ",\"kind\":" + q(kind) +
           ",\"choices\":" + ch + ",\"min\":" + std::to_string(mn) + ",\"max\":" + std::to_string(mx) + "}";
}
// What a function asks for before it runs, in order.
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeInputs(JNIEnv *e, jclass, jint mi, jint entry) {
    if (mi < 0 || mi >= (int)g_en.pack.mods.size()) return toJ(e, "[]");
    if (mi != g_en.curMod) g_en.selectModule(mi);
    if (entry < 0 || entry >= (int)g_en.entries.size() || g_en.entries[entry].main < 0) return toJ(e, "[]");
    const pk::Pack &pk_ = g_en.pack; const pk::Service &sv = pk_.mods[mi].svc[g_en.entries[entry].main];
    std::vector<std::pair<int, int>> in; pk_.inputsOf(sv, in);
    std::string o = "["; for (size_t k = 0; k < in.size(); k++) { if (k) o += ","; o += inputJson(pk_, in[k].first, in[k].second); }
    return toJ(e, o + "]");
}
JNIEXPORT jboolean JNICALL Java_com_opis_diag_Native_nativeRun(JNIEnv *e, jclass, jint mi, jint entry, jdoubleArray nums, jobjectArray texts) {
    if (!bus()) return JNI_FALSE;
    pk::Inputs in;
    jsize n = nums ? e->GetArrayLength(nums) : 0;
    std::vector<jdouble> v(n); if (n) e->GetDoubleArrayRegion(nums, 0, n, v.data());
    for (jsize i = 0; i < n; i++) {
        std::string t;
        if (texts && i < e->GetArrayLength(texts)) { jstring js = (jstring)e->GetObjectArrayElement(texts, i); t = jToStr(e, js); if (js) e->DeleteLocalRef(js); }
        in.add((double)v[i], t);
    }
    g_en.stop = false; return g_en.runFunction(*bus(), mi, entry, in) ? JNI_TRUE : JNI_FALSE;
}
// Read several functions of one unit once, quietly: [{i, ok, values:[{name, text, unit}]}]. Used by the Info and
// Coding tabs to show current values as a list (what the unit says, no raw frames).
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeReadValues(JNIEnv *e, jclass, jint mi, jintArray sel) {
    if (!bus() || mi < 0 || mi >= (int)g_en.pack.mods.size()) return toJ(e, "[]");
    if (mi != g_en.curMod) g_en.selectModule(mi);
    const pk::Module &m = g_en.pack.mods[mi]; int proto = m.proto;
    std::vector<jint> v; if (sel) { jsize n = e->GetArrayLength(sel); v.resize(n); if (n) e->GetIntArrayRegion(sel, 0, n, v.data()); }
    g_en.stop = false;
    if (!g_en.connectModule(*bus(), m, proto)) return toJ(e, "[]");
    std::string o = "["; bool first = true; int asked = 0, refused = 0, confused = 0;
    auto keepOut = g_en.onOut, keepLog = g_en.onLog;                  // quiet: one summary line instead of a line per value
    g_en.onOut = [](const std::string &) {}; g_en.onLog = [](const std::string &) {};
    for (jint ei : v) {
        if (g_en.stop) break;
        if (ei < 0 || ei >= (int)g_en.entries.size() || g_en.entries[ei].main < 0) continue;
        std::vector<pk::Value> vals;
        unsigned odd0 = bus()->odd;
        bool ok = g_en.runService(*bus(), m, g_en.entries[ei].main, proto, {}, vals, true);
        bool odd = !ok && bus()->odd > odd0;                              // answered, but not to this question
        asked++; if (!ok) refused++; if (odd) confused++;
        if (!first) o += ","; first = false;
        o += "{\"i\":" + std::to_string(ei) + ",\"ok\":" + (ok ? "true" : "false") + ",\"odd\":" + (odd ? "true" : "false") + ",\"values\":[";
        bool f2 = true;
        for (auto &x : vals) {
            if (x.text.empty() && std::isnan(x.num)) continue;                       // a heading, no value
            if (!f2) o += ","; f2 = false;
            std::string t = x.text.empty() ? pk::Pack::fmtNum(x.num) : x.text;
            o += "{\"name\":" + q(x.name) + ",\"text\":" + q(t) + ",\"unit\":" + q(x.unit) + "}";
        }
        o += "]}";
    }
    g_en.onOut = keepOut; g_en.onLog = keepLog;
    if (confused) cbLog("[read] " + g_en.modName(m) + ": " + std::to_string(asked - refused) + " of " + std::to_string(asked) +
                        " values answered; " + std::to_string(confused) + " times " + Engine::confusedText(*bus()));
    else cbLog("[read] " + g_en.modName(m) + ": " + std::to_string(asked - refused) + " of " + std::to_string(asked) + " values answered" +
               (refused ? " (" + std::to_string(refused) + " not offered by this unit version)" : ""));
    return toJ(e, o + "]");
}
JNIEXPORT void JNICALL Java_com_opis_diag_Native_nativeLive(JNIEnv *e, jclass, jint mi, jintArray sel, jint rounds) {
    if (!bus()) return;
    std::vector<int> s; if (sel) { jsize n = e->GetArrayLength(sel); std::vector<jint> v(n); e->GetIntArrayRegion(sel, 0, n, v.data()); for (auto x : v) s.push_back((int)x); }
    g_en.stop = false; g_en.runLive(*bus(), mi, s, {}, rounds);
}
JNIEXPORT void JNICALL Java_com_opis_diag_Native_nativeStop(JNIEnv *, jclass) { g_en.stop = true; }
// Long coding field by field: {ok, raw, fields:[{i, name, bits, value, choices:[{v, label}]}]}
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeCodingRead(JNIEnv *e, jclass, jint mi, jint entry) {
    if (!bus()) return toJ(e, "{\"ok\":false,\"fields\":[]}");
    g_en.stop = false; Coding c;
    bool ok = g_en.readCoding(*bus(), mi, entry, c);
    std::string o = "{\"ok\":" + std::string(ok ? "true" : "false") + ",\"raw\":" + q(hexStr(c.data)) + ",\"fields\":[";
    for (size_t i = 0; i < c.fields.size(); i++) { const CodingField &f = c.fields[i];
        if (i) o += ",";
        o += "{\"i\":" + std::to_string(i) + ",\"name\":" + q(f.name) + ",\"bits\":" + std::to_string(f.bits) +
             ",\"byte\":" + std::to_string(f.byte) + ",\"bit\":" + std::to_string(f.bit) + ",\"value\":" + std::to_string((long long)f.value) + (f.text ? ",\"text\":true,\"str\":" + q(f.str) : std::string()) + ",\"choices\":[";
        for (size_t k = 0; k < f.choices.size(); k++) o += (k ? "," : "") + std::string("{\"v\":") + std::to_string((long long)f.choices[k].first) + ",\"label\":" + q(f.choices[k].second) + "}";
        o += "]}"; }
    o += "]}"; return toJ(e, o);
}
// Writes the coding with fields changed: idx[k] -> vals[k]. The log shows each change, before / after, read-back.
JNIEXPORT jboolean JNICALL Java_com_opis_diag_Native_nativeCodingWrite(JNIEnv *e, jclass, jint mi, jint entry, jintArray idx, jlongArray vals, jobjectArray texts) {
    if (!bus()) return JNI_FALSE;
    jsize n = idx ? e->GetArrayLength(idx) : 0; std::vector<jint> ix(n); std::vector<jlong> vv(n);
    if (n) { e->GetIntArrayRegion(idx, 0, n, ix.data()); e->GetLongArrayRegion(vals, 0, n, vv.data()); }
    std::vector<std::pair<int, uint64_t>> ch; std::vector<std::pair<int, std::string>> tx;
    for (jsize k = 0; k < n; k++) {
        jstring t = texts && k < e->GetArrayLength(texts) ? (jstring)e->GetObjectArrayElement(texts, k) : nullptr;
        if (t) { tx.push_back({ix[k], jToStr(e, t)}); e->DeleteLocalRef(t); } else ch.push_back({ix[k], (uint64_t)vv[k]});
    }
    g_en.stop = false; return g_en.writeCoding(*bus(), mi, entry, ch, tx) ? JNI_TRUE : JNI_FALSE;
}
// VW security access (login) code for one unit, used when a write needs security access; code < 0 forgets it.
JNIEXPORT void JNICALL Java_com_opis_diag_Native_nativeSetLogin(JNIEnv *, jclass, jint mi, jint code) {
    if (code < 0) g_en.login.erase(mi); else g_en.login[mi] = (uint32_t)code;
}

// ---- online authorization (SFD) ------------------------------------------------------------------------------------
// The car side only: the app's token source (the user's own account at the manufacturer's service) signs the
// challenge; these functions read the unit's state, fetch the challenge and hand the returned token to the unit.
static std::string pvdJson(const Engine::PvdState &st) {
    const pk::Pvd &p = g_en.pack.pvd;
    std::string o = "{\"available\":" + std::string(p.ok ? "true" : "false") + ",\"read\":" + (st.read ? "true" : "false") + ",\"none\":" + (st.none ? "true" : "false") +
        ",\"mode\":" + std::to_string(st.mode) + ",\"type\":" + std::to_string(st.type) + ",\"role\":" + std::to_string(st.role) +
        ",\"text\":" + q(st.text) + ",\"requests\":[";
    bool f = true;
    for (auto &kv : p.req) { if (!f) o += ","; f = false; o += "{\"v\":" + std::to_string(kv.first) + ",\"label\":" + q(kv.second) + "}"; }
    return o + "]}";
}
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativePvdStatus(JNIEnv *e, jclass, jint mi) {
    if (!bus() || !g_en.pack.pvd.ok) return toJ(e, pvdJson(Engine::PvdState()));
    g_en.stop = false;
    return toJ(e, pvdJson(g_en.pvdStatus(*bus(), mi)));
}
// Challenge for the unit plus what the authorization service needs to know which unit it is for.
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativePvdChallenge(JNIEnv *e, jclass, jint mi, jint reqType) {
    std::string why; std::vector<uint8_t> ch;
    if (!bus()) return toJ(e, "{\"ok\":false,\"error\":\"not connected\"}");
    g_en.stop = false;
    std::map<std::string, std::string> id;
    if (mi >= 0 && mi < (int)g_en.pack.mods.size()) {
        const pk::Module &m = g_en.pack.mods[mi]; int proto = m.proto;
        if (g_en.connectModule(*bus(), m, proto) && proto != PROTO_KWP) {
            const std::pair<const char *, uint16_t> dids[] = {{"part", 0xF187}, {"software", 0xF189}, {"hardware", 0xF191}, {"serial", 0xF18C}};
            for (auto &d : dids) {
                std::vector<uint8_t> r;
                if (bus()->xfer({0x22, (uint8_t)(d.second >> 8), (uint8_t)d.second}, r, 1500) && r.size() > 3) {
                    std::string t; for (size_t k = 3; k < r.size(); k++) if (r[k] >= 0x20 && r[k] < 0x7F) t += (char)r[k];
                    while (!t.empty() && t.back() == ' ') t.pop_back();
                    id[d.first] = t;
                }
            }
        }
    }
    bool ok = g_en.pvdChallenge(*bus(), mi, reqType, ch, why);
    std::string addrHex;                         // VW diagnostic address as the workshop literature writes it: "17"
    if (mi >= 0 && mi < (int)g_en.pack.mods.size() && g_en.pack.mods[mi].addr >= 0) { char x[8]; snprintf(x, sizeof x, "%02X", g_en.pack.mods[mi].addr); addrHex = x; }
    std::string o = "{\"ok\":" + std::string(ok ? "true" : "false") + ",\"challenge\":" + q(ok ? hexStr(ch) : "") + ",\"error\":" + q(why) +
                    ",\"vin\":" + q(g_en.vin) + ",\"address\":" + q(addrHex) +
                    ",\"unit\":" + q(mi >= 0 && mi < (int)g_en.pack.mods.size() ? g_en.modName(g_en.pack.mods[mi]) : "") + ",\"request\":" + std::to_string(reqType);
    for (auto &kv : id) o += ",\"" + kv.first + "\":" + q(kv.second);
    return toJ(e, o + "}");
}
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativePvdUnlock(JNIEnv *e, jclass, jint mi, jstring tokenHex) {
    std::string t = jToStr(e, tokenHex), res; std::vector<uint8_t> tok; int hi = -1;
    for (char c : t) {
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) continue;
        if (hi < 0) hi = v; else { tok.push_back((uint8_t)(hi << 4 | v)); hi = -1; }
    }
    if (!bus()) return toJ(e, "{\"ok\":false,\"result\":\"not connected\"}");
    if (hi >= 0 || tok.empty()) return toJ(e, "{\"ok\":false,\"result\":\"the token is not complete hex bytes\"}");
    g_en.stop = false;
    bool ok = g_en.pvdUnlock(*bus(), mi, tok, res);
    cbLog(std::string(ok ? "[OK] online authorization: " : "[FAIL] online authorization: ") + res);
    return toJ(e, "{\"ok\":" + std::string(ok ? "true" : "false") + ",\"result\":" + q(res) + "}");
}
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativePvdLock(JNIEnv *e, jclass, jint mi) {
    std::string res;
    if (!bus()) return toJ(e, "{\"ok\":false,\"result\":\"not connected\"}");
    g_en.stop = false;
    bool ok = g_en.pvdLock(*bus(), mi, res);
    cbLog(std::string(ok ? "[OK] online authorization ended: " : "[FAIL] ending the online authorization: ") + res);
    return toJ(e, "{\"ok\":" + std::string(ok ? "true" : "false") + ",\"result\":" + q(res) + "}");
}

// Coding backup of the whole car (units from the last check, else all): the backup JSON, or "" if nothing was read.
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeBackupCoding(JNIEnv *e, jclass) {
    if (!bus() || !g_en.packOk) return toJ(e, "");
    g_en.stop = false; std::string j;
    return toJ(e, g_en.backupCoding(*bus(), j) > 0 ? j : std::string());
}
// One coding of a backup against the unit: {result: 0 same / 1 different or written / -1 could not, diff:[...], module}.
// write = put the backup back.
// A whole coding typed in for a coding entry of the open unit: compared with the unit (write false) or written.
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeCodingRaw(JNIEnv *e, jclass, jint mi, jint entry, jstring rawHex, jboolean write) {
    std::string t = jToStr(e, rawHex); std::vector<uint8_t> raw; int hi = -1;
    for (char c : t) {
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) continue;
        if (hi < 0) hi = v; else { raw.push_back((uint8_t)(hi << 4 | v)); hi = -1; }
    }
    if (!bus() || hi >= 0) return toJ(e, "{\"result\":-1,\"diff\":[]}");
    g_en.stop = false; std::vector<std::string> diff;
    int r = g_en.restoreCodingAt(*bus(), mi, entry, raw, write == JNI_TRUE, diff, "Coding: whole coding entered");
    std::string o = "{\"result\":" + std::to_string(r) + ",\"diff\":[";
    for (size_t i = 0; i < diff.size(); i++) o += (i ? "," : "") + q(diff[i]);
    return toJ(e, o + "]}");
}
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeRestoreCoding(JNIEnv *e, jclass, jstring module, jint addr, jstring entry, jstring rawHex, jboolean write) {
    std::string t = jToStr(e, rawHex); std::vector<uint8_t> raw; int hi = -1;
    for (char c : t) {
        int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) continue;
        if (hi < 0) hi = v; else { raw.push_back((uint8_t)(hi << 4 | v)); hi = -1; }
    }
    if (!bus()) return toJ(e, "{\"result\":-1,\"diff\":[],\"module\":-1}");
    g_en.stop = false; std::vector<std::string> diff;
    int mi = g_en.findModule(jToStr(e, module), addr);
    int r = g_en.restoreCoding(*bus(), mi, jToStr(e, entry), raw, write == JNI_TRUE, diff);
    std::string o = "{\"result\":" + std::to_string(r) + ",\"module\":" + std::to_string(mi) + ",\"diff\":[";
    for (size_t i = 0; i < diff.size(); i++) o += (i ? "," : "") + q(diff[i]);
    return toJ(e, o + "]}");
}

// ---- Generic OBD-II (public SAE J1979): the emission units, their status, codes, freeze frame and information.
static std::vector<opis::obd::Ecu> g_obd;
// A text for an OBD code from the engine unit's own fault list (P0301 = UDS 03 01 xx), "" if none.
static std::string obdCodeText(const std::string &code) { return g_en.obdCodeText(code); }
static std::string obdCodes(const std::vector<std::string> &cs) {
    std::string o = "["; for (size_t i = 0; i < cs.size(); i++) o += (i ? "," : "") + std::string("{\"code\":") + q(cs[i]) + ",\"text\":" + q(obdCodeText(cs[i])) + "}";
    return o + "]";
}
static std::string strs(const std::vector<std::string> &v) { std::string o = "["; for (size_t i = 0; i < v.size(); i++) o += (i ? "," : "") + q(v[i]); return o + "]"; }
static std::string obdJson();
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeObdRead(JNIEnv *e, jclass) {
    if (!bus()) return toJ(e, "{\"ecus\":[]}");
    g_obd = opis::obd::find(*bus(), g_en.obdDoip());
    for (auto &u : g_obd) opis::obd::readAll(*bus(), u);
    cbLog("OBD: " + std::to_string(g_obd.size()) + " emission unit" + (g_obd.size() == 1 ? "" : "s") + " answer");
    return toJ(e, obdJson());
}
// The emission part of the last whole-car check, without asking the car again (it becomes what the OBD screen shows).
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeObdScan(JNIEnv *e, jclass) { g_obd = g_en.scanObd; return toJ(e, obdJson()); }
static std::string obdJson() {
    std::string o = "{\"ecus\":[";
    for (size_t i = 0; i < g_obd.size(); i++) { auto &u = g_obd[i];
        char id[8]; snprintf(id, sizeof id, "%03X", u.rx);
        o += std::string(i ? "," : "") + "{\"i\":" + std::to_string(i) + ",\"id\":" + q(id) + ",\"name\":" + q(u.ecuName) +
             ",\"statusRead\":" + (u.statusRead ? "true" : "false") + ",\"mil\":" + (u.mil ? "true" : "false") +
             ",\"count\":" + std::to_string(u.dtcCount) + ",\"diesel\":" + (u.diesel ? "true" : "false") + ",\"monitors\":[";
        for (size_t k = 0; k < u.monitors.size(); k++) o += (k ? "," : "") + std::string("{\"name\":") + q(u.monitors[k].name) + ",\"complete\":" + (u.monitors[k].complete ? "true" : "false") + "}";
        o += "],\"stored\":" + obdCodes(u.stored) + ",\"pending\":" + obdCodes(u.pending) + ",\"permanent\":" + obdCodes(u.permanent) +
             ",\"vin\":" + q(u.vin) + ",\"calId\":" + strs(u.calId) + ",\"cvn\":" + strs(u.cvn) + ",\"freezeDtc\":" + q(u.freezeDtc) + ",\"freeze\":[";
        for (size_t k = 0; k < u.freeze.size(); k++) o += (k ? "," : "") + std::string("{\"name\":") + q(u.freeze[k].first) + ",\"value\":" + q(u.freeze[k].second) + "}";
        o += "],\"pids\":["; bool f = true;
        for (uint8_t p : u.supported) { const auto *d = opis::obd::pidOf(p); if (!d) continue;
            o += std::string(f ? "" : ",") + "{\"id\":" + std::to_string(p) + ",\"name\":" + q(d->name) + ",\"unit\":" + q(d->unit) + "}"; f = false; }
        o += "]}";
    }
    return o + "]}";
}
// Live values of one emission unit: [{id, value, text}] for those that answered.
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeObdLive(JNIEnv *e, jclass, jint ecu, jintArray sel) {
    if (!bus() || ecu < 0 || ecu >= (jint)g_obd.size()) return toJ(e, "[]");
    jsize n = sel ? e->GetArrayLength(sel) : 0; std::vector<jint> ps(n); if (n) e->GetIntArrayRegion(sel, 0, n, ps.data());
    std::string o = "["; bool f = true;
    for (jint p : ps) { double v; if (!opis::obd::live(*bus(), g_obd[ecu], (uint8_t)p, v)) continue;
        const auto *d = opis::obd::pidOf((uint8_t)p);
        o += std::string(f ? "" : ",") + "{\"id\":" + std::to_string(p) + ",\"value\":" + std::to_string(v) + ",\"text\":" + q(opis::obd::fmt(v, d->unit)) + "}"; f = false; }
    return toJ(e, o + "]");
}
// Mode 04 to every emission unit found: the number that confirmed.
JNIEXPORT jint JNICALL Java_com_opis_diag_Native_nativeObdClear(JNIEnv *, jclass) {
    if (!bus()) return 0;
    int n = opis::obd::clear(*bus(), g_obd);
    cbLog("OBD: emission fault memory cleared in " + std::to_string(n) + " unit" + (n == 1 ? "" : "s"));
    return n;
}

// Guided jobs: title, the safety / conditions note, the units they use and how many values the user chooses.
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeJobs(JNIEnv *e, jclass) {
    std::string o = "["; bool first = true;
    for (auto &j : g_en.pack.jobs) {
        std::string units; int asks = 0;
        for (auto &st : j.steps) {
            asks += Engine::askCount(st);
            if (st.mod < 0 || st.mod >= (int)g_en.pack.mods.size()) continue;
            std::string n = g_en.modName(g_en.pack.mods[st.mod]);
            if (units.find(n) == std::string::npos) units += (units.empty() ? "" : " · ") + n;
        }
        if (!first) o += ","; first = false;
        o += "{\"id\":" + q(j.id) + ",\"title\":" + q(j.title) + ",\"note\":" + q(g_en.jobNote(j)) + ",\"desc\":" + q(j.desc) +
             ",\"units\":" + q(units) + ",\"asks\":" + std::to_string(asks) + ",\"steps\":" + std::to_string(j.steps.size());
        // a setting (coding read): the app opens the unit's coding at it instead of running anything
        if (j.steps.size() == 1 && j.steps[0].mod >= 0 && j.steps[0].mod < (int)g_en.pack.mods.size()) {
            const pk::Module &m = g_en.pack.mods[j.steps[0].mod];
            if (j.steps[0].svc >= 0 && j.steps[0].svc < (int)m.svc.size() && m.svc[j.steps[0].svc].cls == "C")
                o += ",\"openMod\":" + std::to_string(j.steps[0].mod) + ",\"openName\":" + q(g_en.pack.S(m.svc[j.steps[0].svc].name));
        }
        o += "}";
    }
    return toJ(e, o + "]");
}
// The values a job asks the user for, in step order.
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeJobInputs(JNIEnv *e, jclass, jstring id) {
    std::string jid = jToStr(e, id);
    const pk::Job *j0 = g_en.findJob(jid); if (!j0) return toJ(e, "[]");
    g_en.stop = false; g_jobUse[jid] = g_en.resolveJob(bus(), *j0);
    const pk::Job *j = &g_jobUse[jid];
    std::string o = "["; bool first = true;
    for (auto &st : j->steps) {
        if (st.mod < 0 || st.mod >= (int)g_en.pack.mods.size()) continue;
        const pk::Module &m = g_en.pack.mods[st.mod]; if (st.svc < 0 || st.svc >= (int)m.svc.size()) continue;
        std::vector<std::pair<int, int>> in; g_en.pack.inputsOf(m.svc[st.svc], in);
        for (size_t k = 0; k < st.kind.size() && k < in.size(); k++) if (st.kind[k] == pk::IN_ASK) {
            if (!first) o += ","; first = false; o += inputJson(g_en.pack, in[k].first, in[k].second);
        }
    }
    return toJ(e, o + "]");
}
// Run a job; the chosen values (in the order nativeJobInputs listed them) are split over the steps that ask.
JNIEXPORT jboolean JNICALL Java_com_opis_diag_Native_nativeRunJob(JNIEnv *e, jclass, jstring id, jdoubleArray nums, jobjectArray texts) {
    if (!bus()) return JNI_FALSE;
    std::string jid = jToStr(e, id);
    const pk::Job *j = g_en.findJob(jid); if (!j) return JNI_FALSE;
    auto use = g_jobUse.find(jid); if (use != g_jobUse.end()) j = &use->second;
    jsize n = nums ? e->GetArrayLength(nums) : 0;
    std::vector<jdouble> v(n); if (n) e->GetDoubleArrayRegion(nums, 0, n, v.data());
    std::vector<pk::Inputs> asked; jsize k = 0;
    for (auto &st : j->steps) {
        pk::Inputs in;
        for (int a = 0; a < Engine::askCount(st) && k < n; a++, k++) {
            std::string t;
            if (texts && k < e->GetArrayLength(texts)) { jstring js = (jstring)e->GetObjectArrayElement(texts, k); t = jToStr(e, js); if (js) e->DeleteLocalRef(js); }
            in.add((double)v[k], t);
        }
        asked.push_back(in);
    }
    g_en.stop = false; return g_en.runJob(*bus(), *j, asked) ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeVin(JNIEnv *e, jclass) { return toJ(e, g_en.vin); }
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeReportHtml(JNIEnv *e, jclass) { return toJ(e, g_en.lastHtml); }
JNIEXPORT void JNICALL Java_com_opis_diag_Native_nativeSetRedactVin(JNIEnv *, jclass, jboolean on) { g_en.redactVin = on; }

// Session record / replay (same trace format as the desktop app).
JNIEXPORT jboolean JNICALL Java_com_opis_diag_Native_nativeStartRecord(JNIEnv *e, jclass, jstring path) {
    if (!bus()) return JNI_FALSE;
    if (g_recording) { g_rec.close(); g_recording = false; }
    if (!g_rec.open(jToStr(e, path))) return JNI_FALSE;
    g_rec.attach(*bus()); g_recording = true; return JNI_TRUE;
}
JNIEXPORT void JNICALL Java_com_opis_diag_Native_nativeStopRecord(JNIEnv *, jclass) {
    if (g_recording) { g_rec.close(); g_recording = false; if (bus()) bus()->tap = nullptr; }
}
// Play back a recorded session as if the car were connected. Returns "" if the file is not a recording, else the
// vehicle found in it as JSON {vin,packId,title} ("{}" when the recording has no VIN answer).
JNIEXPORT jstring JNICALL Java_com_opis_diag_Native_nativeReplay(JNIEnv *e, jclass, jstring path) {
    ReplayBus *rb = new ReplayBus();
    if (!rb->load(jToStr(e, path)) || !rb->open()) { delete rb; return toJ(e, ""); }
    dropBuses();
    g_replay.reset(rb);
    std::string how; int k = g_en.detectVehicle(*g_replay, g_packs, how); cbLog(how);
    if (k < 0 || k >= (int)g_packs.size()) return toJ(e, "{}");
    g_jobUse.clear(); std::string err; g_en.loadPack(g_packs[k].path, err);
    return toJ(e, "{\"vin\":" + q(g_en.vin) + ",\"packId\":" + q(g_packs[k].id) + ",\"title\":" + q(g_packs[k].title) + "}");
}

} // extern "C"
