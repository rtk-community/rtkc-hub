// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class TraceEnCoursTest {
    @Test
    fun retirerEtRemesurerSansPerdreLesAutresSommets() {
        val trace = TraceEnCours()
        assertFalse(trace.retirerDernier())
        val mesures = JSONArray()
        fun ajouter(x: Double) {
            val p = JSONObject().put("lat", 46.5).put("lon", x)
            mesures.put(p)
            trace.ajouter(mesures, p)
            mesures.remove(0)
        }
        ajouter(3.0)
        assertFalse(trace.complet("ligne"))
        ajouter(3.1)
        ajouter(3.2)
        assertTrue(trace.complet("surface"))
        assertTrue(trace.retirerDernier())
        assertFalse(trace.complet("surface"))
        assertTrue(trace.complet("ligne"))
        ajouter(3.3)
        val attendu = listOf(3.0, 3.1, 3.3)
        assertEquals(attendu, trace.positions().map { it[1] })
        val envoi = trace.mesures()
        assertEquals(3, envoi.length())
        assertEquals(attendu, (0 until 3).map { envoi.getJSONArray(it).getJSONObject(0).getDouble("lon") })
        trace.clear()
        assertEquals(0, trace.size)
        assertTrue(trace.positions().isEmpty())
    }

    @Test
    fun terminerUtiliseSeulementLesSommetsValides() {
        val trace = TraceEnCours()
        fun mesure(lon: Double) = JSONObject().put("lat", 46.5).put("lon", lon)
        val mesures = JSONArray().put(mesure(3.0))
        trace.ajouter(mesures, mesure(3.0))
        assertNull(trace.mesuresFinales("ligne"))

        trace.ajouter(JSONArray().put(mesure(3.1)), mesure(3.1))
        mesures.put(mesure(3.2))
        val ligne = requireNotNull(trace.mesuresFinales("ligne"))
        assertEquals(2, ligne.length())
        assertEquals(1, ligne.getJSONArray(0).length())
        assertNull(trace.mesuresFinales("surface"))
    }

    @Test
    fun retirerUnSommetIntermediaireConserveOrdreEtObservations() {
        val trace = TraceEnCours()
        for (i in 0..3) {
            val position = JSONObject().put("lat", 46.5).put("lon", 3.0 + i)
            trace.ajouter(JSONArray().put(position), position)
        }
        assertFalse(trace.retirer(-1))
        assertFalse(trace.retirer(4))
        assertTrue(trace.retirer(1))
        val conserves = listOf(3.0, 5.0, 6.0)
        assertEquals(conserves, trace.positions().map { it[1] })
        val mesures = requireNotNull(trace.mesuresFinales("surface"))
        assertEquals(conserves, (0 until mesures.length()).map {
            mesures.getJSONArray(it).getJSONObject(0).getDouble("lon")
        })
    }
}
