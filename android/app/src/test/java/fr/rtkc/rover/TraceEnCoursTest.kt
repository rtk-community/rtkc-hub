// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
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
}
