package fr.rtkc.rover

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** Mêmes valeurs que l'application web (scripts/rover-pwa-check.mjs) et le pilote Linux. */
class UsbMathTest {
    @Test
    fun codageDeLigneCdc() {
        assertArrayEquals(byteArrayOf(0x00, 0xc2.toByte(), 0x01, 0x00, 0, 0, 8), UsbMath.cdcLineCoding(115200))
    }

    /** Registre 0x1312 calculé par l'algorithme actuel du pilote Linux (prescaler et diviseur). */
    private fun linuxCh341(speed: Int): Int {
        val clk = 48_000_000L
        fun clkDiv(ps: Int, fact: Int) = 1L shl (12 - 3 * ps - fact)
        fun minRate(ps: Int) = clk.toDouble() / (clkDiv(ps, 1) * 512)
        var fact = 1
        var ps = 3
        while (ps >= 0 && speed <= minRate(ps)) ps--
        var cd = clkDiv(ps, fact)
        var div = (clk / (cd * speed)).toInt()
        if (div < 9 || div > 255) {
            div /= 2
            cd *= 2
            fact = 0
        }
        if (16 * clk / (cd * div) - 16L * speed >= 16L * speed - 16 * clk / (cd * (div + 1))) div++
        if (fact == 1 && div % 2 == 0) {
            div /= 2
            fact = 0
        }
        return (((0x100 - div) shl 8) or (fact shl 2) or ps) or 0x80
    }

    @Test
    fun debitsCh34xIdentiquesAuPiloteLinux() {
        for (b in listOf(9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600)) {
            assertEquals("CH34x à $b", linuxCh341(b), UsbMath.ch34xBaud(b).first)
        }
        assertEquals(0xcc83 to 0x08, UsbMath.ch34xBaud(115200))
        assertEquals(0xb282 to 0x0c, UsbMath.ch34xBaud(9600))
    }

    @Test
    fun diviseursFtdi() {
        assertEquals(0x001a to 0, UsbMath.ftdiBaud(115200, false))
        assertEquals(0x4138 to 0, UsbMath.ftdiBaud(9600, false))
        assertEquals(0xc04e to 0, UsbMath.ftdiBaud(38400, false))
        assertEquals(0x8003 to 0, UsbMath.ftdiBaud(921600, false))
        assertEquals(0x001a to 0x0001, UsbMath.ftdiBaud(115200, true))
        val frac = doubleArrayOf(0.0, 0.5, 0.25, 0.125, 0.375, 0.625, 0.75, 0.875)
        for (b in listOf(9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600)) {
            val (v, i) = UsbMath.ftdiBaud(b, false)
            val d = (v and 0x3fff) + frac[(v shr 14) or ((i and 1) shl 2)]
            assertTrue("FTDI à $b", Math.abs(3_000_000 / d / b - 1) < 0.03)
        }
    }

    @Test
    fun octetsDEtatFtdiRetires() {
        val raw = byteArrayOf(0x01, 0x60) + ByteArray(62) { it.toByte() } + byteArrayOf(0x01, 0x60, 0xaa.toByte(), 0xbb.toByte())
        val out = ByteArray(4096)
        val n = UsbMath.ftdiStrip(raw, raw.size, 64, out)
        assertEquals(64, n)
        assertEquals(61.toByte(), out[61])
        assertEquals(0xaa.toByte(), out[62])
        assertEquals(0, UsbMath.ftdiStrip(byteArrayOf(0x01, 0x60), 2, 64, out))
    }
}
