package fr.rtkc.rover

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.json.JSONObject
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.hypot

/** Mêmes cas que l'application web (scripts/rover-pwa-check.mjs). */
class SurveyTest {
    private val base = Survey.Sample(45.5, 3.25, 450.0, 400.0, "fixed", 0.01, 0.01, 0.02, 20, 1.0)

    @Test
    fun pointMoyenneRameneAuSol() {
        val mPerDegLon = (PI / 180) * 6378137.0 * cos(45.5 * PI / 180)
        val samples = (0 until 10).map { i ->
            base.copy(lon = base.lon + (if (i % 2 == 1) 0.01 else -0.01) / mPerDegLon, age = 1.0 + i / 10.0)
        } + base.copy(quality = "float", hEll = 450.2, alt = 400.2)
        val p = Survey.average(samples, 1.8, "B07", "borne", "2026-11-03T12:00:00Z", "SIM0")!!
        assertEquals(11, p.n)
        assertEquals("RTK flottant", p.quality)
        assertEquals(10.0 / 11, p.fixedRatio, 1e-12)
        assertEquals(450 + 0.2 / 11 - 1.8, p.hEll!!, 1e-9)
        assertEquals(0.01, p.sdE!!, 1e-4)
        assertTrue(p.sdN!! < 1e-6)
        assertEquals(hypot(0.01, 0.01), p.sigmaH!!, 1e-12)
        assertEquals(1.9, p.ageMax!!, 1e-12)
        assertNull(Survey.average(emptyList(), 0.0, "", "", "", ""))
        assertNull(Survey.average(listOf(base), 0.0, "", "", "", "")!!.sdE)
    }

    @Test
    fun exportCsv() {
        val p = Survey.average(listOf(base), 1.8, "=CMD()", "borne;A", "2026-11-03T12:00:00Z", "SIM0")!!
        val lines = Survey.csv(listOf(p)).split("\r\n")
        assertEquals(3, lines.size)
        assertTrue(lines[0].startsWith("nom;code;date_utc;latitude;longitude;h_ellipsoide_m"))
        assertTrue(lines[1].startsWith("'=CMD();\"borne;A\";2026-11-03T12:00:00Z;45.500000000;3.250000000;448.200;398.200;1.800;1;100;RTK fixe;"))
    }

    @Test
    fun altitudeSansGeoideResteDistincteDeLaHauteur() {
        val fix = JSONObject().put("lat", 45.5).put("lon", 3.25).put("quality", "fixed")
            .put("height_msl_m", 400.0).put("height_ellipsoidal_m", JSONObject.NULL)
        val mesure = Survey.sample(fix)!!
        assertNull(mesure.hEll)
        val p = Survey.average(listOf(mesure), 1.8, "P1", "", "", "")!!
        assertEquals(398.2, p.alt!!, 1e-9)
        assertNull(p.hEll)
        assertEquals("", Survey.csv(listOf(p)).lines()[1].split(';')[5])
        val geo = JSONObject(Survey.geoJson(listOf(p))).getJSONArray("features").getJSONObject(0)
        assertEquals(2, geo.getJSONObject("geometry").getJSONArray("coordinates").length())
        assertTrue(geo.getJSONObject("properties").isNull("h_ellipsoide_m"))
        fix.put("geoid_separation_m", 0.0)
        assertEquals(400.0, Survey.sample(fix)!!.hEll!!, 1e-9)
        fix.put("geoid_separation_m", -15.0)
        assertEquals(385.0, Survey.sample(fix)!!.hEll!!, 1e-9)
        fix.put("height_ellipsoidal_m", 386.0)
        assertEquals(386.0, Survey.sample(fix)!!.hEll!!, 1e-9)
    }

    @Test
    fun nomSuivant() {
        assertEquals("P13", Survey.nextName("P12"))
        assertEquals("B008", Survey.nextName("B007"))
        assertEquals("", Survey.nextName("borne"))
    }
}
