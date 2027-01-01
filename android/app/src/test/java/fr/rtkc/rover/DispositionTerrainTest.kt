// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.junit.Assert.*
import org.junit.Test

class DispositionTerrainTest {
    @Test fun portraitEtPetiteFenetre() {
        for (h in listOf(320, 480, 640, 800)) {
            val d = DispositionTerrain(320, h, 1f)
            assertFalse(d.lateral)
            assertTrue(d.enteteMax + d.commandesMax <= h * 0.71)
            assertTrue(d.outilsCompacts)
        }
    }

    @Test fun paysageEtTablette() {
        for (largeur in listOf(600, 640, 800, 1280)) {
            val d = DispositionTerrain(largeur, 360, 1f)
            assertTrue(d.lateral)
            assertTrue(d.panneau in 300..400)
            assertTrue(largeur - d.panneau >= 300)
        }
        assertFalse(DispositionTerrain(700, 900, 1f).lateral)
    }

    @Test fun etatEtOutilsSansRecouvrement() {
        for (w in listOf(240, 280, 320, 360, 411, 600, 800, 1280))
            for (h in listOf(320, 480, 640, 960))
                for (taille in listOf(1f, 1.5f, 2f)) {
                    val d = DispositionTerrain(w, h, taille)
                    assertTrue(d.largeurEtat + d.largeurOutils + 20 <= d.largeurCarte)
                    assertTrue(d.largeurEtat >= 48 && d.largeurOutils >= 48)
                }
    }

    @Test fun agrandissementDuTexte() {
        assertTrue(DispositionTerrain(280, 640, 1f).empiler)
        assertFalse(DispositionTerrain(360, 640, 1f).empiler)
        assertTrue(DispositionTerrain(360, 640, 2f).empiler)
        assertTrue(DispositionTerrain(720, 360, 1.5f).empiler)
    }
}
