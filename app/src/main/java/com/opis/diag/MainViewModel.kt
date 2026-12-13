package com.opis.diag

import android.app.Application
import android.content.Context
import android.hardware.usb.UsbDevice
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import com.opis.diag.data.*
import com.opis.diag.usb.Op2Usb
import com.opis.diag.usb.StreamLink
import com.opis.diag.usb.UsbElmLink
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import java.io.File
import java.util.concurrent.Executors

enum class Link { None, Adapter, Replay, Demo }

/** Which kind of adapter is used (remembered). */
enum class AdapterKind { OpenPort, ElmBluetooth, ElmWifi, ElmUsb, Doip }

/** The adapter settings: kind, the Bluetooth ELM, the Wi-Fi ELM's address. */
data class AdapterPrefs(val kind: AdapterKind = AdapterKind.OpenPort, val btAddress: String = "", val btName: String = "",
                        val wifiHost: String = "192.168.0.10", val wifiPort: Int = 35000,
                        /** "vLinker" was chosen (Vgate, an ELM327-compatible on an STN chip): same link, its own name. */
                        val vlinker: Boolean = false,
                        /** The chosen Bluetooth adapter is a Bluetooth LE one (GATT, no pairing). */
                        val btLe: Boolean = false,
                        /** DoIP: the car's address on the Ethernet (blank: search for it). */
                        val doipHost: String = "")

/** The user's own authorization service for SFD tokens: an HTTPS address and the key of their account there. */
data class SfdService(val url: String = "", val key: String = "") { val set get() = url.startsWith("https://") }

data class UiState(
    val noCar: Boolean = false,                        // adapter answers but sees no vehicle bus
    val dataReady: Boolean = false,
    val keyCount: Int = 0,
    val packs: List<PackInfo> = emptyList(),
    val link: Link = Link.None,
    val connecting: Boolean = false,
    val connectError: String? = null,
    val adapterName: String = "",
    val adapter: AdapterPrefs = AdapterPrefs(),
    val busy: Boolean = false,
    val status: String = "",
    val vehicle: Vehicle? = null,
    val modules: List<ModuleRef> = emptyList(),
    /** Last full check, by module index. */
    val scan: Map<Int, UnitScan> = emptyMap(),
    val scanAt: Long = 0,
    val jobs: List<Job> = emptyList(),
    val log: List<String> = emptyList(),
    /** Output of the last function or job that ran. */
    val out: List<String> = emptyList(),
    val running: String? = null,
    val runOk: Boolean? = null,
    val live: Map<String, Float> = emptyMap(),
    val liveHistory: Map<String, List<Float>> = emptyMap(),
    val liveOn: Boolean = false,
    val liveRefused: Int = 0,              // live requests the unit turned down since Start (no values yet)
    val recording: Boolean = false,
    val reportHtml: String = "",
    val redactVin: Boolean = false,
    // the control unit that is open
    val unitIndex: Int = -1,
    val unit: UnitScan? = null,
    val unitRead: Boolean = false,
    val functions: List<Fn> = emptyList(),
    val values: Map<Int, ReadResult> = emptyMap(),   // current values read for the Info / Coding lists, by function
    val logins: Map<Int, Int> = emptyMap(),          // VW security access (login) codes entered, by unit
    // online authorization (SFD) of the open unit: its state, the last challenge (JSON for the token source), the outcome
    val pvd: PvdStatus? = null,
    // coding backups: saved files, and the last comparison with the car ("unit|coding" -> result)
    val backups: List<Backup> = emptyList(),
    // generic OBD-II: the emission units (null = not read yet) and their live values (pid -> text)
    val obd: List<ObdEcu>? = null,
    /** The units the last check could not ask with this adapter (why, names). */
    val skipped: Pair<String, List<String>> = "" to emptyList(),
    val obdLive: Map<Int, String> = emptyMap(),
    val obdLiveOn: Boolean = false,
    val backupCompare: Map<String, BackupCompare> = emptyMap(),
    val pvdChallenge: String = "",
    val pvdResult: String = "",
    val pvdOk: Boolean? = null,
    val sfdService: SfdService = SfdService(),
    val notice: String? = null,
)

class MainViewModel(app: Application) : AndroidViewModel(app) {
    /** Screen stack of the app; kept here so a rotation or theme change does not send the user back to Home. */
    val stack = androidx.compose.runtime.mutableStateListOf<Route>(Route.Home)

    val usb = Op2Usb(app)
    /** All native calls run here, one after the other (the engine is single-threaded). */
    private val worker = Executors.newSingleThreadExecutor { r -> Thread(r, "opis-native") }.asCoroutineDispatcher()
    private val prefs = app.getSharedPreferences("opis", Context.MODE_PRIVATE)
    private val _ui = MutableStateFlow(UiState(adapter = loadAdapterPrefs(), redactVin = prefs.getBoolean("redact_vin", false),
        sfdService = SfdService(prefs.getString("sfd_url", "") ?: "", prefs.getString("sfd_key", "") ?: "")))
    val ui = _ui.asStateFlow()

    private val csvRows = mutableListOf<String>()
    @Volatile private var logFile: File? = null
    @Volatile private var elmLink: StreamLink? = null

    private val callbacks = NativeCallbacks(
        log = { line -> appendLog(line) },
        out = { line -> appendLog(line); _ui.update { it.copy(out = (it.out + line).takeLast(300)) } },
        live = { _, values, names ->
            if (values.isNotEmpty()) {
                val row = StringBuilder(System.currentTimeMillis().toString())
                _ui.update { st ->
                    val m = st.live.toMutableMap(); val h = st.liveHistory.toMutableMap()
                    for (i in values.indices) {
                        val name = names.getOrElse(i) { "#$i" }
                        m[name] = values[i]; h[name] = ((h[name] ?: emptyList()) + values[i]).takeLast(120)
                        row.append(',').append(values[i])
                    }
                    st.copy(live = m, liveHistory = h)
                }
                synchronized(csvRows) { csvRows.add(row.toString()) }
            }
        },
    )

    init {
        Native.nativeRegister(usb, callbacks)
        if (_ui.value.redactVin) Native.nativeSetRedactVin(true)
        refreshData()
    }

    // ---- files ---------------------------------------------------------------------------------------------------
    /** the launch logo is shown once per app start, not again on rotation or theme change */
    var launchLogoShown = false

    private fun dataDir(): File = File(getApplication<Application>().getExternalFilesDir(null), "data").apply { mkdirs() }
    private fun keyFile(): File = File(dataDir(), "opis.keys")
    fun reportsDir(): File = File(getApplication<Application>().getExternalFilesDir(null), "reports").apply { mkdirs() }
    fun sessionFiles(): List<File> = reportsDir().listFiles()?.filter { it.isFile }?.sortedByDescending { it.lastModified() } ?: emptyList()
    private fun stamp() = java.text.SimpleDateFormat("yyyyMMdd_HHmmss", java.util.Locale.US).format(java.util.Date())

    fun refreshData() = viewModelScope.launch(worker) {
        val packFiles = dataDir().listFiles { f -> f.name.endsWith(".json") }?.map { it.absolutePath } ?: emptyList()
        val packsJson = Native.nativeSetup(packFiles.joinToString("\n"), if (keyFile().exists()) keyFile().absolutePath else "", reportsDir().absolutePath)
        val packs = Parse.packs(packsJson).sortedBy { it.title }
        _ui.update { it.copy(dataReady = packs.isNotEmpty(), packs = packs, keyCount = Native.nativeKeyCount()) }
    }

    private val earlyLog = mutableListOf<String>()        // lines before the session file exists (adapter bring-up)
    private fun appendLog(line: String) {
        val f = logFile
        if (f != null) runCatching { synchronized(f) { f.appendText(line + "\n") } } else synchronized(earlyLog) { earlyLog += line; if (earlyLog.size > 200) earlyLog.removeAt(0) }
        _ui.update { val refused = it.liveOn && it.live.isEmpty() && (line.startsWith("[REFUSED]") || line.startsWith("[NO ANSWER]") || line.contains("no answer"))
            it.copy(log = (it.log + line).takeLast(500), liveRefused = it.liveRefused + if (refused) 1 else 0) }
    }
    fun notice(msg: String) = _ui.update { it.copy(notice = msg) }
    fun clearNotice() = _ui.update { it.copy(notice = null) }

    // ---- adapter -------------------------------------------------------------------------------------------------
    private fun loadAdapterPrefs() = AdapterPrefs(
        kind = runCatching { AdapterKind.valueOf(prefs.getString("adapter_kind", "OpenPort")!!) }.getOrDefault(AdapterKind.OpenPort),
        btAddress = prefs.getString("elm_bt_addr", "") ?: "", btName = prefs.getString("elm_bt_name", "") ?: "",
        wifiHost = prefs.getString("elm_wifi_host", "192.168.0.10") ?: "192.168.0.10", wifiPort = prefs.getInt("elm_wifi_port", 35000),
        vlinker = prefs.getBoolean("elm_vlinker", false), btLe = prefs.getBoolean("elm_bt_le", false),
        doipHost = prefs.getString("doip_host", "") ?: "")
    fun setAdapter(a: AdapterPrefs) {
        prefs.edit().putString("adapter_kind", a.kind.name).putString("elm_bt_addr", a.btAddress).putString("elm_bt_name", a.btName)
            .putString("elm_wifi_host", a.wifiHost).putInt("elm_wifi_port", a.wifiPort).putBoolean("elm_vlinker", a.vlinker)
            .putBoolean("elm_bt_le", a.btLe).putString("doip_host", a.doipHost).apply()
        _ui.update { it.copy(adapter = a) }
    }
    fun connectFailed(msg: String) = _ui.update { it.copy(connectError = msg) }
    fun clearConnectError() = _ui.update { it.copy(connectError = null) }

    /** Tactrix OpenPort 2.0 over USB. */
    fun connect(device: UsbDevice) {
        if (_ui.value.busy) return
        _ui.update { it.copy(busy = true, connecting = true, connectError = null, status = "Connecting…") }
        viewModelScope.launch(worker) {
            runCatching {
                when {
                    !usb.open(device) -> connectFailed("The phone could not open the adapter. Unplug it, plug it back in and try again.")
                    !Native.nativeConnect() -> { usb.close(); connectFailed("The OpenPort 2.0 did not answer. Unplug it, plug it back in and try again.") }
                    else -> afterConnect("OpenPort 2.0 · USB", "openport")
                }
            }.onFailure { e -> appendLog("[app] ${e.message}"); connectFailed("Could not connect: ${e.message ?: "unknown error"}") }
            _ui.update { it.copy(busy = false, connecting = false) }
        }
    }

    /** ELM327 / vLinker over [link] (USB-serial, Bluetooth, Bluetooth LE or Wi-Fi). Opening blocks, so it runs on the worker. */
    fun connectElm(link: StreamLink) {
        if (_ui.value.busy) return
        _ui.update { it.copy(busy = true, connecting = true, connectError = null, status = "Connecting…") }
        viewModelScope.launch(worker) {
            runCatching {
                var ver: String
                while (true) {                                   // a USB adapter may need another baud rate
                    val err = link.open()
                    if (err != null) { connectFailed(err); return@runCatching }
                    Native.nativeSetLink(link)
                    (link as? UsbElmLink)?.let { appendLog("[ELM] trying ${it.setting}") }
                    ver = Native.nativeConnectElm()
                    if (ver.isNotEmpty() || !link.retryNext()) break
                    Native.nativeSetLink(null)
                }
                if (ver.isEmpty()) {
                    link.close(); Native.nativeSetLink(null)
                    (link as? UsbElmLink)?.rawProbe { appendLog(it) }
                    connectFailed("The adapter is connected but did not answer. Unplug it from the car, plug it back in and try again.")
                } else {
                    elmLink = link
                    link.onLost = { if (elmLink === link) { disconnect(); notice("Adapter connection lost") } }
                    val nm = if (_ui.value.adapter.vlinker || link.label.startsWith("vLinker")) "vLinker" else ver
                    afterConnect(nm + " · " + link.label.substringAfterLast(" · "), "elm327")
                }
            }.onFailure { appendLog("[app] ${it.message}"); connectFailed(it.message ?: "Could not connect") }
            _ui.update { it.copy(busy = false, connecting = false) }
        }
    }

    /** DoIP over Ethernet: find the car (or use the address given), open diagnostics at its gateway. */
    fun connectDoip(link: com.opis.diag.usb.DoipLink) {
        if (_ui.value.busy) return
        _ui.update { it.copy(busy = true, connecting = true, connectError = null, status = "Connecting…") }
        viewModelScope.launch(worker) {
            runCatching {
                val err = link.open()
                if (err != null) { connectFailed(err); return@runCatching }
                Native.nativeSetLink(link)
                appendLog("[DoIP] car at ${link.address}" + if (link.vin.isNotEmpty()) " (VIN ${link.vin})" else "")
                val gw = Native.nativeConnectDoip(0x0E80)
                if (gw.isEmpty()) {
                    link.close(); Native.nativeSetLink(null)
                    connectFailed("The car did not open diagnostics over Ethernet. Ignition on? The session log has the car's answer.")
                } else {
                    elmLink = link
                    link.onLost = { if (elmLink === link) { disconnect(); notice("Connection to the car lost") } }
                    afterConnect("Ethernet (DoIP) · gateway $gw", "doip")
                }
            }.onFailure { appendLog("[app] ${it.message}"); connectFailed(it.message ?: "Could not connect") }
            _ui.update { it.copy(busy = false, connecting = false) }
        }
    }

    /** Runs on the worker: session files, then find the car from its VIN. */
    private fun afterConnect(name: String, kind: String) {
        startSession(kind)
        _ui.update { it.copy(link = Link.Adapter, adapterName = name, status = "Reading the VIN…", scan = emptyMap(), scanAt = 0) }
        detectCar()
    }

    /** Runs on the worker: read the VIN and load the car's data. */
    private fun detectCar() {
        _ui.update { it.copy(status = "Reading the VIN…", noCar = false) }
        val v = Parse.vehicle(Native.nativeDetect())
        if (v != null) { _ui.update { it.copy(vehicle = v, status = v.title, noCar = false) }; loadVehicle() }
        else if (Native.nativeNoBus()) _ui.update { it.copy(noCar = true, status = "Adapter OK — no car on the diagnostic socket") }
        else _ui.update { it.copy(noCar = false, status = "Connected — choose your vehicle") }
    }

    /** The adapter is connected but no car was found (e.g. it was not plugged in yet): try again. */
    fun readCarAgain() {
        if (_ui.value.busy || _ui.value.link == Link.None) return
        _ui.update { it.copy(busy = true) }
        viewModelScope.launch(worker) { runCatching { detectCar() }.onFailure { appendLog("[app] ${it.message}") }; _ui.update { it.copy(busy = false) } }
    }

    private fun startSession(kind: String) {
        val ts = stamp()
        val early = synchronized(earlyLog) { earlyLog.joinToString("") { it + "\n" }.also { earlyLog.clear() } }
        logFile = File(reportsDir(), "OPIS_log_$ts.txt").also { runCatching { it.writeText("OPIS session $ts ($kind)\n" + early) } }
        val rec = Native.nativeStartRecord(File(reportsDir(), "OPIS_trace_$ts.ptrace").absolutePath)
        _ui.update { it.copy(recording = rec) }
    }

    private fun loadVehicle() {
        val mods = Parse.modules(Native.nativeModules())
        val jobs = Parse.jobs(Native.nativeJobs())
        _ui.update { it.copy(modules = mods, jobs = jobs) }
    }

    /** Choose the vehicle line by hand (no VIN, or for browsing without a car). */
    fun pickVehicle(p: PackInfo) = io("Loading ${p.title}…") {
        if (Native.nativeLoadPack(p.path)) {
            _ui.update { it.copy(vehicle = Vehicle(Native.nativeVin(), p.id, p.title), scan = emptyMap(), scanAt = 0, status = p.title) }
            loadVehicle()
        } else notice("Could not load ${p.title}")
    }

    /** The made-up demo data that ships with the app (assets/demo), copied where the native side can read it. */
    private fun demoPack(): File {
        val f = File(getApplication<Application>().filesDir, "demo/DEMO.json"); f.parentFile?.mkdirs()
        getApplication<Application>().assets.open("demo/DEMO.json").use { inp -> f.outputStream().use { inp.copyTo(it) } }
        return f
    }

    /** Demo mode: the simulated car of the engine tests answers with the demo data; nothing is sent anywhere. */
    fun useDemo() {
        if (_ui.value.busy) return
        _ui.update { it.copy(busy = true, connecting = true, connectError = null, status = "Starting demo mode…") }
        viewModelScope.launch(worker) {
            val v = Parse.vehicle(Native.nativeUseSimulator(demoPack().absolutePath))
            _ui.update { it.copy(link = Link.Demo, adapterName = "Demo car", scan = emptyMap(), scanAt = 0) }
            if (v != null) { _ui.update { it.copy(vehicle = v, status = "Demo mode") }; loadVehicle() }
            else _ui.update { it.copy(status = "Demo mode could not start") }
            _ui.update { it.copy(busy = false, connecting = false) }
        }
    }

    fun disconnect() {
        Native.nativeStop()
        viewModelScope.launch(worker) {
            Native.nativeDisconnect(); usb.close(); logFile = null
            elmLink?.close(); elmLink = null; Native.nativeSetLink(null)
            _ui.update { it.copy(link = Link.None, recording = false, liveOn = false, status = "", adapterName = "", noCar = false, obd = null, obdLiveOn = false) }
        }
    }

    fun replay(file: File) = io("Loading the recording…") {
        val r = Native.nativeReplay(file.absolutePath)
        if (r.isEmpty()) { notice("That file is not an OPIS recording"); return@io }
        val v = Parse.vehicle(r)
        _ui.update { it.copy(link = Link.Replay, adapterName = "Recording", status = "Playing back ${file.name}",
            vehicle = v ?: it.vehicle, scan = emptyMap(), scanAt = 0) }
        if (v != null) loadVehicle()
    }

    // ---- whole-car check -----------------------------------------------------------------------------------------
    fun check() = io("Checking every control unit…") {
        val res = Parse.scan(Native.nativeScan())
        _ui.update { it.copy(scan = res.filter { u -> u.mod >= 0 }.associateBy { u -> u.mod }, scanAt = System.currentTimeMillis(),
            reportHtml = Native.nativeReportHtml(), status = "${res.count { u -> u.present }} control units answered",
            obd = ObdEcu.parseAll(Native.nativeObdScan()), obdLive = emptyMap(), skipped = skippedUnits()) }
    }
    private fun skippedUnits(): Pair<String, List<String>> = runCatching {
        val o = org.json.JSONObject(Native.nativeScanSkipped()); val a = o.getJSONArray("units")
        o.getString("why") to (0 until a.length()).map { a.getString(it) }
    }.getOrDefault("" to emptyList())
    fun clearAll() = io("Clearing all fault memories…") {
        Native.nativeClearAll()
        val res = Parse.scan(Native.nativeScan())
        _ui.update { it.copy(scan = res.filter { u -> u.mod >= 0 }.associateBy { u -> u.mod }, scanAt = System.currentTimeMillis(),
            reportHtml = Native.nativeReportHtml(), obd = ObdEcu.parseAll(Native.nativeObdScan()), obdLive = emptyMap()) }
    }

    // ---- one control unit ----------------------------------------------------------------------------------------
    fun openUnit(i: Int) {
        _ui.update { it.copy(unitIndex = i, unit = it.scan[i], unitRead = it.scan.containsKey(i), functions = emptyList(), values = emptyMap(), out = emptyList(),
            running = null, runOk = null, live = emptyMap(), liveHistory = emptyMap(), pvd = null, pvdChallenge = "", pvdResult = "", pvdOk = null) }
        viewModelScope.launch(worker) { _ui.update { it.copy(functions = Parse.functions(Native.nativeFunctions(i, ""))) } }
    }
    fun readUnit() { val i = _ui.value.unitIndex; if (i < 0) return
        io("Reading…") {
            val u = Parse.unitOne(Native.nativeUnit(i))
            _ui.update { st -> st.copy(unit = u, unitRead = true, scan = if (u != null && u.present) st.scan + (i to u) else st.scan) }
        }
    }
    fun clearUnit() { val i = _ui.value.unitIndex; if (i < 0) return
        io("Clearing…") {
            val ok = Native.nativeClearUnit(i)
            val u = Parse.unitOne(Native.nativeUnit(i))
            _ui.update { st -> st.copy(unit = u, unitRead = true, scan = if (u != null && u.present) st.scan + (i to u) else st.scan,
                notice = if (ok) "Fault memory cleared" else "Could not clear the fault memory") }
        }
    }
    /** What a function asks for (on the worker); [then] gets the inputs on the main thread. */
    /** Long coding, field by field: reads it from the open unit. */
    fun readCoding(entry: Int, then: (CodingData) -> Unit) { val i = _ui.value.unitIndex
        io("Reading coding…") { val c = Parse.coding(Native.nativeCodingRead(i, entry)); viewModelScope.launch { then(c) } }
    }
    /** Writes the coding with the changed fields only; the run card shows each change and the read-back. */
    fun writeCoding(entry: Int, name: String, changes: Map<Int, Long>, reread: Int, texts: Map<Int, String> = emptyMap()) { val i = _ui.value.unitIndex
        _ui.update { it.copy(out = emptyList(), running = name, runOk = null) }
        io("Writing coding…") {
            val keys = (changes.keys + texts.keys).toIntArray()
            val vals = LongArray(keys.size) { changes[keys[it]] ?: 0L }
            val strs = Array(keys.size) { texts[keys[it]] }
            val ok = Native.nativeCodingWrite(i, entry, keys, vals, strs); _ui.update { it.copy(runOk = ok) }
            if (reread >= 0) { val r = Parse.reads(Native.nativeReadValues(i, intArrayOf(reread)))
                _ui.update { s -> s.copy(values = s.values + r.associateBy { it.index }) } }
        }
    }
    /** A whole coding typed in: what it would change in the unit (nothing is written). */
    fun codingRawCheck(entry: Int, hex: String, then: (BackupCompare) -> Unit) { val i = _ui.value.unitIndex
        io("Comparing with the unit…") {
            val j = org.json.JSONObject(Native.nativeCodingRaw(i, entry, hex, false)); val d = j.optJSONArray("diff")
            val r = BackupCompare(j.optInt("result", -1), (0 until (d?.length() ?: 0)).map { d!!.getString(it) })
            viewModelScope.launch { then(r) }
        }
    }
    fun codingRawWrite(entry: Int, name: String, hex: String, reread: Int) { val i = _ui.value.unitIndex
        _ui.update { it.copy(out = emptyList(), running = name, runOk = null) }
        io("Writing coding…") {
            val r = org.json.JSONObject(Native.nativeCodingRaw(i, entry, hex, true)).optInt("result", -1)
            _ui.update { it.copy(runOk = r >= 0) }
            if (reread >= 0) { val rr = Parse.reads(Native.nativeReadValues(i, intArrayOf(reread)))
                _ui.update { s -> s.copy(values = s.values + rr.associateBy { it.index }) } }
        }
    }
    // ---- Generic OBD-II
    fun obdRead() { _ui.update { it.copy(obdLiveOn = false) }
        io("Reading OBD…") { val e = ObdEcu.parseAll(Native.nativeObdRead()); _ui.update { it.copy(obd = e, obdLive = emptyMap()) } } }
    fun obdClear() { io("Clearing…") { val n = Native.nativeObdClear()
        notice(if (n > 0) "Emission fault memory cleared" else "No unit confirmed the clear")
        val e = ObdEcu.parseAll(Native.nativeObdRead()); _ui.update { it.copy(obd = e) } } }
    /** Polls the chosen PIDs of one unit until obdStop. */
    fun obdLive(ecu: Int, pids: List<Int>) {
        if (_ui.value.busy || pids.isEmpty()) return
        _ui.update { it.copy(obdLiveOn = true, busy = true, status = "OBD live") }
        viewModelScope.launch(worker) {
            while (_ui.value.obdLiveOn) {
                val a = runCatching { org.json.JSONArray(Native.nativeObdLive(ecu, pids.toIntArray())) }.getOrNull() ?: break
                val m = (0 until a.length()).associate { a.getJSONObject(it).let { o -> o.getInt("id") to o.getString("text") } }
                _ui.update { it.copy(obdLive = it.obdLive + m) }
                if (m.isEmpty()) break
            }
            _ui.update { it.copy(busy = false, obdLiveOn = false) }
        }
    }
    fun obdStop() = _ui.update { it.copy(obdLiveOn = false) }

    // ---- Coding backups (reports/backups, shareable)
    fun backupsDir(): File = File(reportsDir(), "backups").apply { mkdirs() }
    fun loadBackups() { viewModelScope.launch(worker) {
        val list = backupsDir().listFiles { f -> f.name.endsWith(".json") }.orEmpty().mapNotNull { Backup.read(it) }.sortedByDescending { it.at }
        _ui.update { it.copy(backups = list) } } }
    /** Reads every editable coding of the units that answer and saves it as one backup file. */
    fun backupNow() {
        _ui.update { it.copy(out = emptyList(), running = "Coding backup", runOk = null) }
        io("Backing up the coding…") {
            val j = Native.nativeBackupCoding()
            if (j.isEmpty()) { _ui.update { it.copy(runOk = false) }; return@io }
            val now = System.currentTimeMillis()
            val o = org.json.JSONObject(j).put("at", now)
            val name = (o.optString("vin").ifBlank { o.optString("pack").ifBlank { "car" } }) + "_" +
                java.text.SimpleDateFormat("yyyyMMdd-HHmmss", java.util.Locale.US).format(java.util.Date(now)) + ".json"
            File(backupsDir(), name).writeText(o.toString(1))
            appendLog("Backup saved: $name")
            _ui.update { it.copy(runOk = true) }
            loadBackups()
        }
    }
    fun deleteBackup(b: Backup) { b.file.delete(); _ui.update { it.copy(backupCompare = emptyMap()) }; loadBackups() }
    private fun compareOne(u: BackupUnit, c: BackupCoding, write: Boolean): BackupCompare {
        val j = org.json.JSONObject(Native.nativeRestoreCoding(u.module, u.addr, c.name, c.raw, write))
        val d = j.optJSONArray("diff"); return BackupCompare(j.optInt("result", -1), (0 until (d?.length() ?: 0)).map { d!!.getString(it) })
    }
    /** Reads every coding of the backup from the car and marks what changed since. */
    fun compareBackup(b: Backup) {
        _ui.update { it.copy(backupCompare = emptyMap()) }
        io("Comparing with the car…") {
            for (u in b.units) for (c in u.codings) {
                val r = compareOne(u, c, false)
                _ui.update { it.copy(backupCompare = it.backupCompare + ("${u.module}|${c.name}" to r)) }
            }
        }
    }
    /** Writes one coding back as the backup has it, then compares it again. */
    fun restoreBackup(u: BackupUnit, c: BackupCoding) {
        _ui.update { it.copy(out = emptyList(), running = "Coding back: ${c.name}", runOk = null) }
        io("Writing coding…") {
            val w = compareOne(u, c, true)
            val after = if (w.result >= 0) compareOne(u, c, false) else w
            _ui.update { it.copy(runOk = w.result >= 0 && after.result == 0, backupCompare = it.backupCompare + ("${u.module}|${c.name}" to after)) }
        }
    }
    fun loadInputs(entry: Int, then: (List<InputDef>) -> Unit) { val i = _ui.value.unitIndex
        viewModelScope.launch(worker) { val ins = Parse.inputs(Native.nativeInputs(i, entry))
            viewModelScope.launch { then(ins) } }
    }
    /** reread: a read function to refresh afterwards (the value a write just changed). */
    fun runFunction(entry: Int, name: String, nums: DoubleArray? = null, texts: Array<String>? = null, reread: Int = -1) { val i = _ui.value.unitIndex
        _ui.update { it.copy(out = emptyList(), running = name, runOk = null) }
        io("Running $name…") {
            val ok = Native.nativeRun(i, entry, nums, texts); _ui.update { it.copy(runOk = ok) }
            if (reread >= 0) { val r = Parse.reads(Native.nativeReadValues(i, intArrayOf(reread))); _ui.update { st -> st.copy(values = st.values + r.associateBy { it.index }) } }
        }
    }
    /** Read these functions once and keep what they said for the lists. */
    fun readValues(entries: List<Int>) { val i = _ui.value.unitIndex; if (i < 0 || entries.isEmpty()) return
        io("Reading values…") {
            val r = Parse.reads(Native.nativeReadValues(i, entries.toIntArray()))
            _ui.update { st -> st.copy(values = st.values + r.associateBy { it.index } +
                entries.filter { e -> r.none { it.index == e } }.associateWith { ReadResult(it, false, emptyList()) }) }
        }
    }
    /** Watch read functions until stop(); every numeric value goes to the tiles and the CSV. */
    fun startLive(entries: IntArray) { val i = _ui.value.unitIndex
        synchronized(csvRows) { csvRows.clear() }
        _ui.update { it.copy(live = emptyMap(), liveHistory = emptyMap(), liveOn = true, liveRefused = 0) }
        io("Live data…") { Native.nativeLive(i, entries, 0); _ui.update { it.copy(liveOn = false) } }
    }
    fun stop() = Native.nativeStop()
    /** Security access (login) code for the open unit, as listed for the job in the workshop literature; null forgets it. */
    // ---- online authorization (SFD) -----------------------------------------------------------------------------------
    // OPIS carries the unit's challenge to the user's token source and the token back to the unit. The token is made
    // by the manufacturer's authorization service for the user's account; OPIS never makes, keeps or changes one.
    fun pvdRead() { val i = _ui.value.unitIndex; if (i < 0) return
        viewModelScope.launch(worker) {          // queued behind other work on the link, never dropped
            val st = Parse.pvd(Native.nativePvdStatus(i))
            if (_ui.value.unitIndex == i) _ui.update { it.copy(pvd = st) }
        }
    }
    fun pvdChallenge(requestType: Int) { val i = _ui.value.unitIndex; if (i < 0) return
        _ui.update { it.copy(pvdChallenge = "", pvdResult = "", pvdOk = null) }
        io("Asking the unit for its challenge…") {
            val j = org.json.JSONObject(Native.nativePvdChallenge(i, requestType))
            if (j.optBoolean("ok")) { j.remove("ok"); j.remove("error"); j.put("format", "opis-sfd-request-1")
                _ui.update { it.copy(pvdChallenge = j.toString(2)) } }
            else _ui.update { it.copy(pvdResult = "The unit gave no challenge: " + j.optString("error"), pvdOk = false) }
        }
    }
    fun pvdApply(tokenHex: String) { val i = _ui.value.unitIndex; if (i < 0) return
        io("Handing the token to the unit…") { applyToken(i, tokenHex) }
    }
    private fun applyToken(i: Int, tokenHex: String) {
        val j = org.json.JSONObject(Native.nativePvdUnlock(i, tokenHex))
        val st = Parse.pvd(Native.nativePvdStatus(i))
        _ui.update { it.copy(pvdResult = j.optString("result"), pvdOk = j.optBoolean("ok"), pvd = st,
            pvdChallenge = if (j.optBoolean("ok")) "" else it.pvdChallenge) }
    }
    /** Sends the challenge to the user's own authorization service and hands the token it returns to the unit. */
    fun pvdFromService() { val i = _ui.value.unitIndex; val svc = _ui.value.sfdService; val ch = _ui.value.pvdChallenge
        if (i < 0 || !svc.set || ch.isEmpty()) return
        io("Asking your authorization service…") {
            val res = runCatching {
                val c = java.net.URL(svc.url).openConnection() as javax.net.ssl.HttpsURLConnection
                c.requestMethod = "POST"; c.doOutput = true; c.connectTimeout = 15000; c.readTimeout = 60000
                c.setRequestProperty("Content-Type", "application/json")
                if (svc.key.isNotBlank()) c.setRequestProperty("Authorization", "Bearer " + svc.key.trim())
                c.outputStream.use { it.write(ch.toByteArray()) }
                val code = c.responseCode
                val body = (if (code in 200..299) c.inputStream else c.errorStream)?.bufferedReader()?.use { it.readText() } ?: ""
                c.disconnect()
                val o = runCatching { org.json.JSONObject(body) }.getOrNull()
                when {
                    code !in 200..299 -> Result.failure(Exception("the service answered HTTP $code" + (o?.optString("error")?.takeIf { it.isNotBlank() }?.let { ": $it" } ?: "")))
                    o == null || o.optString("token").isBlank() -> Result.failure(Exception(o?.optString("error")?.takeIf { it.isNotBlank() } ?: "the service sent no token"))
                    else -> Result.success(o.optString("token"))
                }
            }.getOrElse { Result.failure(it) }
            res.onSuccess { applyToken(i, it) }
                .onFailure { e -> _ui.update { it.copy(pvdResult = "No token: " + (e.message ?: e.javaClass.simpleName), pvdOk = false) } }
        }
    }
    fun pvdLock() { val i = _ui.value.unitIndex; if (i < 0) return
        io("Ending the online authorization…") {
            val j = org.json.JSONObject(Native.nativePvdLock(i))
            val st = Parse.pvd(Native.nativePvdStatus(i))
            _ui.update { it.copy(pvdResult = "Unlock ended: " + j.optString("result"), pvdOk = j.optBoolean("ok"), pvd = st) }
        }
    }
    fun setSfdService(s: SfdService) {
        prefs.edit().putString("sfd_url", s.url.trim()).putString("sfd_key", s.key.trim()).apply()
        _ui.update { it.copy(sfdService = s.copy(url = s.url.trim(), key = s.key.trim())) }
    }

    fun setLogin(code: Int?) { val i = _ui.value.unitIndex; if (i < 0) return
        viewModelScope.launch(worker) { Native.nativeSetLogin(i, code ?: -1) }
        _ui.update { it.copy(logins = if (code == null) it.logins - i else it.logins + (i to code)) }
    }

    fun exportLiveCsv(): File? {
        val rows = synchronized(csvRows) { csvRows.toList() }
        if (rows.isEmpty()) return null
        val names = _ui.value.liveHistory.keys.toList()
        val f = File(reportsDir(), "OPIS_live_${stamp()}.csv")
        f.bufferedWriter().use { w ->
            w.write("time_ms," + names.joinToString(",") { n -> "\"" + n.replace("\u001F", " (").let { x -> if (x != n) "$x)" else x }.replace("\"", "'") + "\"" }); w.newLine()
            rows.forEach { w.write(it); w.newLine() }
        }
        return f
    }

    // ---- guided jobs ---------------------------------------------------------------------------------------------
    fun loadJobInputs(job: Job, then: (List<InputDef>) -> Unit) {
        viewModelScope.launch(worker) { val ins = Parse.inputs(Native.nativeJobInputs(job.id)); viewModelScope.launch { then(ins) } }
    }
    fun runJob(job: Job, nums: DoubleArray? = null, texts: Array<String>? = null) {
        _ui.update { it.copy(out = emptyList(), running = job.title, runOk = null) }
        io("Running ${job.title}…") { val ok = Native.nativeRunJob(job.id, nums, texts); _ui.update { it.copy(runOk = ok) } }
    }
    fun clearRun() = _ui.update { it.copy(running = null, runOk = null, out = emptyList()) }

    // ---- session -------------------------------------------------------------------------------------------------
    fun setRedactVin(on: Boolean) {
        prefs.edit().putBoolean("redact_vin", on).apply()
        viewModelScope.launch(worker) { Native.nativeSetRedactVin(on) }
        _ui.update { it.copy(redactVin = on) }
    }

    private fun io(status: String, block: () -> Unit) {
        if (_ui.value.busy) return
        _ui.update { it.copy(busy = true, status = status) }
        viewModelScope.launch(worker) {
            runCatching { block() }.onFailure { appendLog("[app] ${it.message}") }
            _ui.update { it.copy(busy = false) }
        }
    }
}
