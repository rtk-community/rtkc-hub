// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test

class CadenceTest {
    private val regles = Releve.rulesJson(true, 2, 3f, 10f)
    private val dernier = doubleArrayOf(46.0, 3.0)
    private fun fix(t: Long) = JSONObject().put("valid", true).put("updated_ms", t)
        .put("lat", 46).put("lon", 3).put("quality", "fixed").put("correction_age_s", 1)
    private fun moyenne(ep: JSONArray) = ep.getJSONObject(0).put("refus", JSONArray())

    @Test fun tempsEtDoublons() {
        val a = Cadence(false, 3.0, regles)
        fun tick(t: Long, precedent: DoubleArray?) = a.traiter(fix(t), precedent, ::moyenne) { _, _ -> error("temps") }
        assertNull(tick(0, null))
        assertNull(tick(0, null))
        assertEquals(2, tick(1000, null)!!.mesures.length())
        assertNull(tick(2000, dernier))
        assertNull(tick(3000, dernier))
        assertNotNull(tick(4000, dernier))
        assertThrows(IllegalArgumentException::class.java) { tick(8000, dernier) }
        a.reprendre()
        assertNull(tick(9000, dernier))
        assertNull(tick(10000, dernier))
    }

    @Test fun distanceDepuisLeDernierSommet() {
        val a = Cadence(true, 5.0, regles)
        fun tick(t: Long, d: Double) = a.traiter(fix(t), dernier, ::moyenne) { _, _ -> d }
        assertNull(tick(0, 0.0))
        assertNull(tick(1000, 0.0))
        assertNull(tick(2000, 4.99))
        assertNull(tick(3000, 5.0))
        assertNotNull(tick(4000, 5.0))
    }

    @Test fun deplacementAvantLeSeuil() {
        val a = Cadence(true, 5.0, regles)
        for (i in 0..4) {
            assertNull(a.traiter(fix(i * 1000L), dernier, { error("calcul prématuré") }) { _, _ -> i.toDouble() })
        }
        assertNull(a.traiter(fix(5000), dernier, ::moyenne) { _, _ -> 5.1 })
        assertNotNull(a.traiter(fix(6000), dernier, ::moyenne) { _, _ -> 5.1 })
    }

    @Test fun refuseSansForcer() {
        val a = Cadence(false, 2.0, regles)
        for (f in listOf(fix(1).put("quality", "float"), fix(2).put("correction_age_s", 11),
            fix(3).put("correction_age_s", JSONObject.NULL), fix(4).put("valid", false))) {
            a.reprendre()
            assertThrows(IllegalArgumentException::class.java) { a.traiter(f, null, ::moyenne) { _, _ -> 0.0 } }
        }
        a.reprendre()
        a.traiter(fix(1000), null, ::moyenne) { _, _ -> 0.0 }
        assertThrows(IllegalArgumentException::class.java) {
            a.traiter(fix(2000), null, { JSONObject().put("refus", JSONArray().put("dispersion")) }) { _, _ -> 0.0 }
        }
        assertThrows(IllegalArgumentException::class.java) { Cadence(false, Double.NaN, regles) }
        assertThrows(IllegalArgumentException::class.java) { Cadence(true, 0.0, regles) }
    }
}
