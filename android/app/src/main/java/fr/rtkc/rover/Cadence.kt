// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONArray
import org.json.JSONObject

/** Échantillonnage explicite d’un tracé, alimenté par l’horodatage des positions du récepteur. */
class Cadence(val distance: Boolean, val seuil: Double, private val regles: JSONObject) {
    private val minimum = regles.getInt("epoques_min")
    private var precedente = -1L
    val premiere get() = precedente < 0
    private var dernierePrise = -1L
    private var fenetre = JSONArray()

    init {
        require(minimum in 1..3600 && seuil.isFinite() && seuil >= if (distance) 0.01 else 1.0)
    }

    /** Après une interruption, attendre de nouvelles époques et un intervalle entier. */
    fun reprendre() {
        precedente = -1L
        dernierePrise = -1L
        fenetre = JSONArray()
    }

    data class Sommet(val mesures: JSONArray, val moyenne: JSONObject)

    /** Un refus interrompt le tracé. Aucun sommet automatique ne peut forcer le verdict du moteur. */
    fun traiter(
        fix: JSONObject,
        dernier: DoubleArray?,
        moyenne: (JSONArray) -> JSONObject,
        metres: (DoubleArray, JSONObject) -> Double,
    ): Sommet? {
        val date = fix.optLong("updated_ms", -1)
        require(date >= 0) { "Heure du récepteur absente" }
        if (date == precedente) return null
        require(precedente < 0 || date > precedente && date - precedente <= 3000) { "Position interrompue" }
        precedente = date
        if (dernier != null && dernierePrise < 0) dernierePrise = date
        val ep = requireNotNull(Releve.epoch(fix)) { "Position indisponible" }
        require(!regles.getBoolean("fixe_seulement") || ep.optString("qualite") == "fixed") { "Position non fixe" }
        if (!regles.isNull("age_max_s")) {
            val age = ep.optDouble("age")
            require(age >= 0 && age <= regles.getDouble("age_max_s")) { "Corrections trop anciennes ou âge inconnu" }
        }
        // Les époques de déplacement ne participent pas à la dispersion du prochain sommet.
        if (distance && dernier != null) {
            val d = metres(dernier, ep)
            require(d.isFinite()) { "Distance indisponible" }
            if (d < seuil) {
                fenetre = JSONArray()
                return null
            }
        }
        fenetre.put(ep)
        if (fenetre.length() > minimum) fenetre.remove(0)
        if (fenetre.length() < minimum) return null
        val m = moyenne(fenetre)
        if (dernier != null) {
            if (distance) {
                val d = metres(dernier, m)
                require(d.isFinite()) { "Distance indisponible" }
                if (d < seuil) return null
            } else if (date - dernierePrise < seuil * 1000) return null
        }
        val refus = m.getJSONArray("refus")
        require(refus.length() == 0) { refus.getString(0) }
        val sommet = Sommet(fenetre, m)
        dernierePrise = date
        fenetre = JSONArray()
        return sommet
    }
}
