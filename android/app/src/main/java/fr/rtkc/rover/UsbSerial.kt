package fr.rtkc.rover

import android.content.Context
import android.hardware.usb.UsbConstants
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbEndpoint
import android.hardware.usb.UsbInterface
import android.hardware.usb.UsbManager
import android.os.SystemClock
import java.io.IOException

/**
 * Récepteur en USB (câble OTG) : pilotes CDC-ACM (u-blox F9P en USB natif, CH343, CH9102,
 * ESP32-S3), Silicon Labs CP210x, WCH CH340/CH341 et FTDI, par l'API USB hôte d'Android. Séquences
 * de commande identiques à celles de l'application web (`rover-links.js`).
 */
class UsbSerialLink private constructor(
    private val conn: UsbDeviceConnection,
    private val dev: UsbDevice,
    private val driver: Driver,
    private val claimed: List<UsbInterface>,
    private val epIn: UsbEndpoint,
    private val epOut: UsbEndpoint,
    private val ctlIndex: Int,
) : ReceiverLink {
    enum class Driver(val title: String) {
        CDC("CDC-ACM"), CP210X("Silicon Labs CP210x"), CH34X("WCH CH340/CH341"), FTDI("FTDI"),
        PL2303("Prolific PL2303"),
    }

    override val label: String = "${dev.productName ?: "USB " + ident(dev)} (${driver.title})"

    @Volatile private var closed = false
    private val packet = maxOf(epIn.maxPacketSize, 8)
    private val raw = ByteArray(maxOf(packet * 8, 4096))
    private var quickFailures = 0

    override fun read(buf: ByteArray): Int {
        if (closed) return -1
        val t0 = SystemClock.elapsedRealtime()
        val n = conn.bulkTransfer(epIn, raw, minOf(raw.size, buf.size), 500)
        if (closed) return -1
        if (n < 0) {
            // -1 : délai écoulé, ou appareil débranché (rendu aussitôt, à répétition).
            if (SystemClock.elapsedRealtime() - t0 < 50) {
                if (++quickFailures >= 5) throw IOException("récepteur USB débranché")
            } else {
                quickFailures = 0
            }
            return 0
        }
        quickFailures = 0
        return if (driver == Driver.FTDI) {
            UsbMath.ftdiStrip(raw, n, packet, buf)
        } else {
            System.arraycopy(raw, 0, buf, 0, n)
            n
        }
    }

    override fun write(data: ByteArray) {
        var off = 0
        while (off < data.size) {
            val len = minOf(data.size - off, 16 * 1024)
            val n = conn.bulkTransfer(epOut, data, off, len, 1000)
            if (n <= 0) throw IOException("écriture USB refusée")
            off += n
        }
    }

    override fun close() {
        if (closed) return
        closed = true
        if (driver == Driver.CP210X) ctl(conn, 0x41, 0x00, 0x0000, ctlIndex, null)
        for (i in claimed) conn.releaseInterface(i)
        conn.close()
    }

    companion object {
        /** "vvvv:pppp" en hexadécimal. */
        fun ident(d: UsbDevice) = "%04x:%04x".format(d.vendorId, d.productId)

        fun driverFor(d: UsbDevice): Driver? {
            for (i in 0 until d.interfaceCount) {
                if (d.getInterface(i).interfaceClass == UsbConstants.USB_CLASS_CDC_DATA) return Driver.CDC
            }
            return when (d.vendorId) {
                0x10c4 -> Driver.CP210X
                0x1a86 -> Driver.CH34X
                0x0403 -> Driver.FTDI
                0x067b -> Driver.PL2303
                else -> null
            }
        }

        /** Récepteurs USB branchés, utilisables par un pilote. */
        fun candidates(ctx: Context): List<UsbDevice> {
            val um = ctx.getSystemService(Context.USB_SERVICE) as UsbManager
            return um.deviceList.values.filter { driverFor(it) != null }.sortedBy { it.deviceName }
        }

        /** Appareil voulu ("vvvv:pppp"), ou le seul récepteur branché. */
        fun find(ctx: Context, wanted: String): UsbDevice? {
            val all = candidates(ctx)
            return all.firstOrNull { ident(it) == wanted } ?: all.singleOrNull()
        }

        fun open(ctx: Context, wanted: String, baud: Int): UsbSerialLink {
            val um = ctx.getSystemService(Context.USB_SERVICE) as UsbManager
            val dev = find(ctx, wanted) ?: throw IOException("aucun récepteur USB branché")
            val driver = driverFor(dev) ?: throw IOException("adaptateur USB non reconnu (${ident(dev)})")
            if (driver == Driver.PL2303) throw IOException("adaptateur Prolific PL2303 non pris en charge")
            if (!um.hasPermission(dev)) throw IOException("autorisation USB à donner : « Choisir » le récepteur dans l'application")
            val conn = um.openDevice(dev) ?: throw IOException("ouverture USB refusée")
            val claimed = ArrayList<UsbInterface>()
            try {
                val data: UsbInterface
                var ctlIndex: Int
                if (driver == Driver.CDC) {
                    data = (0 until dev.interfaceCount).map { dev.getInterface(it) }
                        .first { it.interfaceClass == UsbConstants.USB_CLASS_CDC_DATA }
                    val comm = (0 until dev.interfaceCount).map { dev.getInterface(it) }
                        .firstOrNull { it.interfaceClass == UsbConstants.USB_CLASS_COMM }
                    ctlIndex = comm?.id ?: -1
                    if (comm != null && conn.claimInterface(comm, true)) claimed += comm
                } else {
                    data = dev.getInterface(0)
                    ctlIndex = data.id
                }
                if (!conn.claimInterface(data, true)) throw IOException("interface USB occupée")
                claimed += data
                var epIn: UsbEndpoint? = null
                var epOut: UsbEndpoint? = null
                for (k in 0 until data.endpointCount) {
                    val e = data.getEndpoint(k)
                    if (e.type != UsbConstants.USB_ENDPOINT_XFER_BULK) continue
                    if (e.direction == UsbConstants.USB_DIR_IN) epIn = epIn ?: e else epOut = epOut ?: e
                }
                if (epIn == null || epOut == null) throw IOException("points d'accès USB introuvables")
                init(conn, dev, driver, ctlIndex, baud)
                return UsbSerialLink(conn, dev, driver, claimed, epIn, epOut, ctlIndex)
            } catch (e: Exception) {
                for (i in claimed) conn.releaseInterface(i)
                conn.close()
                throw if (e is IOException) e else IOException(e.message ?: e.toString())
            }
        }

        private fun ctl(c: UsbDeviceConnection, type: Int, req: Int, value: Int, index: Int, data: ByteArray?): Int =
            c.controlTransfer(type, req, value, index, data, data?.size ?: 0, 1000)

        private fun out(c: UsbDeviceConnection, type: Int, req: Int, value: Int, index: Int, data: ByteArray? = null) {
            if (ctl(c, type, req, value, index, data) < 0) {
                throw IOException("commande USB 0x%02x refusée".format(req))
            }
        }

        private fun vin(c: UsbDeviceConnection, req: Int, value: Int, index: Int) {
            val b = ByteArray(2)
            if (c.controlTransfer(0xc0, req, value, index, b, 2, 1000) < 0) {
                throw IOException("lecture USB 0x%02x refusée".format(req))
            }
        }

        private fun ch34xBaud(c: UsbDeviceConnection, baud: Int) {
            val (r1312, r0f2c) = UsbMath.ch34xBaud(baud)
            out(c, 0x40, 0x9a, 0x1312, r1312)
            out(c, 0x40, 0x9a, 0x0f2c, r0f2c)
        }

        /** Débit, 8 bits, sans parité, 1 bit d'arrêt, DTR et RTS levés. */
        private fun init(c: UsbDeviceConnection, d: UsbDevice, driver: Driver, ctlIndex: Int, baud: Int) {
            when (driver) {
                Driver.CDC -> if (ctlIndex >= 0) {
                    // Un récepteur en USB natif ignore souvent le débit : un refus n'empêche rien.
                    ctl(c, 0x21, 0x20, 0, ctlIndex, UsbMath.cdcLineCoding(baud))
                    ctl(c, 0x21, 0x22, 0x0003, ctlIndex, null)
                }
                Driver.CP210X -> {
                    out(c, 0x41, 0x00, 0x0001, ctlIndex)
                    out(c, 0x41, 0x07, 0x0303, ctlIndex)
                    out(c, 0x41, 0x1e, 0, ctlIndex, UsbMath.le32(baud))
                    out(c, 0x41, 0x03, 0x0800, ctlIndex)
                }
                Driver.CH34X -> {
                    vin(c, 0x5f, 0, 0)
                    out(c, 0x40, 0xa1, 0, 0)
                    ch34xBaud(c, baud)
                    vin(c, 0x95, 0x2518, 0)
                    out(c, 0x40, 0x9a, 0x2518, 0x00c3)
                    vin(c, 0x95, 0x0706, 0)
                    out(c, 0x40, 0xa1, 0x501f, 0xd90a)
                    ch34xBaud(c, baud)
                    out(c, 0x40, 0xa4, 0x20.or(0x40).inv() and 0xffff, 0)
                    vin(c, 0x95, 0x0706, 0)
                }
                Driver.FTDI -> {
                    val major = d.version.substringBefore('.').toIntOrNull() ?: 0
                    val withPort = major in 7..9 || d.interfaceCount > 1
                    out(c, 0x40, 0x00, 0x0000, 1)
                    out(c, 0x40, 0x01, 0x0303, 1)
                    val (value, index) = UsbMath.ftdiBaud(baud, withPort)
                    out(c, 0x40, 0x03, value, index)
                    out(c, 0x40, 0x04, 0x0008, 1)
                }
                Driver.PL2303 -> throw IOException("adaptateur Prolific PL2303 non pris en charge")
            }
        }
    }
}
