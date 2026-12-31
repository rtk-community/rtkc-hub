// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONArray
import java.io.File

/** État retenu à travers une recréation de l'écran, sans vues ni images décodées. */
internal class SaisieAttributs(
    val projet: File, val couche: String, val sommets: JSONArray, val parametres: Conditions,
) {
    var valeurs: Map<String, Any?> = emptyMap()
    val photos = mutableMapOf<String, ByteArray>()
    var erreur: String? = null
    var demande: Demande? = null
    var actualiser: (() -> Unit)? = null

    data class Demande(val champ: String, val code: Int, var chargement: Boolean = false)

    fun joindre(champ: String, octets: ByteArray): Boolean {
        val autres = photos.entries.filterNot { it.key == champ }.sumOf { it.value.size }
        if (autres + octets.size > PhotoReleve.LIMITE_OBJET) return false
        photos[champ] = octets
        return true
    }
}
