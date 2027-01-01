// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.junit.Assert.*
import org.junit.Test

class IsoXmlTerrainTest {
    private val carre = ParcelleTerrain("ex", "Pré <A> & \"B\"", "Parcelle", listOf(
        PointPlan(0.0, 0.0), PointPlan(100.0, 0.0), PointPlan(100.0, 100.0), PointPlan(0.0, 100.0)))
    private fun xml(liste: List<ParcelleTerrain>) = IsoXmlTerrain.ecrire(liste) {
        (46 + it.n / 10000) to (2 + it.e / 10000)
    }
    private fun lire(texte: String) = IsoXmlTerrain.lire(texte.byteInputStream()) { lat, lon ->
        PointPlan((lon - 2) * 10000, (lat - 46) * 10000)
    }

    @Test fun contourEtAttributs() {
        val texte = xml(listOf(carre))
        assertTrue(texte.contains("D=\"10000\""))
        assertTrue(texte.contains("C=\"46.000000000\" D=\"2.010000000\""))
        val retour = lire(texte).single()
        assertEquals(carre.nom, retour.nom)
        assertEquals(4, retour.points.size)
        assertEquals(10000.0, retour.aireM2, 1e-6)
        assertNotEquals(carre.id, retour.id)
    }

    @Test fun parcellesActivesUniquement() {
        val enfants = RegistreParcelles.diviser(carre,
            listOf(PointPlan(0.0, 0.0), PointPlan(1.0, 0.0)), "0,215", "0,785")
        val registre = ExportParcelles.lire(ExportParcelles.stocker(listOf(carre) + enfants))
        val relues = lire(xml(RegistreParcelles.actives(registre)))
        assertEquals(2, relues.size)
        assertEquals(2150.0, relues.first().aireM2, 0.001)
        assertEquals(7850.0, relues.last().aireM2, 0.001)
        assertEquals(listOf(carre), RegistreParcelles.annuler(registre, enfants.first()))
    }

    @Test fun aucunTrouOuMorceauOmis() {
        val fichier = xml(listOf(carre))
        for (invalide in listOf(
            fichier.replace("</PLN>", "<LSG A=\"2\"/></PLN>"),
            fichier.replace("</PFD>", "<PLN A=\"1\"/></PFD>"),
            fichier.replace("VersionMajor=\"4\"", "VersionMajor=\"3\""),
            fichier.replace("</ISO11783_TaskData>", "<XFR/></ISO11783_TaskData>"),
            fichier.replaceFirst("46.000000000", "46.000100000"),
            fichier.replace("C=\"46.", "C=\"99."),
        )) assertTrue(runCatching { lire(invalide) }.isFailure)
        assertTrue(runCatching { xml(listOf(carre.copy(nature = "Mare"))) }.isFailure)
        assertTrue(runCatching { xml(listOf(carre.copy(nom = "x".repeat(33)))) }.isFailure)
    }
}
