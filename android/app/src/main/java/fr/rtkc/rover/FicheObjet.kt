// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject

/** Lecture des propriétés du GeoPackage. Les mesures proviennent du cœur du relevé. */
object FicheObjet {
    private fun valeur(p: JSONObject, cle: String): String? =
        if (p.isNull(cle)) null else when (val v = p.get(cle)) {
            is Boolean -> if (v) "oui" else "non"
            else -> v.toString().takeIf { it.isNotBlank() }
        }

    fun titre(couche: JSONObject, objet: JSONObject): String {
        val p = objet.getJSONObject("proprietes")
        val nom = Releve.fields(couche).firstNotNullOfOrNull { champ ->
            when (champ.optString("type")) {
                "texte", "liste" -> valeur(p, champ.getString("nom"))
                else -> null
            }
        }
        val numero = "n° ${objet.getLong("fid")}"
        return if (nom == null) numero else "$nom · $numero"
    }

    /** Le cœur renvoie [longitude, latitude] pour chaque sommet. */
    fun position(objet: JSONObject): Pair<Double, Double>? {
        val xy = objet.optJSONArray("coordonnees")?.optJSONArray(0) ?: return null
        val lat = xy.optDouble(1)
        val lon = xy.optDouble(0)
        if (lat !in -90.0..90.0 || lon !in -180.0..180.0) return null
        return lat to lon
    }

    fun texte(couche: JSONObject, objet: JSONObject): String {
        val p = objet.getJSONObject("proprietes")
        val lignes = mutableListOf<String>()
        fun mesure(cle: String, titre: String, unite: String, decimales: Int) {
            val v = p.optDouble(cle)
            if (v.isFinite()) lignes += "$titre  ${Releve.fmt(v, decimales)} $unite"
        }
        val surface = objet.optString("geometrie") == "surface"
        mesure("surface_m2", "Surface", "m²", 2)
        mesure("longueur_m", if (surface) "Périmètre" else "Longueur", "m", 2)
        if (objet.optString("geometrie") == "point") {
            mesure("e_l93", "Est Lambert-93", "m", 3)
            mesure("n_l93", "Nord Lambert-93", "m", 3)
            mesure("altitude_m", "Altitude", valeur(p, "systeme_altitude")?.let { "m $it" } ?: "m", 3)
        }
        for (champ in Releve.fields(couche)) {
            val cle = champ.getString("nom")
            val titre = valeur(champ, "titre") ?: cle
            lignes += "$titre  ${valeur(p, cle) ?: "—"}"
        }
        valeur(p, "qualite")?.let { lignes += "Qualité  ${Quality.label(it)}" }
        mesure("fixe_pct", "RTK fixe", "%", 0)
        mesure("age_corrections_max_s", "Âge maximal des corrections", "s", 1)
        valeur(p, "base")?.let { lignes += "Base  $it" }
        valeur(p, "horodatage")?.let { lignes += "Date  $it" }
        return lignes.joinToString("\n").ifEmpty { "Aucune propriété renseignée" }
    }
}
