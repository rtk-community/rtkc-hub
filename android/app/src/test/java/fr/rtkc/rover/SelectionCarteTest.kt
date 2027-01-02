// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import fr.rtkc.rover.SelectionCarte.Pixel
import org.junit.Assert.assertEquals
import org.junit.Test

class SelectionCarteTest {
    @Test fun pointEtLigne() {
        val ligne = listOf(Pixel(10.0, 0.0), Pixel(10.0, 20.0))
        assertEquals(5.0, SelectionCarte.distance(Pixel(7.0, -4.0), "ligne", ligne), 1e-9)
        assertEquals(3.0, SelectionCarte.distance(Pixel(7.0, 10.0), "ligne", ligne), 1e-9)
        assertEquals(13.0, SelectionCarte.distance(Pixel(5.0, 12.0), "point", listOf(Pixel(0.0, 0.0))), 1e-9)
        assertEquals(4.0, SelectionCarte.distance(Pixel(14.0, 0.0), "ligne", listOf(ligne.first(), ligne.first())), 1e-9)
    }

    @Test fun surfaceConcaveEtDernierSegment() {
        val surface = listOf(Pixel(0.0, 0.0), Pixel(10.0, 0.0), Pixel(10.0, 4.0), Pixel(4.0, 4.0),
            Pixel(4.0, 10.0), Pixel(0.0, 10.0))
        assertEquals(0.0, SelectionCarte.distance(Pixel(2.0, 5.0), "surface", surface), 1e-9)
        assertEquals(3.0, SelectionCarte.distance(Pixel(7.0, 7.0), "surface", surface), 1e-9)
        assertEquals(1.0, SelectionCarte.distance(Pixel(-1.0, 6.0), "surface", surface), 1e-9)
        assertEquals(0.0, SelectionCarte.distance(Pixel(0.0, 6.0), "surface", surface), 1e-9)
    }

    @Test fun objetsSuperposesEtTolerance() {
        val pointTouche = Pixel(6.0, 6.0)
        val objets = linkedMapOf(
            "point bas" to Pixel(6.0, 6.0),
            "point voisin" to Pixel(6.0, 7.0),
            "point haut" to Pixel(6.0, 6.0),
            "hors rayon" to Pixel(6.0, 8.0),
        )
        val resultats = SelectionCarte.proches(objets.keys.toList(), 1.0) {
            SelectionCarte.distance(pointTouche, "point", listOf(objets.getValue(it)))
        }
        assertEquals(listOf("point haut", "point bas", "point voisin"), resultats)
    }
}
