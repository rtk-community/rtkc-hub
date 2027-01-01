// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject

/** Rapport du récepteur sur les données de navigation Galileo, indépendant du type de solution RTK. */
internal object StatutGalileo {
    fun texte(etat: JSONObject?): String {
        val o = etat?.optJSONObject("osnma") ?: return "non renseigné"
        if (o.optString("source") != "ubx_sec_osnma" || o.optInt("version") != 3) return "non renseigné"
        val age = o.optDouble("age_s")
        if (o.opt("stale") != false || age !in 0.0..120.0) return "périmé"
        if (o.opt("enabled") == false) return "désactivé"
        if (o.opt("enabled") != true) return "inconnu"
        if (o.opt("inconsistent_data") == true || o.optInt("service_status") == 3) return "alerte"
        if (o.opt("no_data") == true) return "sans données"
        if (o.opt("header_authenticated") != true) return "en attente"
        if (o.optInt("service_status") == 1) return "en essai"
        val n = o.optInt("satellites_authenticated", -1)
        val total = o.optInt("satellites_reported", -1)
        if (o.optInt("service_status") != 2 || total !in 1..36 || n !in 0..total ||
            o.opt("inconsistent_data") != false || o.opt("no_data") != false) return "en attente"
        return "$n/$total SV"
    }
}
