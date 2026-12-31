// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FicheObjetTest {
    private val couche = JSONObject("""{"champs":[{"nom":"nom","type":"texte"},{"nom":"actif","type":"case","titre":"Actif"}]}""")
    private val objet = JSONObject(
        """{"fid":7,"geometrie":"surface","coordonnees":[[3.0,46.5]],"proprietes":{
           "nom":"Pré","actif":false,"longueur_m":40.25,"surface_m2":100.5,"qualite":"fixed","fixe_pct":100}}""",
    )

    @Test
    fun parcelleEtAttributs() {
        assertEquals("Pré · n° 7", FicheObjet.titre(couche, objet))
        assertEquals("Pré · n° 8", FicheObjet.titre(couche, objet.put("fid", 8)))
        assertEquals(46.5 to 3.0, FicheObjet.position(objet))
        val texte = FicheObjet.texte(couche, objet)
        assertTrue(texte.contains("Périmètre  40,25 m"))
        assertTrue(texte.contains("Surface  100,50 m²"))
        assertTrue(texte.contains("Actif  non"))
        assertTrue(texte.contains("RTK fixe"))
    }

    @Test
    fun ligneEtValeursAbsentes() {
        objet.put("geometrie", "ligne").remove("coordonnees")
        objet.getJSONObject("proprietes").put("nom", JSONObject.NULL).put("surface_m2", JSONObject.NULL)
        assertEquals("n° 7", FicheObjet.titre(couche, objet))
        assertNull(FicheObjet.position(objet))
        val texte = FicheObjet.texte(couche, objet)
        assertTrue(texte.contains("Longueur  40,25 m"))
        assertFalse(texte.contains("Surface"))
        assertFalse(texte.contains("null"))
    }

    @Test
    fun pointSansAltitude() {
        val p = JSONObject("""{"geometrie":"point","coordonnees":[[2,95]],"proprietes":{"e_l93":123.25}}""")
        assertNull(FicheObjet.position(p))
        val texte = FicheObjet.texte(couche, p)
        assertTrue(texte.contains("Est Lambert-93  123,250 m"))
        assertFalse(texte.contains("Altitude"))
    }
}
