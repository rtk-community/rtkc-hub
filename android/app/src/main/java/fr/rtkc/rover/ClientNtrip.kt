// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject
import java.util.Locale

internal object ClientNtrip {
    val centipede = Caster(
        id = "centipede-near",
        name = "Centipède",
        host = "crtk.net",
        port = 2101,
        mountpoint = "NEAR",
        user = "",
        version = 2,
        sendGga = true,
    )

    fun profilInitial(prefsVides: Boolean, secretsVides: Boolean): Caster? =
        centipede.takeIf { prefsVides && secretsVides }

    fun estProfilStandard(c: Caster) =
        c.copy(id = centipede.id, name = centipede.name) == centipede

    fun libelle(c: Caster?) = c?.label ?: "Récepteur seul"

    private val montagesAutomatiques = setOf("NEAR", "NEAR4", "NEAR7", "NEAREST", "VBS", "VBS4", "VRS", "VRS4")

    fun exigeGga(montage: String): Boolean = montage.trim().uppercase(Locale.ROOT) in montagesAutomatiques

    fun envoieGga(c: Caster): Boolean = c.sendGga || exigeGga(c.mountpoint)

    fun configuration(c: Caster): JSONObject = JSONObject()
        .put("host", c.host).put("port", c.port).put("mountpoint", c.mountpoint)
        .put("version", c.version).put("send_gga", envoieGga(c)).put("gga_interval_s", 10).put("tls", c.tls)

    fun etat(running: Boolean, actif: Caster?, status: JSONObject?, position: JSONObject?): String {
        if (!running) return "Rover arrêté"
        if (actif == null) return "Corrections NTRIP désactivées"
        val corrections = status?.optJSONObject("corrections")
        val courant = position?.optJSONObject("corrections")
        return when (corrections?.optString("state") ?: courant?.optString("state")) {
            "connected" -> {
                val age = courant?.optDouble("last_frame_age_s") ?: Double.NaN
                val limite = status?.optDouble("stale_after_s", 10.0) ?: 10.0
                val fluxCourant = corrections?.optLong("connected_since_ms", 0) ?: 0
                val derniereTrame = corrections?.optLong("last_frame_ms", fluxCourant) ?: fluxCourant
                when {
                    !age.isFinite() || age < 0 || derniereTrame < fluxCourant -> "Connecté · aucune trame RTCM reçue"
                    age > limite -> "Connecté · dernières corrections anciennes"
                    else -> "Corrections reçues"
                }
            }
            "connecting" -> "Connexion au caster"
            "waiting_position" -> "En attente d’une position GGA"
            "retry", "waiting" -> "Reconnexion en attente"
            "auth_refused" -> "Identifiants refusés"
            "not_found" -> "Point de montage inconnu"
            "conflict" -> "Connexion en conflit"
            "disabled" -> "Client inactif"
            else -> "État NTRIP en attente"
        }
    }

    fun details(running: Boolean, actif: Caster?, souhaite: Caster?, status: JSONObject?, position: JSONObject?): String =
        buildString {
            append(etat(running, actif, status, position))
            if (running) append("\nProfil en service · ").append(libelle(actif))
            append("\nProfil configuré · ").append(libelle(souhaite))
            if (running && actif != null && actif != souhaite && envoieGga(actif)) {
                append("\nLe profil en service transmet encore la position au caster (NMEA GGA).")
            }
            if (souhaite != null && envoieGga(souhaite)) {
                append("\nCe profil transmet la position du récepteur au caster (NMEA GGA).")
            }
            if (running && actif != souhaite) append("\nRedémarrage du rover requis pour appliquer le profil.")
            if (running && actif != null) {
                val age = position?.optJSONObject("corrections")?.optDouble("last_frame_age_s") ?: Double.NaN
                if (age.isFinite() && age >= 0) append("\nDernière trame RTCM · ").append(Releve.fmt(age, 1)).append(" s")
                val corrections = status?.optJSONObject("corrections")
                if (envoieGga(actif) && corrections?.has("gga_sent") == true) {
                    append("\nGGA transmis · ").append(corrections.getLong("gga_sent"))
                }
            }
        }
}
