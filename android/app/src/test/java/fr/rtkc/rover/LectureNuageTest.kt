// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import java.nio.ByteBuffer
import java.nio.ByteOrder
import org.junit.Assert.*
import org.junit.Test

class LectureNuageTest {
    private fun las(
        version: Int = 2,
        format: Int = 0,
        taillePoint: Int = 20,
        legacy: Int = 2,
        etendu: Long = 2,
        vlr: ByteArray = byteArrayOf(),
    ): ByteArray {
        val taille = when (version) { 2 -> 227; 3 -> 235; else -> 375 }
        val debut = taille + vlr.size
        val b = ByteBuffer.allocate(debut + 2 * taillePoint).order(ByteOrder.LITTLE_ENDIAN)
        b.put("LASF".toByteArray(Charsets.US_ASCII))
        b.put(24, 1)
        b.put(25, version.toByte())
        b.putShort(94, taille.toShort())
        b.putInt(96, debut)
        b.putInt(100, if (vlr.isEmpty()) 0 else 1)
        b.put(104, format.toByte())
        b.putShort(105, taillePoint.toShort())
        b.putInt(107, legacy)
        if (version == 4) b.putLong(247, etendu)
        for ((a, echelle) in listOf(0.01, 0.1, 0.5).withIndex()) b.putDouble(131 + a * 8, echelle)
        for ((a, origine) in listOf(700_000.0, 6_600_000.0, 20.0).withIndex()) b.putDouble(155 + a * 8, origine)
        b.position(taille)
        b.put(vlr)
        b.putInt(debut, -250)
        b.putInt(debut + 4, 17)
        b.putInt(debut + 8, -9)
        b.putInt(debut + taillePoint, 10)
        b.putInt(debut + taillePoint + 4, -10)
        b.putInt(debut + taillePoint + 8, 50)
        return b.array()
    }

    @Test fun echellesDecalagesEtVersionsLas() {
        val traces = listOf(las(), las(3, 5, 65), las(4, 6, 30, legacy = 0), las(4, 10, 70, legacy = 0))
        for (fichier in traces) {
            val r = LectureNuage.lire(fichier.inputStream())
            assertEquals(2L, r.total)
            assertArrayEquals(doubleArrayOf(699_997.5, 6_600_001.7, 15.5), r.points[0], 1e-8)
            assertArrayEquals(doubleArrayOf(700_000.1, 6_599_999.0, 45.0), r.points[1], 1e-8)
        }
    }

    @Test fun compteLegacyNonNulPrioritairePourUnAncienFormat() {
        val r = LectureNuage.lire(las(4, 1, 28, legacy = 1, etendu = 2).inputStream())
        assertEquals(1L, r.total)
        assertEquals(1, r.points.size)
    }

    @Test fun sauteLesVlrEtRefuseLeurVarianteCompressee() {
        val vlr = ByteArray(60)
        vlr[20] = 6
        val r = LectureNuage.lire(las(vlr = vlr).inputStream())
        assertEquals(2L, r.total)
        "laszip encoded".toByteArray(Charsets.US_ASCII).copyInto(vlr, 2)
        val h = ByteBuffer.wrap(vlr).order(ByteOrder.LITTLE_ENDIAN)
        h.putShort(18, 22204)
        assertTrue(rejet(las(vlr = vlr).inputStream()).contains("LAZ"))
        assertTrue(rejet(las(format = 0x80).inputStream()).contains("LAZ"))
    }

    @Test fun refuseLesLasTronquesOuInvalides() {
        assertTrue(rejet(las().copyOf(226).inputStream()).contains("tronqué"))
        val tronque = las()
        assertTrue(rejet(tronque.copyOf(tronque.size - 1).inputStream()).contains("tronqué"))
        assertTrue(rejet(las(format = 3).inputStream()).contains("point LAS invalide"))
        assertTrue(rejet(las(4, 6, 30, legacy = 0, etendu = -1).inputStream()).contains("nombre de points"))
        assertTrue(rejet(las(vlr = ByteArray(54).apply { this[20] = 20 }).inputStream()).contains("tronqué"))
        val invalide = las()
        ByteBuffer.wrap(invalide).order(ByteOrder.LITTLE_ENDIAN).putDouble(131, Double.NaN)
        assertTrue(rejet(invalide.inputStream()).contains("Échelles"))
        val horsPlage = las()
        ByteBuffer.wrap(horsPlage).order(ByteOrder.LITTLE_ENDIAN).putDouble(155, 1e12)
        assertTrue(rejet(horsPlage.inputStream()).contains("Coordonnées"))
    }

    @Test fun xyzEspacesEtTabulations() {
        val xyz = "# fichier de mesure\r\n\r\n700000\t6600000  120\r\n  -10 2e3 -0.5"
        val r = LectureNuage.lire(xyz.byteInputStream())
        assertEquals(2L, r.total)
        assertArrayEquals(doubleArrayOf(700000.0, 6600000.0, 120.0), r.points[0], 0.0)
        assertArrayEquals(doubleArrayOf(-10.0, 2000.0, -0.5), r.points[1], 0.0)
    }

    @Test fun refuseLesXyzInvalides() {
        assertTrue(rejet("7 8\n".byteInputStream()).contains("trois coordonnées"))
        assertTrue(rejet("7 8 9 10".byteInputStream()).contains("trois coordonnées"))
        assertTrue(rejet("7 8 Infinity".byteInputStream()).contains("invalides"))
        assertTrue(rejet("7 8 1e12".byteInputStream()).contains("invalides"))
        assertTrue(rejet("7 8 erreur".byteInputStream()).contains("invalides"))
        assertTrue(rejet("0".repeat(2000).byteInputStream()).contains("trop longue"))
        assertTrue(rejet("   ".byteInputStream()).contains("aucun point"))
    }

    @Test fun conserveLesSixExtremesEnDessousDeLaLimiteMemoire() {
        val xyz = buildString {
            appendLine("-100000 0 0")
            appendLine("100000 0 0")
            appendLine("0 -100000 0")
            appendLine("0 100000 0")
            appendLine("0 0 -100000")
            repeat(50_000) { appendLine("$it 100 200") }
            appendLine("0 0 100000")
        }
        val r = LectureNuage.lire(xyz.byteInputStream())
        assertEquals(50_006L, r.total)
        assertEquals(30_000, r.points.size)
        for (axe in 0..2) {
            assertEquals(-100000.0, r.points.minOf { it[axe] }, 0.0)
            assertEquals(100000.0, r.points.maxOf { it[axe] }, 0.0)
        }
    }

    private fun rejet(source: java.io.InputStream): String =
        assertThrows(IllegalArgumentException::class.java) { LectureNuage.lire(source) }.message.orEmpty()
}
