// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import fr.rtkc.rover.AssistanceRover.Sujet

class AssistanceRoverTest {
    private val p = JSONObject("""{"stale":false,"fix":{"valid":true,"quality":"fixed","lat":47.12989,
        "satellites_used":12,"correction_age_s":0,"hdop":0.83},"corrections":{"mountpoint":"NEAR",
        "base_station_id":123,"last_frame_age_s":1,"secret":"INTERDIT"}}""")
    private val c = JSONObject("""{"time_ms":23000,"corrections":{"state":"connected","gga_sent":4,"last_gga_ms":22000}}""")
    private fun bilan() = AssistanceRover(true, p, c)

    @Test fun etatEtPriorites() {
        assertTrue(AssistanceRover(false, p, c).local().contains("arrêté"))
        assertEquals(Sujet.FIX, AssistanceRover(true, null, null).priorite())
        assertEquals(Sujet.BASE, bilan().priorite())
        assertTrue(bilan().local().contains("12 satellites"))
        assertTrue(bilan().local().contains("RTK fixe"))
        p.getJSONObject("fix").put("quality", "float")
        assertEquals(Sujet.FIX, bilan().priorite())
        p.getJSONObject("corrections").put("last_frame_age_s", 11)
        assertEquals(Sujet.RTCM, bilan().priorite())
        c.getJSONObject("corrections").put("last_gga_ms", 1000)
        assertEquals(Sujet.GGA, bilan().priorite())
        assertTrue(bilan().conseil(Sujet.GGA).contains("20 s"))
        p.put("stale", true)
        assertFalse(bilan().local().contains("flottant"))
    }

    @Test fun diagnosticSansGeolocalisation() {
        val vide = bilan().rapport(Sujet.BASE, false, "1").getJSONObject("context")
        assertEquals(0, vide.length())
        val r = bilan().rapport(Sujet.GGA, true, "1")
        assertEquals("ROVER_GGA", r.getString("code"))
        val ctx = r.getJSONObject("context")
        assertEquals(0, ctx.getInt("correction_age_s"))
        assertEquals(4, ctx.getInt("gga_sent"))
        assertTrue(ctx.getBoolean("near"))
        assertFalse(r.toString().contains("47.12989"))
        assertFalse(r.toString().contains("INTERDIT"))
        assertFalse(ctx.has("base_station_id"))
        p.put("stale", true)
        assertFalse(bilan().rapport(Sujet.FIX, true, "1").getJSONObject("context").has("quality"))
    }

    @Test fun questionsLocales() {
        assertEquals(Sujet.BASE, AssistanceRover.sujet("Pourquoi NEAR ?"))
        assertEquals(Sujet.FIX, AssistanceRover.sujet("J’ai perdu le fixe"))
        assertEquals(Sujet.RTCM, AssistanceRover.sujet("Âge des corrections ?"))
        assertEquals(Sujet.GGA, AssistanceRover.sujet("GGA envoyée ?"))
        assertNull(AssistanceRover.sujet("Que faire ?"))
    }

    @Test fun alertesEtReconnexion() {
        p.put("hub_alerts", org.json.JSONArray("""[{"type":"base_quarantined","message":"PRIVE"}]"""))
        c.put("hub", JSONObject("""{"recent":[{"type":"base_switched"},{"type":"reference_changed"}]}"""))
        val local = bilan().local()
        assertTrue(local.contains("quarantaine"))
        assertTrue(local.contains("Référence modifiée"))
        assertFalse(local.contains("PRIVE"))
        c.getJSONObject("corrections").put("connected_since_ms", 10000).put("last_frame_ms", 8000)
        assertTrue(bilan().conseil(Sujet.RTCM).contains("Aucune trame"))
        assertFalse(bilan().rapport(Sujet.BASE, true, "1").toString().contains("PRIVE"))
    }

    @Test fun retourDuHub() {
        val s = JSONObject("""{"requested_mountpoint":"NEAR","served_mountpoint":"DEMO","base":{"fresh":false},
           "flags":["saut_position","gga_invalides"],"corrections":{"verdict":"transport"}}""")
        val t = AssistanceRover.session(s)
        listOf("NEAR","DEMO","Saut","refusées","non actualisée","après la base").forEach { assertTrue(t.contains(it)) }
        s.getJSONObject("corrections").put("verdict","base")
        assertTrue(AssistanceRover.session(s).contains("amont"))
        assertTrue(AssistanceRover.session(JSONObject()).contains("indéterminée"))
    }
}
