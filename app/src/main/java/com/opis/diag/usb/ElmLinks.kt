package com.opis.diag.usb

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothSocket
import android.content.Context
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.Socket
import java.util.UUID

/**
 * A byte link to an ELM327 over a stream. A reader thread fills a buffer; [read] waits on it. Used by the native
 * ElmBus through [UsbLink]. When the connection drops, [read] throws, and the engine reports the adapter as lost.
 */
abstract class StreamLink : UsbLink {
    private val lock = Object()
    private val pending = ByteArrayOutputStream()
    @Volatile private var closed = false
    @Volatile private var userClosed = false
    /** Called once when the connection drops by itself (adapter unplugged, out of range, ignition off). */
    @Volatile var onLost: (() -> Unit)? = null
    protected var input: InputStream? = null
    protected var output: OutputStream? = null

    /** Connect (blocking). Returns null on success, or a message for the user. */
    abstract fun open(): String?
    abstract val label: String
    protected abstract fun closeTransport()
    /** Nothing answered: try the next setting (e.g. another baud rate). Returns false when there is none left. */
    open fun retryNext(): Boolean = false

    // Each reader belongs to one connection: after a reopen (retryNext), the old reader ending must not close the new one.
    @Volatile private var generation = 0
    protected fun startReader(inp: InputStream, out: OutputStream) {
        val gen = synchronized(lock) { generation += 1; pending.reset(); generation }
        input = inp; output = out; closed = false; userClosed = false
        Thread({
            val b = ByteArray(1024)
            try {
                while (!closed && gen == generation) {
                    val n = inp.read(b); if (n < 0) break
                    synchronized(lock) { if (gen == generation) { pending.write(b, 0, n); lock.notifyAll() } }
                }
            } catch (_: IOException) { }
            if (gen != generation) return@Thread
            synchronized(lock) { closed = true; lock.notifyAll() }
            if (!userClosed) onLost?.invoke()
        }, "elm-reader").apply { isDaemon = true }.start()
    }

    override fun write(data: ByteArray): Int = try { output?.run { write(data); flush(); data.size } ?: -1 } catch (_: IOException) { -1 }

    override fun read(max: Int, timeoutMs: Int): ByteArray {
        val deadline = System.currentTimeMillis() + timeoutMs
        synchronized(lock) {
            while (pending.size() == 0 && !closed) {
                val left = deadline - System.currentTimeMillis(); if (left <= 0) break
                lock.wait(left)
            }
            if (pending.size() == 0) { if (closed) throw IOException("adapter connection closed"); return ByteArray(0) }
            val all = pending.toByteArray(); pending.reset()
            if (all.size <= max) return all
            pending.write(all, max, all.size - max); return all.copyOf(max)
        }
    }

    fun close() { userClosed = true; closed = true; runCatching { closeTransport() }; synchronized(lock) { lock.notifyAll() } }
}

/** ELM327 over Bluetooth classic (serial port profile). The adapter must be paired in Android's settings. */
@SuppressLint("MissingPermission")    // the caller asks for BLUETOOTH_CONNECT first
class BtElmLink(private val device: BluetoothDevice) : StreamLink() {
    private var socket: BluetoothSocket? = null
    override val label: String get() = (device.name ?: "ELM327") + " · Bluetooth"

    override fun open(): String? {
        // Most adapters take the standard secure SPP socket; some clones only the insecure one or channel 1.
        val attempts: List<() -> BluetoothSocket> = listOf(
            { device.createRfcommSocketToServiceRecord(SPP) },
            { device.createInsecureRfcommSocketToServiceRecord(SPP) },
            { device.javaClass.getMethod("createRfcommSocket", Int::class.javaPrimitiveType).invoke(device, 1) as BluetoothSocket },
        )
        var last: Exception? = null
        for (make in attempts) {
            try {
                val s = make(); s.connect(); socket = s
                startReader(s.inputStream, s.outputStream); return null
            } catch (e: Exception) { last = e; runCatching { socket?.close() }; socket = null }
        }
        return "Could not connect to ${device.name ?: "the adapter"}. Is it plugged into the vehicle with the ignition on? (${last?.message ?: "no answer"})"
    }
    override fun closeTransport() { socket?.close() }

    companion object { val SPP: UUID = UUID.fromString("00001101-0000-1000-8000-00805F9B34FB") }
}

/**
 * ELM327 over Wi-Fi (TCP, usually 192.168.0.10:35000). The adapter's Wi-Fi has no internet, so Android may route
 * other traffic over mobile data; the socket is bound to the Wi-Fi network so it reaches the adapter regardless.
 */
class TcpElmLink(private val context: Context, private val host: String, private val port: Int) : StreamLink() {
    private var socket: Socket? = null
    override val label: String get() = "ELM327 · Wi-Fi"

    override fun open(): String? = try {
        val cm = context.getSystemService(Context.CONNECTIVITY_SERVICE) as ConnectivityManager
        @Suppress("DEPRECATION")
        val wifi = cm.allNetworks.firstOrNull { cm.getNetworkCapabilities(it)?.hasTransport(NetworkCapabilities.TRANSPORT_WIFI) == true }
        // a host on the phone itself (127.0.0.1: an emulator forwarded over USB) is not on the Wi-Fi network
        val local = host == "localhost" || host.startsWith("127.")
        val s = (if (local) null else wifi?.socketFactory?.createSocket()) ?: Socket()
        s.tcpNoDelay = true
        s.connect(InetSocketAddress(host, port), 5000)
        socket = s; startReader(s.getInputStream(), s.getOutputStream()); null
    } catch (e: Exception) {
        "Could not reach the adapter at $host:$port. Is the phone connected to the adapter's Wi-Fi? (${e.message ?: "no answer"})"
    }
    override fun closeTransport() { socket?.close() }
}

/**
 * ELM327 over USB: inside is a USB-serial chip (CH340, FTDI, CP210x, PL2303), driven by usb-serial-for-android.
 * Most adapters talk at 38400 baud, some at 115200 or 9600; [retryNext] steps through them when nothing answers.
 */
class UsbElmLink(private val usb: android.hardware.usb.UsbManager,
                 private val driver: com.hoho.android.usbserial.driver.UsbSerialDriver,
                 vlinkerChosen: Boolean = false) : StreamLink() {
    private var conn: android.hardware.usb.UsbDeviceConnection? = null
    private var port: com.hoho.android.usbserial.driver.UsbSerialPort? = null
    // On some boards DTR/RTS drive the ELM chip's reset line: try with them released first, then raised.
    // Vgate vLinker (FS / MC / BM, FTDI inside) talks at 115200: start there when the device names itself.
    private val isVlinker = vlinkerChosen || listOf(driver.device.productName, driver.device.manufacturerName)
        .any { it?.contains("vlinker", true) == true || it?.contains("vgate", true) == true }
    private val combos = (if (isVlinker) listOf(115200) + (BAUDS - 115200) else BAUDS).flatMap { b -> listOf(b to false, b to true) }
    private var idx = 0
    override val label: String get() = if (isVlinker) "vLinker · USB" else "ELM327 · USB"
    val baudRate: Int get() = combos[idx].first
    val setting: String get() = "${combos[idx].first} baud, DTR/RTS ${if (combos[idx].second) "on" else "off"}"

    override fun open(): String? {
        var last: Exception? = null
        repeat(3) { attempt ->                     // the chip may be re-enumerating right now: give it a moment
            try {
                val c = usb.openDevice(driver.device) ?: return "The phone did not allow OPIS to use the adapter. Tap Connect and choose \"Allow\"."
                val p = driver.ports.first()
                try { p.open(c) } catch (e: Exception) { runCatching { c.close() }; throw e }
                val (baud, lines) = combos[idx]
                p.setParameters(baud, 8, com.hoho.android.usbserial.driver.UsbSerialPort.STOPBITS_1, com.hoho.android.usbserial.driver.UsbSerialPort.PARITY_NONE)
                runCatching { p.dtr = lines; p.rts = lines }
                conn = c; port = p
                Thread.sleep(150)
                runCatching { p.purgeHwBuffers(true, true) }
                startReader(PortInput(p), PortOutput(p)); return null
            } catch (e: Exception) { last = e; runCatching { closeTransport() }; Thread.sleep(400L * (attempt + 1)) }
        }
        return "Could not open the USB adapter (${last?.message ?: "error"}). Unplug it from the phone, plug it back in and try again."
    }

    override fun retryNext(): Boolean {
        if (idx + 1 >= combos.size) return false
        close(); idx++; return true
    }
    override fun closeTransport() { runCatching { port?.close() }; runCatching { conn?.close() }; port = null; conn = null }

    /**
     * Last-resort check when nothing answered: at many speeds, send a few carriage returns and an ATZ and log every raw
     * byte that comes back (zeros and garbage included). No bytes at all at any speed means the ELM chip's output
     * never reaches the USB chip; garbage at one speed means the adapter talks at that speed.
     */
    fun rawProbe(log: (String) -> Unit) {
        val c = usb.openDevice(driver.device) ?: return log("[ELM probe] cannot open the device")
        val p = driver.ports.first()
        try {
            p.open(c)
            for (baud in listOf(38400, 9600, 19200, 57600, 115200, 230400, 500000, 1000000, 2000000)) {
                for (lines in listOf(true, false)) {
                    runCatching { p.setParameters(baud, 8, com.hoho.android.usbserial.driver.UsbSerialPort.STOPBITS_1, com.hoho.android.usbserial.driver.UsbSerialPort.PARITY_NONE) }
                        .onFailure { log("[ELM probe] $baud: cannot set (${it.message})"); return@onFailure }
                    runCatching { p.dtr = lines; p.rts = lines }
                    runCatching { p.purgeHwBuffers(true, true) }
                    val got = java.io.ByteArrayOutputStream(); val buf = ByteArray(1024)
                    runCatching { p.write("\r\rATZ\r".toByteArray(), 500) }.onFailure { log("[ELM probe] $baud: write failed (${it.message})") }
                    val end = System.currentTimeMillis() + 1200
                    while (System.currentTimeMillis() < end) { val n = runCatching { p.read(buf, 100) }.getOrDefault(-1); if (n < 0) break; if (n > 0) got.write(buf, 0, n) }
                    val b = got.toByteArray()
                    val ctl = runCatching { p.controlLines.joinToString(",") }.getOrDefault("?")
                    log("[ELM probe] $baud baud, DTR/RTS ${if (lines) "on" else "off"}: ${b.size} bytes" +
                        (if (b.isNotEmpty()) " " + b.take(40).joinToString(" ") { "%02X".format(it) } + " \"" + String(b.take(40).map { if (it in 32..126) it else '.'.code.toByte() }.toByteArray()) + "\"" else "") +
                        "  lines[$ctl]")
                }
            }
        } catch (e: Exception) { log("[ELM probe] ${e.message}") }
        finally { runCatching { p.close() }; runCatching { c.close() } }
    }

    private class PortInput(val p: com.hoho.android.usbserial.driver.UsbSerialPort) : InputStream() {
        override fun read(): Int { val b = ByteArray(1); return if (read(b, 0, 1) < 0) -1 else b[0].toInt() and 0xFF }
        override fun read(b: ByteArray, off: Int, len: Int): Int {
            val buf = ByteArray(maxOf(len, 64))
            while (true) {
                val n = try { p.read(buf, 200) } catch (_: IOException) { return -1 }
                if (n > 0) { val m = minOf(n, len); System.arraycopy(buf, 0, b, off, m); return m }
                if (!p.isOpen) return -1
            }
        }
    }
    private class PortOutput(val p: com.hoho.android.usbserial.driver.UsbSerialPort) : OutputStream() {
        override fun write(b: Int) = write(byteArrayOf(b.toByte()), 0, 1)
        override fun write(b: ByteArray, off: Int, len: Int) { p.write(if (off == 0 && len == b.size) b else b.copyOfRange(off, off + len), 1000) }
    }

    companion object {
        val BAUDS = listOf(38400, 115200, 9600, 230400)
        private fun isOpenPort(d: android.hardware.usb.UsbDevice) = d.vendorId == Op2Usb.VID && Op2Usb.PIDS.contains(d.productId)

        /**
         * USB-serial adapters that could be an ELM327. First the library's known chips; then, for any other device,
         * a driver chosen by the chip maker's vendor id (clones often use unusual product ids) or by a CDC serial
         * interface. The OpenPort (FTDI vendor id too) is left out.
         */
        fun find(usb: android.hardware.usb.UsbManager): List<com.hoho.android.usbserial.driver.UsbSerialDriver> {
            val known = com.hoho.android.usbserial.driver.UsbSerialProber.getDefaultProber().findAllDrivers(usb)
                .filterNot { isOpenPort(it.device) }
            val seen = known.map { it.device.deviceName }.toSet()
            val table = com.hoho.android.usbserial.driver.ProbeTable()
            for (d in usb.deviceList.values) {
                if (isOpenPort(d) || d.deviceName in seen) continue
                val cls: Class<out com.hoho.android.usbserial.driver.UsbSerialDriver>? = when (d.vendorId) {
                    0x1A86 -> com.hoho.android.usbserial.driver.Ch34xSerialDriver::class.java      // WCH CH340/CH341
                    0x0403 -> com.hoho.android.usbserial.driver.FtdiSerialDriver::class.java       // FTDI
                    0x10C4 -> com.hoho.android.usbserial.driver.Cp21xxSerialDriver::class.java     // Silicon Labs CP210x
                    0x067B -> com.hoho.android.usbserial.driver.ProlificSerialDriver::class.java   // Prolific PL2303
                    else -> if ((0 until d.interfaceCount).any { d.getInterface(it).interfaceClass == android.hardware.usb.UsbConstants.USB_CLASS_COMM })
                        com.hoho.android.usbserial.driver.CdcAcmSerialDriver::class.java else null
                }
                if (cls != null) table.addProduct(d.vendorId, d.productId, cls)
            }
            return known + com.hoho.android.usbserial.driver.UsbSerialProber(table).findAllDrivers(usb).filterNot { isOpenPort(it.device) }
        }

        /** What the phone sees on USB, for a useful message when no adapter is recognised. */
        fun describe(usb: android.hardware.usb.UsbManager): String {
            val list = usb.deviceList.values
            if (list.isEmpty()) return "Nothing is connected to the phone's USB port. Check the USB-OTG cable (it must carry data, not only power) and, on adapters with a USB/Bluetooth switch, set it to USB."
            return "The phone sees " + list.joinToString { "%04X:%04X%s".format(it.vendorId, it.productId, it.productName?.let { n -> " ($n)" } ?: "") } +
                ", but none of them is an ELM327 it recognises."
        }
    }
}

/**
 * ELM327 over Bluetooth Low Energy ("Bluetooth 4.0" adapters, many have no name). No pairing: connect over GATT,
 * find the adapter's serial service (FFF0, FFE0, 18F0, Vgate's own, or any service with a notify + a write
 * characteristic), turn notifications on, then bytes flow like on a serial port. Writes are split to the MTU and
 * sent one at a time (GATT allows one operation in flight).
 */
@SuppressLint("MissingPermission")
class BleElmLink(private val context: Context, private val device: BluetoothDevice, private val shownName: String = "") : StreamLink() {
    private var gatt: android.bluetooth.BluetoothGatt? = null
    private val q = java.util.concurrent.LinkedBlockingQueue<ByteArray>()
    @Volatile private var ended = false
    @Volatile private var connectedOk = false
    @Volatile private var step = java.util.concurrent.CountDownLatch(1)
    private val writeDone = java.util.concurrent.Semaphore(0)
    @Volatile private var mtu = 23
    private var tx: android.bluetooth.BluetoothGattCharacteristic? = null
    private var noResp = false
    override val label: String get() = (shownName.ifBlank { device.name ?: "ELM327" }) + " · Bluetooth"

    private val cb = object : android.bluetooth.BluetoothGattCallback() {
        override fun onConnectionStateChange(g: android.bluetooth.BluetoothGatt, status: Int, newState: Int) {
            if (newState == android.bluetooth.BluetoothProfile.STATE_CONNECTED && status == android.bluetooth.BluetoothGatt.GATT_SUCCESS) {
                connectedOk = true; step.countDown()
            } else if (newState == android.bluetooth.BluetoothProfile.STATE_DISCONNECTED) {
                connectedOk = false; ended = true; q.offer(ByteArray(0)); step.countDown(); writeDone.release()
            }
        }
        override fun onServicesDiscovered(g: android.bluetooth.BluetoothGatt, status: Int) { step.countDown() }
        override fun onMtuChanged(g: android.bluetooth.BluetoothGatt, m: Int, status: Int) { if (status == android.bluetooth.BluetoothGatt.GATT_SUCCESS) mtu = m; step.countDown() }
        override fun onDescriptorWrite(g: android.bluetooth.BluetoothGatt, d: android.bluetooth.BluetoothGattDescriptor, status: Int) { step.countDown() }
        override fun onCharacteristicWrite(g: android.bluetooth.BluetoothGatt, c: android.bluetooth.BluetoothGattCharacteristic, status: Int) { writeDone.release() }
        @Deprecated("Android 12 and older")
        override fun onCharacteristicChanged(g: android.bluetooth.BluetoothGatt, c: android.bluetooth.BluetoothGattCharacteristic) {
            if (android.os.Build.VERSION.SDK_INT < 33) @Suppress("DEPRECATION") c.value?.let { if (it.isNotEmpty()) q.offer(it.copyOf()) }
        }
        override fun onCharacteristicChanged(g: android.bluetooth.BluetoothGatt, c: android.bluetooth.BluetoothGattCharacteristic, value: ByteArray) {
            if (value.isNotEmpty()) q.offer(value.copyOf())
        }
    }

    @Suppress("DEPRECATION")
    override fun open(): String? {
        q.clear(); ended = false; connectedOk = false; mtu = 23
        val who = shownName.ifBlank { device.name ?: "the adapter" }
        step = java.util.concurrent.CountDownLatch(1)
        val g = device.connectGatt(context, false, cb, BluetoothDevice.TRANSPORT_LE) ?: return "Could not start a Bluetooth connection."
        gatt = g
        if (!step.await(12, java.util.concurrent.TimeUnit.SECONDS) || !connectedOk) {
            closeTransport(); return "Could not connect to $who. Is it plugged into the vehicle with the ignition on, and close to the phone?"
        }
        Thread.sleep(300)
        step = java.util.concurrent.CountDownLatch(1); if (g.requestMtu(247)) step.await(3, java.util.concurrent.TimeUnit.SECONDS)
        step = java.util.concurrent.CountDownLatch(1)
        if (!g.discoverServices() || !step.await(10, java.util.concurrent.TimeUnit.SECONDS)) { closeTransport(); return "$who did not list its services. Try again." }
        for (svc in g.services) android.util.Log.i("OPIS", "[BLE] service ${svc.uuid}: " +
            svc.characteristics.joinToString { "${it.uuid.toString().take(8)}(${it.properties})" })
        val pair = pick(g) ?: run { closeTransport(); return "$who is not an OBD adapter (it has no serial service). Choose another device." }
        val (rx, txc) = pair
        tx = txc
        noResp = txc.properties and android.bluetooth.BluetoothGattCharacteristic.PROPERTY_WRITE == 0
        g.setCharacteristicNotification(rx, true)
        rx.getDescriptor(CCCD)?.let { d ->
            d.value = if (rx.properties and android.bluetooth.BluetoothGattCharacteristic.PROPERTY_NOTIFY != 0)
                android.bluetooth.BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE else android.bluetooth.BluetoothGattDescriptor.ENABLE_INDICATION_VALUE
            step = java.util.concurrent.CountDownLatch(1)
            if (g.writeDescriptor(d)) step.await(3, java.util.concurrent.TimeUnit.SECONDS)
        }
        startReader(QIn(), GOut()); return null
    }

    /** The notify (adapter → phone) and write (phone → adapter) characteristics of the serial service. */
    private fun pick(g: android.bluetooth.BluetoothGatt): Pair<android.bluetooth.BluetoothGattCharacteristic, android.bluetooth.BluetoothGattCharacteristic>? {
        fun can(c: android.bluetooth.BluetoothGattCharacteristic, mask: Int) = c.properties and mask != 0
        val notify = android.bluetooth.BluetoothGattCharacteristic.PROPERTY_NOTIFY or android.bluetooth.BluetoothGattCharacteristic.PROPERTY_INDICATE
        val write = android.bluetooth.BluetoothGattCharacteristic.PROPERTY_WRITE or android.bluetooth.BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE
        for ((s, r, w) in KNOWN) {
            val svc = g.getService(UUID.fromString(s)) ?: continue
            val rc = svc.getCharacteristic(UUID.fromString(r)); val wc = svc.getCharacteristic(UUID.fromString(w))
            if (rc != null && wc != null && can(rc, notify) && can(wc, write)) return rc to wc
        }
        for (svc in g.services) {
            if (svc.uuid.toString().substring(4, 8) in setOf("1800", "1801", "180a", "180f")) continue
            if (svc.characteristics.size > 4) continue          // a serial bridge is simple; many characteristics = some other gadget
            val rc = svc.characteristics.firstOrNull { can(it, notify) } ?: continue
            val wc = svc.characteristics.firstOrNull { can(it, write) } ?: continue
            return rc to wc
        }
        return null
    }

    override fun closeTransport() {
        ended = true; q.offer(ByteArray(0)); writeDone.release()
        runCatching { gatt?.disconnect() }; runCatching { gatt?.close() }; gatt = null
    }

    private inner class QIn : InputStream() {
        private var cur = ByteArray(0); private var pos = 0
        override fun read(): Int { val b = ByteArray(1); return if (read(b, 0, 1) < 0) -1 else b[0].toInt() and 0xFF }
        override fun read(b: ByteArray, off: Int, len: Int): Int {
            if (pos >= cur.size) { val n = q.take(); if (n.isEmpty()) { q.offer(n); return -1 }; cur = n; pos = 0 }
            val m = minOf(len, cur.size - pos); System.arraycopy(cur, pos, b, off, m); pos += m; return m
        }
    }
    private inner class GOut : OutputStream() {
        override fun write(b: Int) = write(byteArrayOf(b.toByte()), 0, 1)
        @Suppress("DEPRECATION")
        override fun write(b: ByteArray, off: Int, len: Int) {
            val g = gatt ?: throw IOException("adapter connection closed"); val c = tx ?: throw IOException("no write channel")
            val chunk = maxOf(20, mtu - 3); var i = off
            while (i < off + len) {
                if (ended) throw IOException("adapter connection closed")
                val part = b.copyOfRange(i, minOf(off + len, i + chunk))
                writeDone.drainPermits()
                c.writeType = if (noResp) android.bluetooth.BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE else android.bluetooth.BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
                c.value = part
                var sent = g.writeCharacteristic(c)
                if (!sent) { Thread.sleep(40); sent = g.writeCharacteristic(c) }
                if (!sent) throw IOException("Bluetooth write failed")
                if (!writeDone.tryAcquire(2, java.util.concurrent.TimeUnit.SECONDS)) throw IOException("Bluetooth write timed out")
                i += part.size
            }
        }
    }

    companion object {
        private val CCCD: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
        private fun u16(x: String) = "0000$x-0000-1000-8000-00805f9b34fb"
        /** Serial services of common OBD adapters: (service, notify, write). */
        val KNOWN = listOf(
            Triple(u16("fff0"), u16("fff1"), u16("fff2")),
            Triple(u16("ffe0"), u16("ffe1"), u16("ffe1")),
            Triple(u16("18f0"), u16("2af0"), u16("2af1")),
            Triple("e7810a71-73ae-499d-8c15-faa9aef0c3f2", "bef8d6c9-9c21-4c9e-b632-bd58c1009f9f", "bef8d6c9-9c21-4c9e-b632-bd58c1009f9f"),
        )
        val SERIAL_SERVICES = KNOWN.map { it.first }.toSet()
    }
}
