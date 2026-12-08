package fr.rtkc.rover

/**
 * Calculs des pilotes USB série, sans Android (essayés sur la JVM) : mêmes valeurs que
 * l'application web (`rover-links.js`), usb-serial-for-android et le pilote Linux.
 */
object UsbMath {
    fun le32(n: Int) = byteArrayOf(n.toByte(), (n ushr 8).toByte(), (n ushr 16).toByte(), (n ushr 24).toByte())

    /** SET_LINE_CODING (CDC-ACM) : débit, 1 bit d'arrêt, sans parité, 8 bits. */
    fun cdcLineCoding(baud: Int): ByteArray = le32(baud) + byteArrayOf(0, 0, 8)

    /** Registres 0x1312 et 0x0F2C d'un CH340/CH341 ; bit 7 : pas d'attente d'un paquet plein. */
    fun ch34xBaud(baud: Int): Pair<Int, Int> {
        var factor: Long
        var divisor: Int
        if (baud == 921600) {
            divisor = 7
            factor = 0xf300
        } else {
            factor = 1532620800L / baud
            divisor = 3
            while (factor > 0xfff0 && divisor > 0) {
                factor = factor shr 3
                divisor--
            }
            require(factor <= 0xfff0) { "débit non pris en charge par le CH34x : $baud" }
            factor = 0x10000 - factor
        }
        divisor = divisor or 0x80
        return (((factor and 0xff00).toInt()) or divisor) to (factor and 0xff).toInt()
    }

    /** Diviseur FTDI (horloge de 3 MHz, huitièmes codés) : (value, index). */
    fun ftdiBaud(baud: Int, withPort: Boolean): Pair<Int, Int> {
        var div: Int
        val sub: Int
        when {
            baud >= 2_500_000 -> { div = 0; sub = 0 }
            baud >= 1_750_000 -> { div = 1; sub = 0 }
            else -> {
                div = 48_000_000 / baud
                div = (div + 1) shr 1
                sub = div and 7
                div = div shr 3
                require(div <= 0x3fff) { "débit trop faible pour le FTDI : $baud" }
            }
        }
        val frac = intArrayOf(0, 0xc000, 0x8000, 0, 0x4000, 0x4000, 0x8000, 0xc000)[sub]
        var index = if (sub == 3 || sub >= 5) 1 else 0
        if (withPort) index = (index shl 8) or 1
        return (div or frac) to index
    }

    /** Retire les deux octets d'état placés par le FTDI en tête de chaque paquet USB. */
    fun ftdiStrip(src: ByteArray, len: Int, packet: Int, dst: ByteArray): Int {
        var o = 0
        var i = 0
        while (i < len) {
            val end = minOf(i + packet, len)
            var j = i + 2
            while (j < end && o < dst.size) {
                dst[o++] = src[j++]
            }
            i += packet
        }
        return o
    }
}
