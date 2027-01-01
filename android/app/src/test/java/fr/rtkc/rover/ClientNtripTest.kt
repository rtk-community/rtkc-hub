// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test

class ClientNtripTest {
    @Test fun installationNeuveUniquement() {
        val c = requireNotNull(ClientNtrip.profilInitial(true, true))
        assertEquals("crtk.net", c.host)
        assertEquals(2101, c.port)
        assertEquals("NEAR", c.mountpoint)
        assertEquals(2, c.version)
        assertEquals("", c.user)
        assertTrue(c.sendGga)
        assertFalse(c.tls)
        assertNull(ClientNtrip.profilInitial(false, true))
        assertNull(ClientNtrip.profilInitial(true, false))
        assertEquals(c, Caster.fromJson(c.toJson()))
    }

    @Test fun reconnaitLeProfilCentipedeStandardSansConfondreUnePersonnalisation() {
        val c = ClientNtrip.centipede
        assertTrue(ClientNtrip.estProfilStandard(c.copy(id = "autre", name = "Mon réseau")))
        for (perso in listOf(c.copy(port = 443, tls = true), c.copy(mountpoint = "NEAR4"),
            c.copy(sendGga = false), c.copy(user = "exemple"))) {
            assertFalse(ClientNtrip.estProfilStandard(perso))
        }
    }

    @Test fun etatDistingueConnexionEtCorrectionsRecues() {
        fun afficher(state: String, age: Double? = null): String {
            val status = JSONObject().put("corrections", JSONObject().put("state", state))
            val position = JSONObject().put("corrections", JSONObject().put("last_frame_age_s", age ?: JSONObject.NULL))
            return ClientNtrip.etat(true, ClientNtrip.centipede, status, position)
        }
        assertEquals("Rover arrêté", ClientNtrip.etat(false, null, null, null))
        assertEquals("Corrections NTRIP désactivées", ClientNtrip.etat(true, null, null, null))
        assertEquals("En attente d’une position GGA", afficher("waiting_position"))
        assertEquals("Identifiants refusés", afficher("auth_refused"))
        assertEquals("Connecté · aucune trame RTCM reçue", afficher("connected"))
        assertEquals("Connecté · dernières corrections anciennes", afficher("connected", 12.0))
        assertEquals("Corrections reçues", afficher("connected", 2.0))
    }

    @Test fun leCoeurEnvoieLesGgaPourLesMontagesAutomatiques() {
        val c = ClientNtrip.centipede.copy(sendGga = false)
        for (m in listOf("NEAR", "near4", "VBS", "NEAREST", "VRS")) {
            val cfg = ClientNtrip.configuration(c.copy(mountpoint = m))
            assertTrue(m, cfg.getBoolean("send_gga"))
            assertEquals(10, cfg.getInt("gga_interval_s"))
        }
        assertFalse(ClientNtrip.configuration(c.copy(mountpoint = "BASE123")).getBoolean("send_gga"))
        val t = ClientNtrip.details(false, null, c, null, null)
        assertTrue(t.contains("transmet la position du récepteur au caster"))
    }

    @Test fun neComptePasUneTrameAnterieureALaReconnexion() {
        val c = JSONObject().put("state", "connected").put("connected_since_ms", 5000).put("last_frame_ms", 4800)
        val status = JSONObject().put("corrections", c)
        val p = JSONObject().put("corrections", JSONObject().put("last_frame_age_s", 1.0))
        assertEquals("Connecté · aucune trame RTCM reçue", ClientNtrip.etat(true, ClientNtrip.centipede, status, p))
        c.put("last_frame_ms", 5100)
        assertEquals("Corrections reçues", ClientNtrip.etat(true, ClientNtrip.centipede, status, p))
    }

    @Test fun litLexigenceDeGgaDansLaTableDesSources() {
        val table = """
            STR;SUIVI;Flux;RTCM 3;;2;GPS;NET;FRA;47;2;1;0;Test;none;N;N;1000;
            STR;DIRECT;Base;RTCM 3;;2;GPS;NET;FRA;47;2;0;0;Test;none;N;N;1000;
        """.trimIndent()
        val entrees = Sourcetable.parse(table)
        assertTrue(entrees[0].exigeGga)
        assertFalse(entrees[1].exigeGga)
    }

    @Test fun montreLeProfilReelEtLeChoixEnAttente() {
        val c = ClientNtrip.centipede
        val status = JSONObject().put("corrections", JSONObject().put("gga_sent", 2))
        val t = ClientNtrip.details(true, c, null, status, null)
        assertTrue(t.contains("Profil en service · Centipède"))
        assertTrue(t.contains("Profil configuré · Récepteur seul"))
        assertTrue(t.contains("Redémarrage du rover requis"))
        assertTrue(t.contains("GGA transmis · 2"))
        assertFalse(ClientNtrip.details(false, null, c, null, null).contains("Redémarrage"))
        assertFalse(ClientNtrip.details(true, c, c, null, null).contains("Redémarrage"))
    }
}
