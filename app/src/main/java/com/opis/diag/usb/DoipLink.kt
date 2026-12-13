package com.opis.diag.usb

import android.content.Context
import android.net.ConnectivityManager
import android.net.Network
import android.net.NetworkCapabilities
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Socket

/**
 * DoIP (ISO 13400, diagnostics over Ethernet): a TCP connection to the car's DoIP entity (the gateway), port 13400.
 * The car is on an ENET cable: through a USB Ethernet adapter on the phone, or a Wi-Fi bridge. With no address given,
 * the car is found by a vehicle identification request (UDP broadcast); it answers with its VIN and its address.
 * The DoIP messages themselves are spoken by the engine (doip_bus.h), this only carries the bytes.
 */
class DoipLink(private val context: Context, private val host: String, private val port: Int = 13400) : StreamLink() {
    private var socket: Socket? = null
    /** The car's address, as given or as found. */
    var address: String = host; private set
    /** The VIN from the car's vehicle announcement, when it was found by searching. */
    var vin: String = ""; private set
    override val label: String get() = "Ethernet (DoIP)"

    /** The Ethernet network if there is one, else Wi-Fi (a bridge), else the phone's default. */
    private fun network(): Network? {
        val cm = context.getSystemService(Context.CONNECTIVITY_SERVICE) as ConnectivityManager
        @Suppress("DEPRECATION") val all = cm.allNetworks
        fun has(t: Int) = all.firstOrNull { cm.getNetworkCapabilities(it)?.hasTransport(t) == true }
        return has(NetworkCapabilities.TRANSPORT_ETHERNET) ?: has(NetworkCapabilities.TRANSPORT_WIFI)
    }

    /** Vehicle identification request (payload type 0x0001) as a broadcast; the first car that answers. */
    private fun discover(net: Network?): String? {
        val req = byteArrayOf(0x02, 0xFD.toByte(), 0x00, 0x01, 0, 0, 0, 0)
        DatagramSocket(null).use { s ->
            s.reuseAddress = true; s.broadcast = true; s.soTimeout = 700
            s.bind(InetSocketAddress(0))
            net?.bindSocket(s)
            val buf = ByteArray(512)
            repeat(3) {
                s.send(DatagramPacket(req, req.size, InetAddress.getByName("255.255.255.255"), port))
                val end = System.currentTimeMillis() + 1500
                while (System.currentTimeMillis() < end) {
                    val p = DatagramPacket(buf, buf.size)
                    try { s.receive(p) } catch (_: java.net.SocketTimeoutException) { break }
                    // vehicle announcement / identification response: type 0x0004, VIN at 8..24, logical address 25..26
                    if (p.length >= 8 + 17 && buf[2] == 0x00.toByte() && buf[3] == 0x04.toByte()) {
                        vin = String(buf, 8, 17, Charsets.US_ASCII).filter { it.isLetterOrDigit() }
                        return p.address.hostAddress
                    }
                }
            }
        }
        return null
    }

    override fun open(): String? {
        val net = network()
        val local = host == "localhost" || host.startsWith("127.")
        address = host
        if (host.isBlank()) address = runCatching { discover(net) }.getOrNull() ?: return "No car answered on the network. Is the Ethernet cable plugged " +
            "into the car with the ignition on, and the phone connected to it (USB Ethernet adapter or the bridge's Wi-Fi)?"
        return try {
            val s = (if (local) null else net?.socketFactory?.createSocket()) ?: Socket()
            s.tcpNoDelay = true
            s.connect(InetSocketAddress(address, port), 5000)
            socket = s; startReader(s.getInputStream(), s.getOutputStream()); null
        } catch (e: Exception) {
            "Could not reach the car at $address:$port. (${e.message ?: "no answer"})"
        }
    }
    override fun closeTransport() { socket?.close() }
}
