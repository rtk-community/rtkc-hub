// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.junit.Assert.*
import org.junit.Test
import org.json.JSONObject

class StatutGalileoTest {
    @Test fun sansRapportEtAvecFixe() {
        assertEquals("non renseigné", StatutGalileo.texte(null))
        assertEquals("non renseigné", StatutGalileo.texte(JSONObject("""{"quality":"fixed","galileo":10}""")))
    }
    @Test fun unRapportAncienOuIncoherentNeConfirmeRien() {
        val o = JSONObject("""{"source":"ubx_sec_osnma","version":3,"enabled":true,"header_authenticated":true,
            "service_status":2,"satellites_authenticated":4,"satellites_reported":6,"no_data":false,
            "inconsistent_data":false,"stale":false,"age_s":2}""")
        fun libelle() = StatutGalileo.texte(JSONObject().put("osnma", o))
        assertEquals("4/6 SV", libelle())
        o.put("service_status", 1)
        assertEquals("en essai", libelle())
        o.put("service_status", 2).put("header_authenticated", false)
        assertEquals("en attente", libelle())
        o.put("header_authenticated", true).put("satellites_authenticated", 7)
        assertEquals("en attente", libelle())
        o.put("inconsistent_data", true)
        assertEquals("alerte", libelle())
        o.put("age_s", 121)
        assertEquals("périmé", libelle())
    }
}
