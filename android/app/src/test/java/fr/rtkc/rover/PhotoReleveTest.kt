// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Assert.assertNotEquals
import org.junit.Test
import java.util.Base64

class PhotoReleveTest {
    @Test fun lectureBornee() {
        val octets = ByteArray(8193) { it.toByte() }
        assertArrayEquals(octets, PhotoReleve.lire(octets.inputStream(), octets.size))
        assertThrows(IllegalArgumentException::class.java) {
            PhotoReleve.lire(octets.inputStream(), octets.size - 1)
        }
        assertThrows(IllegalArgumentException::class.java) {
            PhotoReleve.lire(byteArrayOf().inputStream(), octets.size)
        }
    }

    @Test fun echantillonnageDeLaDimensionLaPlusLongue() {
        assertEquals(1, PhotoReleve.facteur(1200, 1600))
        assertEquals(2, PhotoReleve.facteur(1601, 1200))
        assertEquals(4, PhotoReleve.facteur(100, 3201))
        assertEquals(2097152, PhotoReleve.facteur(Int.MAX_VALUE, 1))
        assertThrows(IllegalArgumentException::class.java) { PhotoReleve.facteur(0, 1200) }
    }

    @Test fun contratPhotoGeoPackage() {
        val octets = byteArrayOf(1, 2, 3, 0, -1)
        val p = PhotoReleve.attribut(octets)
        assertTrue(p.getString("nom").matches(Regex("[0-9a-f]{32}\\.jpg")))
        assertNotEquals(p.getString("nom"), PhotoReleve.attribut(octets).getString("nom"))
        assertArrayEquals(octets, Base64.getDecoder().decode(p.getString("contenu_base64")))
        assertThrows(IllegalArgumentException::class.java) {
            PhotoReleve.attribut(ByteArray(PhotoReleve.LIMITE_PHOTO + 1))
        }
    }

    @Test fun refusDUnRemplacementTropVolumineuxConserveLesPieces() {
        val saisie = SaisieAttributs(java.io.File("exemple.gpkg"), "limites", org.json.JSONArray(),
            Conditions(0.0, org.json.JSONObject(), org.json.JSONObject()))
        val pleine = ByteArray(PhotoReleve.LIMITE_PHOTO)
        repeat(3) { assertTrue(saisie.joindre("vue$it", pleine)) }
        val ancienne = byteArrayOf(7)
        assertTrue(saisie.joindre("vue3", ancienne))
        assertTrue(saisie.joindre("vue3", pleine))
        assertTrue(!saisie.joindre("vue4", ancienne))
        assertTrue(saisie.photos["vue3"] === pleine)
        assertTrue(!saisie.photos.containsKey("vue4"))
    }
}
