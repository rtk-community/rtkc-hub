// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import java.io.File

class BrouillonTest {
    private val couche = JSONObject("""{"nom":"contour","geometrie":"surface"}""")
    private val c = Conditions(1.8, Releve.rulesJson(true, 5, 3f, 10f), JSONObject().put("id", 1))

    @Test fun verifieLaBaseEtLaCoucheAvantReprise() {
        assertTrue(c.memeBase(JSONObject().put("id", 1)))
        assertFalse(c.memeBase(JSONObject().put("id", 2)))
        assertFalse(c.memeBase(JSONObject()))
        assertFalse(c.memeBase(JSONObject().put("id", 1).put("point_de_montage", "TEST")))
        val mesures = JSONArray("""[[{"lat":46,"lon":3}]]""")
        couche.put("objets", 5)
        val b = Brouillon.lire(Brouillon(c, mesures).texte(couche), couche)
        assertFalse(b.coucheModifiee(couche))
        assertTrue(b.coucheModifiee(couche.put("objets", 6)))
    }

    @Test fun restaureLesMesuresEtLesRegles() {
        val trace = TraceEnCours()
        for (i in 1..4) {
            val ep = JSONObject().put("lat", 46).put("lon", i)
            trace.ajouter(JSONArray().put(ep), ep)
        }
        val texte = Brouillon(c, trace.mesures()).texte(couche)
        trace.clear()
        val b = Brouillon.lire(texte, couche)
        assertEquals(1.8, b.conditions.hauteur, 0.0)
        assertEquals(5, b.conditions.regles.getInt("epoques_min"))
        assertEquals(1, b.conditions.base.getInt("id"))
        assertEquals(4, b.mesures.length())
        assertEquals(4, b.mesures.getJSONArray(3).getJSONObject(0).getInt("lon"))
    }

    @Test fun isoleLesCouchesEtLesProjets() {
        fun chemin(p: String, l: String) = Brouillon.fichier(File("local"), File(p), l)
        assertNotEquals(chemin("a", "traces"), chemin("b", "traces"))
        assertNotEquals(chemin("a", "traces"), chemin("a", "bornes"))
        val point = JSONObject("""{"nom":"borne","geometrie":"point"}""")
        val mesures = JSONArray("""[[{"lat":46,"lon":3}]]""")
        val texte = Brouillon(c, mesures).texte(point)
        assertEquals(1, Brouillon.lire(texte, point).mesures.length())
        assertThrows(IllegalArgumentException::class.java) { Brouillon.lire(texte, couche) }
        assertThrows(IllegalArgumentException::class.java) {
            Brouillon.lire(Brouillon(c, JSONArray().put(JSONArray())).texte(point), point)
        }
    }
}
