// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test

class RechercheObjetsTest {
    private val couche = JSONObject("""{
      "nom":"reperes","champs":[
        {"nom":"nom","type":"texte"},{"nom":"secteur","type":"liste"},
        {"nom":"mesure","type":"nombre"},{"nom":"accessible","type":"case"},{"nom":"photo","type":"photo"}
      ]
    }""")

    private val premier = repere(12, "Repère œil", "Étage sud", 18.5, true)
    private val second = repere(112, "Repère œil", "Allée nord", 6.0, false)
    private val sansNom = repere(31, null, null, null, null)
    private val liste = RechercheObjets(couche, listOf(premier, second, sansNom))

    @Test fun filtreNomEtAttributsSansCasseNiAccents() {
        assertEquals(listOf(12L, 112L), liste.chercher("RÉPERE OEIL").map { it.numero })
        assertSame(second, liste.chercher("  nord      repère   ").single().objet)
        assertSame(premier, liste.chercher("ETAGE 18,5 OUI").single().objet)
        assertSame(second, liste.chercher("allee NON").single().objet)
        assertTrue(liste.chercher("photo_interne").isEmpty())
        assertTrue(liste.chercher("technique HORS").isEmpty())
        assertTrue(liste.chercher("null").isEmpty())
    }

    @Test fun conserveObjetEtNumeroMemeSiLesTitresSeRessemblent() {
        val correspondants = liste.chercher("repere")
        assertSame(premier, correspondants[0].objet)
        assertSame(second, correspondants[1].objet)
        assertNotEquals(correspondants[0].titre, correspondants[1].titre)
        assertSame(premier, liste.chercher("# 12").single().objet)
        assertSame(second, liste.chercher("N°112").single().objet)
        assertEquals("n° 31", liste.chercher("31").single().titre)
        assertTrue(liste.chercher("#2").isEmpty())
        assertSame(premier, liste.chercher("#012").single().objet)
        assertTrue(liste.chercher("#999999999999999999999").isEmpty())
    }

    @Test fun filtreUneGrandeCoucheEtVideLaRecherche() {
        val objets = (1L..5000L).map { repere(it, "Borne", "Zone $it", it.toDouble(), null) }
        val index = RechercheObjets(couche, objets)
        assertEquals(5000, index.chercher("").size)
        assertEquals(1, index.chercher("#4321").size)
        assertSame(objets[4320], index.chercher("borne zone 4321").single().objet)
        assertEquals(5000, index.chercher("  ").size)
        assertTrue(RechercheObjets(couche, emptyList()).chercher("").isEmpty())
    }

    private fun repere(fid: Long, nom: String?, secteur: String?, mesure: Double?, accessible: Boolean?) =
        JSONObject().put("fid", fid).put("proprietes", JSONObject()
            .put("nom", nom ?: JSONObject.NULL)
            .put("secteur", secteur ?: JSONObject.NULL)
            .put("mesure", mesure ?: JSONObject.NULL)
            .put("accessible", accessible ?: JSONObject.NULL)
            .put("photo", "photo_interne")
            .put("base", "technique HORS"))
}
