package com.opis.diag

import android.annotation.SuppressLint
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.SystemBarStyle
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.ActivityResultLauncher
import androidx.activity.result.contract.ActivityResultContracts
import androidx.activity.viewModels
import androidx.compose.foundation.layout.*
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.core.content.FileProvider
import androidx.documentfile.provider.DocumentFile
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.launch
import com.opis.diag.ui.screen.*
import com.opis.diag.ui.theme.OpisTheme
import com.opis.diag.usb.BleElmLink
import com.opis.diag.usb.BtElmLink
import com.opis.diag.usb.TcpElmLink
import com.opis.diag.usb.UsbElmLink
import java.io.File

private const val ACTION_USB_PERMISSION = "com.opis.diag.USB_PERMISSION"

sealed interface Route {
    data object Home : Route
    data object Check : Route
    data class Unit(val index: Int, val tab: UnitTab?, val query: String = "") : Route
    data object Service : Route
    data object Log : Route
    data object Vehicles : Route
    data object Backups : Route
    data object Obd : Route
}

class MainActivity : ComponentActivity() {
    private val vm: MainViewModel by viewModels()

    private var pendingUsbKind = AdapterKind.OpenPort
    private val usbReceiver = object : BroadcastReceiver() {
        override fun onReceive(ctx: Context, intent: Intent) {
            when (intent.action) {
                ACTION_USB_PERMISSION -> {
                    val granted = intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)
                    val device = intent.usbDevice()
                    if (granted && device != null && pendingUsbKind == AdapterKind.ElmUsb) {
                        val um = getSystemService(Context.USB_SERVICE) as UsbManager
                        UsbElmLink.find(um).firstOrNull { it.device.deviceName == device.deviceName }
                            ?.let { vm.connectElm(UsbElmLink(um, it, vm.ui.value.adapter.vlinker)) } ?: vm.connectFailed("The USB adapter went away. Plug it in again.")
                    } else if (granted && device != null) vm.connect(device)
                    else vm.connectFailed("The phone did not allow OPIS to use the adapter. Tap Connect and choose \"Allow\".")
                }
                UsbManager.ACTION_USB_DEVICE_DETACHED -> {
                    val d = intent.usbDevice()
                    if (vm.ui.value.link == Link.Adapter && vm.ui.value.adapter.kind.let { it == AdapterKind.OpenPort || it == AdapterKind.ElmUsb } &&
                        (d == null || UsbElmLink.find(getSystemService(Context.USB_SERVICE) as UsbManager).none() && vm.usb.findDevice() == null)) {
                        vm.disconnect(); vm.notice("Adapter unplugged")
                    }
                }
            }
        }
    }
    private fun Intent.usbDevice(): UsbDevice? = if (Build.VERSION.SDK_INT >= 33) getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
        else @Suppress("DEPRECATION") getParcelableExtra(UsbManager.EXTRA_DEVICE)

    // ---- Bluetooth: paired devices and a search for nearby adapters (classic + LE) ------------------------------
    private val paired = mutableStateOf(listOf<PairedDevice>())
    private val nearby = mutableStateOf(listOf<PairedDevice>())
    private val scanning = mutableStateOf(false)
    private var connectAfterBtPermission = false
    private lateinit var btPermission: ActivityResultLauncher<String>
    private lateinit var scanPermission: ActivityResultLauncher<Array<String>>
    private val obdName = Regex("(?i)obd|elm|v-?link|vgate|vlinker|konnwei|icar|scan|viecar|veepeak|obdlink")
    private val found = LinkedHashMap<String, PairedDevice>()
    private var leCallback: android.bluetooth.le.ScanCallback? = null
    private val scanPerms get() = if (Build.VERSION.SDK_INT >= 31)
        arrayOf(android.Manifest.permission.BLUETOOTH_SCAN, android.Manifest.permission.BLUETOOTH_CONNECT)
        else arrayOf(android.Manifest.permission.ACCESS_FINE_LOCATION)
    private fun hasBtPermission() = Build.VERSION.SDK_INT < 31 ||
        checkSelfPermission(android.Manifest.permission.BLUETOOTH_CONNECT) == android.content.pm.PackageManager.PERMISSION_GRANTED
    private fun hasScanPermission() = scanPerms.all { checkSelfPermission(it) == android.content.pm.PackageManager.PERMISSION_GRANTED }
    private fun btAdapter() = (getSystemService(Context.BLUETOOTH_SERVICE) as android.bluetooth.BluetoothManager).adapter

    @SuppressLint("MissingPermission")
    private fun refreshPaired() {
        if (!hasBtPermission()) { paired.value = emptyList(); return }
        val bt = btAdapter() ?: return
        paired.value = runCatching { bt.bondedDevices.map { PairedDevice(it.name ?: it.address, it.address, obd = obdName.containsMatchIn(it.name ?: "")) } }
            .getOrDefault(emptyList()).sortedBy { if (it.obd) 0 else 1 }
        val a = vm.ui.value.adapter
        if (a.btAddress.isBlank()) paired.value.firstOrNull { it.obd }?.let { vm.setAdapter(a.copy(btAddress = it.address, btName = it.name)) }
    }
    private val foundReceiver = object : BroadcastReceiver() {
        @SuppressLint("MissingPermission")
        override fun onReceive(c: Context, i: Intent) {
            if (i.action != android.bluetooth.BluetoothDevice.ACTION_FOUND) return
            val d: android.bluetooth.BluetoothDevice = (if (Build.VERSION.SDK_INT >= 33) i.getParcelableExtra(android.bluetooth.BluetoothDevice.EXTRA_DEVICE, android.bluetooth.BluetoothDevice::class.java)
                else @Suppress("DEPRECATION") i.getParcelableExtra(android.bluetooth.BluetoothDevice.EXTRA_DEVICE)) ?: return
            if (d.type == android.bluetooth.BluetoothDevice.DEVICE_TYPE_LE) return
            val name = i.getStringExtra(android.bluetooth.BluetoothDevice.EXTRA_NAME) ?: runCatching { d.name }.getOrNull() ?: ""
            val rssi = i.getShortExtra(android.bluetooth.BluetoothDevice.EXTRA_RSSI, Short.MIN_VALUE).toInt().takeIf { it != Short.MIN_VALUE.toInt() }
            addFound(PairedDevice(name, d.address, ble = false, rssi = rssi, obd = obdName.containsMatchIn(name), paired = false))
        }
    }
    private fun addFound(d: PairedDevice) {
        val old = found[d.address]
        found[d.address] = if (old == null) d else d.copy(name = d.name.ifBlank { old.name }, obd = d.obd || old.obd)
        nearby.value = found.values.sortedWith(compareByDescending<PairedDevice> { it.obd }.thenByDescending { it.name.isNotBlank() }.thenByDescending { it.rssi ?: -200 })
    }
    @SuppressLint("MissingPermission")
    private fun scanBluetooth() {
        if (scanning.value) return
        if (!hasScanPermission()) { scanPermission.launch(scanPerms); return }
        val bt = btAdapter() ?: return
        if (!bt.isEnabled) { vm.connectFailed("Turn Bluetooth on, then tap Search again."); return }
        refreshPaired(); found.clear(); nearby.value = emptyList(); scanning.value = true
        val cb = object : android.bluetooth.le.ScanCallback() {
            override fun onScanResult(type: Int, r: android.bluetooth.le.ScanResult) = add(r)
            override fun onBatchScanResults(list: MutableList<android.bluetooth.le.ScanResult>) = list.forEach(::add)
            fun add(r: android.bluetooth.le.ScanResult) {
                val name = r.scanRecord?.deviceName ?: runCatching { r.device.name }.getOrNull() ?: ""
                val serial = r.scanRecord?.serviceUuids?.any { it.uuid.toString() in BleElmLink.SERIAL_SERVICES } == true
                runOnUiThread { addFound(PairedDevice(name, r.device.address, ble = true, rssi = r.rssi, obd = serial || obdName.containsMatchIn(name), paired = false)) }
            }
        }
        leCallback = cb
        runCatching { bt.bluetoothLeScanner?.startScan(null, android.bluetooth.le.ScanSettings.Builder()
            .setScanMode(android.bluetooth.le.ScanSettings.SCAN_MODE_LOW_LATENCY).build(), cb) }
        runCatching { bt.startDiscovery() }
        window.decorView.postDelayed({ stopScan() }, 12_000)
    }
    @SuppressLint("MissingPermission")
    private fun stopScan() {
        if (!scanning.value) return
        val bt = btAdapter()
        leCallback?.let { cb -> runCatching { bt?.bluetoothLeScanner?.stopScan(cb) } }; leCallback = null
        runCatching { bt?.cancelDiscovery() }
        scanning.value = false
    }

    /** Connect with the adapter that was chosen (OpenPort or ELM327 / vLinker over USB, Bluetooth or Wi-Fi). */
    @SuppressLint("MissingPermission")
    private fun startConnect() {
        vm.clearConnectError()
        val a = vm.ui.value.adapter
        val flags = if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0
        when (a.kind) {
            AdapterKind.ElmBluetooth -> {
                if (!hasBtPermission()) { connectAfterBtPermission = true; btPermission.launch(android.Manifest.permission.BLUETOOTH_CONNECT); return }
                val bt = btAdapter() ?: run { vm.connectFailed("This phone has no Bluetooth."); return }
                if (!bt.isEnabled) { vm.connectFailed("Turn Bluetooth on, then tap Connect again."); return }
                if (a.btAddress.isBlank()) { vm.connectFailed("Choose your adapter from the list (tap Search)."); return }
                stopScan()
                val dev = bt.getRemoteDevice(a.btAddress)
                vm.connectElm(if (a.btLe) BleElmLink(this, dev, a.btName) else BtElmLink(dev))
            }
            AdapterKind.ElmWifi -> vm.connectElm(TcpElmLink(this, a.wifiHost, a.wifiPort))
            AdapterKind.Doip -> vm.connectDoip(com.opis.diag.usb.DoipLink(this, a.doipHost))
            AdapterKind.ElmUsb -> {
                val um = getSystemService(Context.USB_SERVICE) as UsbManager
                val drv = UsbElmLink.find(um).firstOrNull() ?: run { vm.connectFailed(UsbElmLink.describe(um)); return }
                if (um.hasPermission(drv.device)) { vm.connectElm(UsbElmLink(um, drv, a.vlinker)); return }
                pendingUsbKind = AdapterKind.ElmUsb
                um.requestPermission(drv.device, PendingIntent.getBroadcast(this, 0, Intent(ACTION_USB_PERMISSION).setPackage(packageName), flags))
            }
            AdapterKind.OpenPort -> {
                pendingUsbKind = AdapterKind.OpenPort
                val d = vm.usb.findDevice() ?: run { vm.connectFailed("No OpenPort 2.0 found. Plug it into the phone with the USB-OTG cable and try again."); return }
                if (vm.usb.hasPermission(d)) { vm.connect(d); return }
                vm.usb.requestPermission(d, PendingIntent.getBroadcast(this, 0, Intent(ACTION_USB_PERMISSION).setPackage(packageName), flags))
            }
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        btPermission = registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
            refreshPaired()
            if (!granted) vm.connectFailed("OPIS needs the Bluetooth permission to talk to the adapter.")
            else if (connectAfterBtPermission) { connectAfterBtPermission = false; startConnect() }
        }
        scanPermission = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { res ->
            if (res.values.all { it }) { refreshPaired(); scanBluetooth() } else vm.connectFailed("OPIS needs the Nearby devices permission to find the adapter.")
        }
        enableEdgeToEdge(
            statusBarStyle = SystemBarStyle.auto(android.graphics.Color.TRANSPARENT, android.graphics.Color.TRANSPARENT),
            navigationBarStyle = SystemBarStyle.auto(android.graphics.Color.TRANSPARENT, android.graphics.Color.TRANSPARENT),
        )
        super.onCreate(savedInstanceState)
        val filter = IntentFilter(ACTION_USB_PERMISSION).apply { addAction(UsbManager.ACTION_USB_DEVICE_DETACHED) }
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(usbReceiver, filter, Context.RECEIVER_NOT_EXPORTED) else registerReceiver(usbReceiver, filter)
        val bf = IntentFilter(android.bluetooth.BluetoothDevice.ACTION_FOUND)
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(foundReceiver, bf, Context.RECEIVER_EXPORTED) else registerReceiver(foundReceiver, bf)
        val version = runCatching { packageManager.getPackageInfo(packageName, 0).versionName }.getOrNull() ?: ""

        setContent {
            val ui by vm.ui.collectAsStateWithLifecycle()
            val stack = vm.stack                     // in the ViewModel: survives rotation and theme changes
            var showConnect by remember { mutableStateOf(false) }
            var showMore by remember { mutableStateOf(false) }
            val importer = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocumentTree()) { uri -> if (uri != null) importData(uri) }
            val replayer = rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri -> if (uri != null) replaySession(uri) }
            val push: (Route) -> Unit = { stack.add(it) }
            val pop: () -> Unit = { if (stack.size > 1) stack.removeAt(stack.lastIndex) }
            BackHandler(enabled = stack.size > 1) { pop() }
            LaunchedEffect(ui.notice) { ui.notice?.let { toast(it); vm.clearNotice() } }
            LaunchedEffect(ui.link) { if (ui.link != Link.None) showConnect = false }
            val openUnit: (Int, UnitTab?) -> Unit = { i, t -> if (i >= 0) { vm.openUnit(i); push(Route.Unit(i, t)) } }

            OpisTheme {
                Surface(Modifier.fillMaxSize(), color = MaterialTheme.colorScheme.background) {
                    Box(Modifier.fillMaxSize().systemBarsPadding()) {
                        when (val r = stack.last()) {
                            Route.Home -> HomeScreen(ui,
                                onConnection = { if (hasBtPermission()) refreshPaired(); showConnect = true },
                                onCheck = { vm.check(); push(Route.Check) }, onOpenCheck = { push(Route.Check) },
                                onUnit = openUnit, onService = { push(Route.Service) }, onPickVehicle = { push(Route.Vehicles) },
                                onMore = { showMore = true }, onImport = { importer.launch(null) }, onReadCar = { vm.readCarAgain() }, onDemo = { vm.useDemo() },
                                onObd = { push(Route.Obd) }, onBackups = { push(Route.Backups) })
                            Route.Check -> CheckScreen(ui, vm, onBack = pop, onUnit = { openUnit(it, null) }, onShareReport = { shareReport(ui.reportHtml) }, onObd = { push(Route.Obd) })
                            is Route.Unit -> UnitScreen(ui, vm, r.tab, initialQuery = r.query, onBack = pop, onConnect = { showConnect = true }, onShareCsv = ::shareCsv)
                            Route.Service -> ServiceScreen(ui, vm, onBack = pop, onConnect = { showConnect = true },
                                onOpenSetting = { mi, name -> vm.openUnit(mi); push(Route.Unit(mi, UnitTab.Coding, name)) })
                            Route.Log -> LogScreen(ui, onBack = pop, onShareLogs = ::shareLogs)
                            Route.Obd -> ObdScreen(ui, vm, onBack = pop, onConnect = { showConnect = true })
                            Route.Backups -> BackupScreen(ui, vm, onBack = pop, onConnect = { showConnect = true }, onShare = { shareFiles(listOf(it.file), "Share backup") })
                            Route.Vehicles -> VehiclePickerScreen(ui, onBack = pop, onPick = { vm.pickVehicle(it); pop() }, onImport = { importer.launch(null) })
                        }
                    }
                    if (showConnect) ConnectSheet(ui, paired.value, nearby.value, scanning.value,
                        onDismiss = { stopScan(); showConnect = false }, onAdapter = vm::setAdapter, onConnect = ::startConnect,
                        onDemo = { vm.useDemo() }, onDisconnect = { vm.disconnect(); showConnect = false }, onScan = ::scanBluetooth,
                        onBluetoothSettings = { runCatching { startActivity(Intent(android.provider.Settings.ACTION_BLUETOOTH_SETTINGS)) } },
                        onWifiSettings = { runCatching { startActivity(Intent(android.provider.Settings.ACTION_WIFI_SETTINGS)) } })
                    if (showMore) MoreSheet(ui, onDismiss = { showMore = false }, onPickVehicle = { push(Route.Vehicles) },
                        onImport = { importer.launch(null) }, onReplay = { replayer.launch(arrayOf("*/*")) }, onLog = { push(Route.Log) }, onBackups = { push(Route.Backups) },
                        onShareLogs = ::shareLogs, onShareReport = { shareReport(ui.reportHtml) }, onRedact = vm::setRedactVin, version = version)
                    var intro by remember { mutableStateOf(!vm.launchLogoShown) }
                    if (intro) com.opis.diag.ui.LaunchLogo { vm.launchLogoShown = true; intro = false }
                }
            }
        }
    }

    override fun onDestroy() {
        super.onDestroy()
        runCatching { unregisterReceiver(usbReceiver) }; runCatching { unregisterReceiver(foundReceiver) }; stopScan()
    }

    // ---- files -----------------------------------------------------------------------------------------------------
    private fun importData(tree: Uri) {
        val root = DocumentFile.fromTreeUri(this, tree) ?: return
        val dst = File(getExternalFilesDir(null), "data").apply { mkdirs() }
        toast("Importing vehicle data…")
        lifecycleScope.launch(kotlinx.coroutines.Dispatchers.IO) {
            var n = 0
            root.listFiles().forEach { f ->
                val name = f.name ?: return@forEach
                if ((name.endsWith(".json") && !name.endsWith("_de.json")) || name == "opis.keys") runCatching {
                    val tmp = File(dst, "$name.part")
                    contentResolver.openInputStream(f.uri)?.use { input -> tmp.outputStream().use { input.copyTo(it, 1 shl 16) } }
                    if (tmp.length() > 0 && tmp.renameTo(File(dst, name))) n++ else tmp.delete()
                }
            }
            kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.Main) {
                toast(if (n > 0) "Imported $n files" else "No vehicle data (.json) or opis.keys found in that folder")
                vm.refreshData()
            }
        }
    }
    private fun replaySession(uri: Uri) {
        val tmp = File(cacheDir, "replay.otrace")
        runCatching { contentResolver.openInputStream(uri)?.use { i -> tmp.outputStream().use { i.copyTo(it) } } }
        if (tmp.exists() && tmp.length() > 0) vm.replay(tmp) else toast("Could not read that file")
    }
    private fun uriOf(f: File) = FileProvider.getUriForFile(this, "$packageName.files", f)
    private fun shareFiles(files: List<File>, title: String) {
        if (files.isEmpty()) return
        val send = if (files.size == 1) Intent(Intent.ACTION_SEND).putExtra(Intent.EXTRA_STREAM, uriOf(files[0]))
            else Intent(Intent.ACTION_SEND_MULTIPLE).putParcelableArrayListExtra(Intent.EXTRA_STREAM, ArrayList(files.map(::uriOf)))
        startActivity(Intent.createChooser(send.setType("*/*").addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION), title))
    }
    private fun shareReport(htmlPath: String) {
        if (htmlPath.isEmpty() || !File(htmlPath).exists()) { toast("Check the car first to make a report"); return }
        shareFiles(listOf(File(htmlPath), File(htmlPath.removeSuffix(".html") + ".txt")).filter { it.exists() }, "Share report")
    }
    private fun shareLogs() {
        val files = vm.sessionFiles().take(20)
        if (files.isEmpty()) toast("No logs yet — connect to the car first") else shareFiles(files, "Share logs & recordings")
    }
    private fun shareCsv() { vm.exportLiveCsv()?.let { shareFiles(listOf(it), "Share live data") } ?: toast("No live data recorded yet") }

    private fun toast(s: String) = Toast.makeText(this, s, Toast.LENGTH_LONG).show()
}
