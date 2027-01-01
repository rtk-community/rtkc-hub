// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject
import java.text.Normalizer
import java.util.UUID
import kotlin.math.sqrt

/** Les questions restent sur l'appareil. Les observations et le diagnostic ont des sources distinctes. */
internal class AssistanceRover(
    val marche: Boolean,
    private val position: JSONObject?,
    etat: JSONObject?,
) {
    private val hub = etat?.optJSONObject("hub")
    private val fix = position?.optJSONObject("fix")
    private val rtcm = position?.optJSONObject("corrections")
    private val client = etat?.optJSONObject("corrections")
    private val frais = marche && fix?.optBoolean("valid") == true && position?.optBoolean("stale", true) == false
    private val ageTrame = rtcm.nombre("last_frame_age_s")?.takeIf {
        val connexion = client?.optLong("connected_since_ms", -1L) ?: -1L
        val derniere = client?.optLong("last_frame_ms", -1L) ?: -1L
        (client.texte("state") ?: rtcm.texte("state")) == "connected" && derniere >= connexion
    }
    private val ageGga = fix.nombre("correction_age_s")
    private val montage = rtcm.texte("mountpoint")
    private val envois = client?.optLong("gga_sent", -1) ?: -1
    private val ageEnvoi = client?.optLong("last_gga_ms", -1)?.let { t ->
        val maintenant = etat?.optLong("time_ms", -1) ?: -1L
        if (t in 1..maintenant) (maintenant - t) / 1000.0 else null
    }

    enum class Sujet(val libelle: String) {
        FIX("Perte de la position fixe"), GGA("Position GGA absente ou refusée"),
        RTCM("Corrections absentes ou retardées"), BASE("Base desservie ou sélection NEAR")
    }

    fun local(): String = buildString {
        if (!marche) {
            append("Rover arrêté. Démarrez le récepteur pour actualiser les observations.")
            return@buildString
        }
        append(if (frais) Quality.label(fix.texte("quality").orEmpty()) else "Position absente ou périmée")
        if (frais) {
            fix.nombre("satellites_used")?.let { append(" · ${it.toInt()} satellites") }
            fix.nombre("hdop")?.let { append(" · HDOP ${Releve.fmt(it, 1)}") }
        }
        append("\nMontage demandé · ${montage ?: "inconnu"}")
        append("\nGGA envoyées · ${envois.takeIf { it >= 0 } ?: "—"}")
        ageEnvoi?.let { append(" · dernière il y a ${secondes(it)}") }
        append("\nDernière trame RTCM · ${secondes(ageTrame)}")
        append("\nÂge des corrections dans la GGA · ${secondes(ageGga.takeIf { frais })}")
        rtcm.nombre("base_station_id")?.let { append("\nStation RTCM · ${it.toInt()}") }
        rtcm.nombre("base_distance_km")?.let { append(" · ${Releve.fmt(it, 1)} km") }
        val alertes = position?.optJSONArray("hub_alerts")
        for (i in 0 until (alertes?.length() ?: 0)) {
            val alerte = alertes?.optJSONObject(i)
            val action = when (alerte.texte("type")) {
                "base_degraded" -> "Base dégradée. Contrôlez les corrections reçues."
                "base_quarantined" -> "Base en quarantaine. Suspendez les mesures et vérifiez le montage."
                "out_of_coverage" -> "Hors couverture. Contrôlez votre distance à la base."
                else -> continue
            }
            append("\nHub · $action")
        }
        val recents = hub?.optJSONArray("recent")
        for (i in ((recents?.length() ?: 0) - 1) downTo 0) {
            val evenement = recents?.optJSONObject(i)
            val motif = when (evenement.texte("type")) {
                "reference_changed" -> "Référence modifiée. Vérifiez les points relevés de part et d’autre du changement."
                "base_switched" -> "Changement de base. Vérifiez la référence avant de poursuivre."
                "base_restored" -> "Base rétablie. Contrôlez la qualité avant de reprendre."
                else -> continue
            }
            append("\nDernier changement · ${evenement.texte("at_utc") ?: "date inconnue"} · $motif")
            break
        }
    }

    fun priorite(): Sujet = when {
        !frais -> Sujet.FIX
        client.texte("state") == "disabled" -> Sujet.RTCM
        client.texte("state") == "waiting_position" -> Sujet.GGA
        montage?.startsWith("NEAR", true) == true && (envois == 0L || (ageEnvoi ?: 0.0) > 20) -> Sujet.GGA
        ageTrame == null || ageTrame > 10 || (ageGga ?: 0.0) > 3 -> Sujet.RTCM
        fix.texte("quality") != "fixed" -> Sujet.FIX
        else -> Sujet.BASE
    }

    fun conseil(sujet: Sujet): String {
        if (!marche) return "Démarrez le rover et vérifiez la liaison au récepteur avant de conclure."
        if (!frais) return "Aucune position récente exploitable. Vérifiez le câble ou la liaison radio et la sortie GGA du récepteur. NEAR a besoin d’une position mesurée."
        return when (sujet) {
            Sujet.GGA -> when {
                envois < 0 -> "Compteur GGA indisponible. Vérifiez le profil et la liaison NTRIP."
                envois == 0L -> "Aucun envoi GGA compté. Vérifiez que le profil NTRIP est actif et transmet la position."
                ageEnvoi != null && ageEnvoi > 20 -> "Le dernier envoi remonte à plus de 20 s. Vérifiez le flux NTRIP et la fraîcheur des positions."
                else -> "Le client compte des envois GGA. Consultez la session du Hub pour vérifier leur réception."
            }
            Sujet.RTCM -> when {
                client.texte("state") == "disabled" -> "Activez un profil NTRIP si vous souhaitez recevoir des corrections."
                ageTrame == null -> "Aucune trame RTCM datée. Vérifiez la connexion et le point de montage."
                ageTrame > 10 -> "Les trames sont anciennes. Consultez le Hub avant de changer de base ou de réseau."
                ageGga == null -> "Des trames arrivent, mais le récepteur ne précise pas l’âge des corrections. Contrôlez son entrée RTCM."
                ageGga > 3 -> "Des trames arrivent. Vérifiez le verdict de retard du Hub et la liaison vers le récepteur."
                else -> "Les trames et les corrections annoncées sont récentes. Cela ne garantit pas un fixe RTK."
            }
            Sujet.FIX -> if (fix.texte("quality") == "fixed") "Le récepteur annonce un fixe RTK. Vérifiez aussi la dispersion et les règles de mesure."
                else "Le fixe RTK est absent. Vérifiez le dégagement de l’antenne, les satellites et l’âge des corrections."
            Sujet.BASE -> "Le montage demandé et l’identifiant RTCM ne suffisent pas à nommer la base. Consultez la session du Hub pour identifier la base servie."
        }
    }

    /** Liste fermée de données techniques. Aucune phrase NMEA, question ni coordonnée dans le rapport. */
    fun rapport(sujet: Sujet, joindre: Boolean, version: String): JSONObject {
        val contexte = JSONObject()
        if (joindre && marche) {
            contexte.put("position_fresh", frais)
            if (frais) {
                val qualite = fix.texte("quality")
                if (qualite in setOf("fixed", "float", "dgnss", "autonomous", "dead_reckoning")) contexte.put("quality", qualite)
                contexte.put("satellites_used", fix.nombre("satellites_used")?.toInt())
                contexte.put("hdop", fix.nombre("hdop"))
                contexte.put("correction_age_s", ageGga)
            }
            contexte.put("last_frame_age_s", ageTrame)
            contexte.put("gga_sent", envois.takeIf { it >= 0 })
            contexte.put("last_gga_age_s", ageEnvoi)
            contexte.put("near", montage?.startsWith("NEAR", true))
        }
        return JSONObject().put("report_id", UUID.randomUUID().toString())
            .put("origin", "rover").put("software", "rtkc-rover").put("platform", "android")
            .put("version", version).put("level", "warning").put("code", "ROVER_" + sujet.name)
            .put("message", sujet.libelle).put("context", contexte)
    }

    companion object {
        private fun JSONObject?.texte(cle: String) = this?.takeUnless { it.isNull(cle) }
            ?.optString(cle)?.trim()?.takeIf(String::isNotEmpty)
        private fun JSONObject?.nombre(cle: String) = this?.optDouble(cle)?.takeIf { it.isFinite() && it >= 0 }
        private fun secondes(v: Double?) = v?.let { Releve.fmt(it, 1) + " s" } ?: "inconnu"

        private val exemples = mapOf(
            Sujet.FIX to "fixe fix rtk flottant float position précision mesure antenne ciel satellites hdop",
            Sujet.GGA to "gga nmea envoyée envoyées envoyés émission transmettre positionnement trames refusées",
            Sujet.RTCM to "rtcm correction corrections retard lenteur âge réseau liaison connexion coupure flux",
            Sujet.BASE to "near near4 vbs base bases station distance montage choisie choisit changement bascule",
        )
        private fun mots(s: String) = Normalizer.normalize(s.lowercase(), Normalizer.Form.NFD)
            .replace(Regex("\\p{M}+"), "").split(Regex("[^a-z0-9]+")).filter { it.length >= 3 }.toSet()
        private val index = exemples.mapValues { mots(it.value) }

        /** Recherche locale par similarité cosinus des mots. S’abstenir si le sujet est ambigu. */
        fun sujet(question: String): Sujet? {
            val tokens = mots(question.take(256))
            if (tokens.isEmpty()) return null
            val scores = index.mapValues { (_, modele) ->
                tokens.intersect(modele).size / sqrt(tokens.size.toDouble() * modele.size)
            }
            val meilleur = scores.values.maxOrNull() ?: return null
            return scores.filterValues { it > 0 && it == meilleur }.keys.singleOrNull()
        }

        fun session(s: JSONObject): String = buildString {
            val base = s.optJSONObject("base")
            val gga = s.optJSONObject("gga")
            val corrections = s.optJSONObject("corrections")
            val flags = s.optJSONArray("flags")
            val alertes = (0 until (flags?.length() ?: 0)).map { flags!!.optString(it) }
            append("Demandé · ${s.texte("requested_mountpoint") ?: "—"}\nServi · ${s.texte("served_mountpoint") ?: "—"}")
            s.nombre("baseline_km")?.let { append(" · ${Releve.fmt(it, 1)} km") }
            append("\nGGA comptées · ${gga.nombre("count")?.toLong() ?: "—"}")
            append(" · rejetées · ${gga.nombre("rejected")?.toLong() ?: "—"}")
            append("\nPertes du fixe · ${gga.nombre("fix_losses")?.toLong() ?: "—"}")
            append("\nÂge des corrections · ${secondes(gga.nombre("correction_age_s"))}")
            append("\nLatence de la base · ${secondes(corrections.nombre("base_latency_s"))}")
            if (alertes.contains("gga_absente")) append("\nGGA absente côté Hub. Vérifiez le profil et la sortie du récepteur.")
            if (alertes.contains("gga_invalides")) append("\nGGA refusées. Vérifiez le format NMEA et le contrôle de somme.")
            if (alertes.contains("gga_trop_frequente")) append("\nGGA trop fréquentes. Évitez les envois simultanés et visez une trame toutes les 10 s.")
            if (alertes.contains("saut_position")) append("\nSaut de position. Suspendez le relevé et contrôlez la source GNSS.")
            if (alertes.contains("hors_couverture")) append("\nHors couverture. Vérifiez la distance et la zone de service.")
            if (alertes.contains("reconnexions")) append("\nReconnexions répétées. Vérifiez le réseau avant de relancer.")
            if (base?.opt("fresh") == false) append("\nBase non actualisée. Vérifiez les autres bases disponibles.")
            when (corrections.texte("verdict")) {
                "base" -> append("\nRetard déjà présent en amont. Vérifiez la base servie avant de la signaler.")
                "transport" -> append("\nRetard après la base. Vérifiez le réseau mobile et la liaison au récepteur.")
                "ok" -> append("\nPas de retard notable selon le Hub.")
                else -> append("\nOrigine du retard indéterminée.")
            }
        }
    }
}
