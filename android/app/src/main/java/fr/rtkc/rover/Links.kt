package fr.rtkc.rover

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothSocket
import android.content.Context
import java.io.Closeable
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.Socket
import java.net.SocketTimeoutException
import java.util.UUID

/**
 * Liaison ouverte avec le récepteur : ses octets (NMEA, RTCM, binaire) en lecture, les corrections
 * en écriture. Ouverte et lue hors du fil principal.
 */
interface ReceiverLink : Closeable {
    val label: String

    /** Octets lus dans [buf] ; 0 : rien pendant le délai de lecture ; -1 : liaison fermée. */
    fun read(buf: ByteArray): Int

    fun write(data: ByteArray)
}

object Links {
    /** Profil série Bluetooth (SPP) : HC-05, HC-06, ESP32, récepteurs du marché. */
    val SPP: UUID = UUID.fromString("00001101-0000-1000-8000-00805F9B34FB")

    /** Ouvre la liaison choisie dans les réglages (exception avec la raison sinon). */
    fun open(ctx: Context, prefs: Prefs): ReceiverLink = when (prefs.linkKind) {
        "usb" -> UsbSerialLink.open(ctx, prefs.usbDevice, prefs.baud)
        "bt" -> BtSppLink.open(ctx, prefs.btAddress)
        "ble" -> BleUartLink.open(ctx, prefs.bleAddress)
        "tcp" -> TcpLink.open(prefs.tcpAddress)
        else -> throw IOException("liaison inconnue : ${prefs.linkKind}")
    }

    /** "hôte:port" ou "[ipv6]:port" → (hôte, port). */
    fun hostPort(s: String): Pair<String, Int> {
        val t = s.trim()
        val i = t.lastIndexOf(':')
        if (i <= 0 || i == t.length - 1) throw IOException("adresse attendue sous la forme hôte:port")
        val host = t.substring(0, i).removePrefix("[").removeSuffix("]")
        val port = t.substring(i + 1).toIntOrNull() ?: throw IOException("port invalide")
        if (port !in 1..65535) throw IOException("port invalide")
        return host to port
    }
}

/** Récepteur ou passerelle en TCP (ESP32 en Wi-Fi, ser2net, récepteur réseau). */
class TcpLink private constructor(private val socket: Socket, override val label: String) : ReceiverLink {
    private val input: InputStream = socket.getInputStream()
    private val output: OutputStream = socket.getOutputStream()

    override fun read(buf: ByteArray): Int = try {
        input.read(buf)
    } catch (e: SocketTimeoutException) {
        0
    }

    override fun write(data: ByteArray) {
        output.write(data)
        output.flush()
    }

    override fun close() {
        try { socket.close() } catch (_: IOException) { }
    }

    companion object {
        fun open(address: String): TcpLink {
            val (host, port) = Links.hostPort(address)
            val s = Socket()
            try {
                s.connect(InetSocketAddress(host, port), 10_000)
                s.tcpNoDelay = true
                s.soTimeout = 1000
            } catch (e: IOException) {
                try { s.close() } catch (_: IOException) { }
                throw e
            }
            return TcpLink(s, "TCP $host:$port")
        }
    }
}

/** Bluetooth classique (SPP), appareil appairé dans les réglages du téléphone. */
@SuppressLint("MissingPermission")
class BtSppLink private constructor(private val socket: BluetoothSocket, override val label: String) : ReceiverLink {
    private val input: InputStream = socket.inputStream
    private val output: OutputStream = socket.outputStream

    override fun read(buf: ByteArray): Int = input.read(buf)

    override fun write(data: ByteArray) {
        output.write(data)
        output.flush()
    }

    override fun close() {
        try { socket.close() } catch (_: IOException) { }
    }

    companion object {
        fun open(ctx: Context, address: String): BtSppLink {
            if (address.isEmpty()) throw IOException("aucun appareil Bluetooth choisi")
            val bm = ctx.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
            val adapter = bm.adapter ?: throw IOException("pas de Bluetooth sur ce téléphone")
            if (!adapter.isEnabled) throw IOException("Bluetooth désactivé")
            val dev = adapter.getRemoteDevice(address)
            return BtSppLink(connect(dev), "Bluetooth ${dev.name ?: address}")
        }

        /** Connexion sécurisée d'abord, puis sans chiffrement (certains modules HC-05 anciens). */
        private fun connect(dev: BluetoothDevice): BluetoothSocket {
            val secure = dev.createRfcommSocketToServiceRecord(Links.SPP)
            try {
                secure.connect()
                return secure
            } catch (e: IOException) {
                try { secure.close() } catch (_: IOException) { }
            }
            val plain = dev.createInsecureRfcommSocketToServiceRecord(Links.SPP)
            try {
                plain.connect()
            } catch (e: IOException) {
                try { plain.close() } catch (_: IOException) { }
                // Beaucoup de récepteurs récents ne parlent que Bluetooth LE (réglage d'usine de
                // l'ArduSimple RTK Smart Antenna, par exemple) : le dire plutôt que l'erreur brute.
                throw IOException("connexion Bluetooth classique refusée : si l'appareil n'est qu'en Bluetooth LE, choisir « Bluetooth LE » dans Récepteur GNSS")
            }
            return plain
        }
    }
}
