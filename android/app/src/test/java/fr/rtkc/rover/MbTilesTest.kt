// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream

class MbTilesTest {
    @Test
    fun inverseLaLigneTmsSansChangerLesColonnes() {
        assertEquals(2, MbTilesGrille.ligne(3, 5, 5, true))
        assertEquals(5, MbTilesGrille.ligne(3, 5, 5, false))
        assertEquals(0, MbTilesGrille.ligne(0, 0, 0, true))
        assertEquals(0, MbTilesGrille.ligne(22, 0, (1 shl 22) - 1, true))
    }

    @Test
    fun refuseLesCoordonneesHorsGrille() {
        assertNull(MbTilesGrille.ligne(-1, 0, 0, true))
        assertNull(MbTilesGrille.ligne(23, 0, 0, false))
        assertNull(MbTilesGrille.ligne(3, 8, 0, true))
        assertNull(MbTilesGrille.ligne(3, 0, -1, false))
        assertNull(MbTilesGrille.ligne(3, 0, 8, true))
    }

    @Test
    fun litLesFormatsEtLeSchema() {
        assertTrue(MbTilesGrille.tms(null))
        assertTrue(MbTilesGrille.tms(" TMS "))
        assertFalse(MbTilesGrille.tms("xyz"))
        assertThrows(IllegalArgumentException::class.java) { MbTilesGrille.tms("autre") }
        for (format in listOf("png", "JPEG", "jpg", " WebP ")) assertTrue(MbTilesGrille.formatRaster(format))
        assertFalse(MbTilesGrille.formatRaster("pbf"))
        assertFalse(MbTilesGrille.formatRaster(null))
    }

    @Test
    fun centreSurLesMetadonneesOuSurLaPremiereTuile() {
        assertEquals(MbTilesGrille.Vue(46.5, 3.0, 12.0), MbTilesGrille.vue("3,46.5,20", 8, 129, 165, true, 12))
        val tms = MbTilesGrille.vue(null, 2, 1, 3, true, 12)
        val xyz = MbTilesGrille.vue("NaN,91,9", 2, 1, 0, false, 12)
        assertEquals(tms, xyz)
        assertEquals(-45.0, xyz.lon, 0.0001)
        assertEquals(79.1713, xyz.lat, 0.0001)
        assertEquals(2.0, xyz.zoom, 0.0)
    }

    @Test
    fun copieParBlocsEtRefuseLeDepassement() {
        val contenu = ByteArray(150_000) { (it % 239).toByte() }
        val production = ByteArrayOutputStream()
        MbTilesGrille.copier(contenu.inputStream(), production, contenu.size.toLong())
        assertArrayEquals(contenu, production.toByteArray())
        val refuse = ByteArrayOutputStream()
        assertThrows(IllegalArgumentException::class.java) {
            MbTilesGrille.copier(contenu.inputStream(), refuse, 100_000)
        }
        assertEquals(65_536, refuse.size())
    }
}
