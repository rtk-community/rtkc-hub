// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject
import java.text.Normalizer
import java.util.Locale

/** Prépare les libellés et les attributs recherchables à partir des objets de la couche. */
internal class RechercheObjets(couche: JSONObject, objets: List<JSONObject>) {
    private val champs = Releve.fields(couche).filter { it.optString("type") != "photo" }
        .map { it.getString("nom") }

    data class Ligne(val objet: JSONObject, val titre: String, val numero: Long, val termes: String)

    private val lignes = objets.map { objet ->
        val p = objet.getJSONObject("proprietes")
        val titre = FicheObjet.titre(couche, objet)
        val textes = champs.mapNotNull { nom ->
            when (val valeur = p.opt(nom)) {
                is Boolean -> if (valeur) "oui" else "non"
                is Number, is String -> valeur.toString()
                else -> null
            }
        }
        Ligne(objet, titre, objet.getLong("fid"), normaliser((listOf(titre) + textes).joinToString(" ")))
    }

    fun chercher(saisie: String): List<Ligne> {
        val numero = numeroSeul.matchEntire(saisie.trim())?.groupValues?.get(1)
        if (numero != null) {
            val identifiant = numero.toLongOrNull() ?: return emptyList()
            return lignes.filter { it.numero == identifiant }
        }
        val termes = normaliser(saisie).split(" ").filter(String::isNotEmpty)
        if (termes.isEmpty()) return lignes
        return lignes.filter { ligne -> termes.all { it in ligne.termes } }
    }

    private companion object {
        val diacritiques = Regex("\\p{M}+")
        val separateur = Regex("[^\\p{L}\\p{N}]+")
        val numeroSeul = Regex("(?:#\\s*|n°\\s*|nº\\s*)([0-9]+)", RegexOption.IGNORE_CASE)

        fun normaliser(texte: String): String = Normalizer.normalize(texte.lowercase(Locale.ROOT), Normalizer.Form.NFD)
            .replace(diacritiques, "")
            .replace("œ", "oe")
            .replace("æ", "ae")
            .replace(separateur, " ")
            .trim()
    }
}
