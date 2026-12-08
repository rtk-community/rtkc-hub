package fr.rtkc.rover

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.BluetoothStatusCodes
import android.content.Context
import android.os.Build
import java.io.IOException
import java.util.UUID
import java.util.concurrent.CountDownLatch
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.Semaphore
import java.util.concurrent.TimeUnit

/**
 * Bluetooth basse consommation : profils série courants (Nordic UART des ESP32 et de nombreux
 * récepteurs, HM-10, Microchip Transparent UART, u-blox SPS). MTU négocié jusqu'à 247 octets ;
 * une écriture GATT à la fois, comme l'exige Android.
 */
@SuppressLint("MissingPermission")
class BleUartLink private constructor(ctx: Context, private val address: String) : ReceiverLink {
    data class Profile(val name: String, val service: UUID, val notify: UUID, val write: UUID)

    companion object {
        val PROFILES = listOf(
            Profile(
                "Nordic UART",
                UUID.fromString("6e400001-b5a3-f393-e0a9-e50e24dcca9e"),
                UUID.fromString("6e400003-b5a3-f393-e0a9-e50e24dcca9e"),
                UUID.fromString("6e400002-b5a3-f393-e0a9-e50e24dcca9e"),
            ),
            Profile(
                "HM-10 / CC254x",
                UUID.fromString("0000ffe0-0000-1000-8000-00805f9b34fb"),
                UUID.fromString("0000ffe1-0000-1000-8000-00805f9b34fb"),
                UUID.fromString("0000ffe1-0000-1000-8000-00805f9b34fb"),
            ),
            Profile(
                "Microchip Transparent UART",
                UUID.fromString("49535343-fe7d-4ae5-8fa9-9fafd205e455"),
                UUID.fromString("49535343-1e4d-4bd9-ba61-23c647249616"),
                UUID.fromString("49535343-8841-43f4-a8d4-ecbe34729bb3"),
            ),
            Profile(
                "u-blox SPS",
                UUID.fromString("2456e1b9-26e2-8f83-e744-f34f01e9d701"),
                UUID.fromString("2456e1b9-26e2-8f83-e744-f34f01e9d703"),
                UUID.fromString("2456e1b9-26e2-8f83-e744-f34f01e9d703"),
            ),
        )
        private val CCCD: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")
        private val EOF = ByteArray(0)

        fun open(ctx: Context, address: String): BleUartLink {
            if (address.isEmpty()) throw IOException("aucun appareil Bluetooth LE choisi")
            val l = BleUartLink(ctx, address)
            try {
                l.connect()
            } catch (e: Exception) {
                l.close()
                throw if (e is IOException) e else IOException(e.message ?: e.toString())
            }
            return l
        }
    }

    private val app = ctx.applicationContext
    private var gatt: BluetoothGatt? = null
    private val ready = CountDownLatch(1)
    private val incoming = LinkedBlockingQueue<ByteArray>()
    private val writeDone = Semaphore(0)
    @Volatile private var failure: String? = null
    @Volatile private var writeStatus = BluetoothGatt.GATT_SUCCESS
    @Volatile private var mtu = 23
    @Volatile private var closed = false
    private var tx: BluetoothGattCharacteristic? = null
    private var rx: BluetoothGattCharacteristic? = null
    private var profile: Profile? = null
    private var pending: ByteArray? = null
    private var pendingOff = 0
    override var label: String = "Bluetooth LE $address"
        private set

    /** Les rappels GATT tournent sur un fil du système : une exception y arrêterait l'application. */
    private fun guarded(block: () -> Unit) {
        try {
            block()
        } catch (e: Exception) {
            fail("Bluetooth LE : ${e.message ?: e.javaClass.simpleName}")
        }
    }

    private val callback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) = guarded {
            if (newState == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) {
                if (!g.requestMtu(247)) g.discoverServices()
            } else if (newState == BluetoothProfile.STATE_DISCONNECTED || status != BluetoothGatt.GATT_SUCCESS) {
                fail("Bluetooth LE déconnecté (état $status)")
            }
        }

        override fun onMtuChanged(g: BluetoothGatt, m: Int, status: Int) = guarded {
            if (status == BluetoothGatt.GATT_SUCCESS) mtu = m
            g.discoverServices()
        }

        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) = guarded { servicesDiscovered(g) }

        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, status: Int) = guarded {
            if (d.uuid == CCCD) {
                if (status == BluetoothGatt.GATT_SUCCESS) ready.countDown() else fail("abonnement refusé ($status)")
            }
        }

        // Android 13 et suivants : la valeur arrive en paramètre (l'ancienne forme n'est plus appelée).
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) {
            if (value.isNotEmpty()) incoming.offer(value.copyOf())
        }

        @Deprecated("Android 12 et antérieurs")
        @Suppress("DEPRECATION")
        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic) {
            val v = c.value ?: return
            if (v.isNotEmpty()) incoming.offer(v.copyOf())
        }

        override fun onCharacteristicWrite(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) {
            writeStatus = status
            writeDone.release()
        }
    }

    private fun servicesDiscovered(g: BluetoothGatt) {
        for (p in PROFILES) {
            val s = g.getService(p.service) ?: continue
            val t = s.getCharacteristic(p.notify) ?: continue
            val r = s.getCharacteristic(p.write) ?: continue
            profile = p
            tx = t
            rx = r
            break
        }
        val t = tx ?: return fail("aucun service série connu sur cet appareil")
        g.setCharacteristicNotification(t, true)
        val d = t.getDescriptor(CCCD) ?: return ready.countDown()
        val v = if (t.properties and BluetoothGattCharacteristic.PROPERTY_NOTIFY != 0) {
            BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
        } else {
            BluetoothGattDescriptor.ENABLE_INDICATION_VALUE
        }
        if (!writeDescriptor(g, d, v)) fail("abonnement aux notifications refusé")
    }

    private fun fail(msg: String) {
        if (failure == null) failure = msg
        ready.countDown()
        incoming.offer(EOF)
        writeDone.release()
    }

    private fun connect() {
        val bm = app.getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
        val adapter = bm.adapter ?: throw IOException("pas de Bluetooth sur ce téléphone")
        if (!adapter.isEnabled) throw IOException("Bluetooth désactivé")
        val dev = adapter.getRemoteDevice(address)
        gatt = dev.connectGatt(app, false, callback, BluetoothDevice.TRANSPORT_LE)
        if (!ready.await(20, TimeUnit.SECONDS)) throw IOException("délai de connexion Bluetooth LE dépassé")
        failure?.let { throw IOException(it) }
        label = "Bluetooth LE ${dev.name ?: address} (${profile?.name ?: "?"}, MTU $mtu)"
    }

    override fun read(buf: ByteArray): Int {
        var p = pending
        if (p == null) {
            val v = incoming.poll(500, TimeUnit.MILLISECONDS) ?: return if (closed) -1 else 0
            if (v === EOF) {
                // La raison (déconnexion, abonnement refusé…) plutôt qu'un simple « liaison fermée ».
                failure?.let { throw IOException(it) }
                return -1
            }
            p = v
            pending = v
            pendingOff = 0
        }
        val n = minOf(buf.size, p.size - pendingOff)
        System.arraycopy(p, pendingOff, buf, 0, n)
        pendingOff += n
        if (pendingOff >= p.size) pending = null
        return n
    }

    override fun write(data: ByteArray) {
        val g = gatt ?: throw IOException("Bluetooth LE fermé")
        val c = rx ?: throw IOException("Bluetooth LE sans caractéristique d'écriture")
        val noResponse = c.properties and BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE != 0
        val type = if (noResponse) BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE else BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
        // Android 14 et suivants négocient l'ATT MTU à 517 quelle que soit la demande : MTU − 3
        // ferait 514 octets, or une valeur GATT n'en dépasse jamais 512 (Android lève alors
        // IllegalArgumentException, ce qui arrêtait l'application dès les premières corrections).
        val chunk = (mtu - 3).coerceIn(20, 512)
        var off = 0
        while (off < data.size) {
            if (closed || failure != null) throw IOException(failure ?: "Bluetooth LE fermé")
            val part = data.copyOfRange(off, minOf(off + chunk, data.size))
            writeDone.drainPermits()
            val accepted = try {
                writeCharacteristic(g, c, part, type)
            } catch (e: RuntimeException) {
                throw IOException("écriture Bluetooth LE refusée (${e.message})")
            }
            if (!accepted) throw IOException("écriture Bluetooth LE refusée")
            if (!writeDone.tryAcquire(2, TimeUnit.SECONDS)) throw IOException("écriture Bluetooth LE sans réponse")
            if (writeStatus != BluetoothGatt.GATT_SUCCESS) throw IOException("écriture Bluetooth LE en échec ($writeStatus)")
            off += part.size
        }
    }

    @Suppress("DEPRECATION")
    private fun writeCharacteristic(g: BluetoothGatt, c: BluetoothGattCharacteristic, v: ByteArray, type: Int): Boolean =
        if (Build.VERSION.SDK_INT >= 33) {
            g.writeCharacteristic(c, v, type) == BluetoothStatusCodes.SUCCESS
        } else {
            c.writeType = type
            c.value = v
            g.writeCharacteristic(c)
        }

    @Suppress("DEPRECATION")
    private fun writeDescriptor(g: BluetoothGatt, d: BluetoothGattDescriptor, v: ByteArray): Boolean =
        if (Build.VERSION.SDK_INT >= 33) {
            g.writeDescriptor(d, v) == BluetoothStatusCodes.SUCCESS
        } else {
            d.value = v
            g.writeDescriptor(d)
        }

    override fun close() {
        closed = true
        incoming.offer(EOF)
        writeDone.release()
        gatt?.let {
            try {
                it.disconnect()
                it.close()
            } catch (_: Exception) { }
        }
        gatt = null
    }
}
