// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONArray
import org.json.JSONObject

/** Le même sommet sert au dessin et à l'enregistrement de la géométrie. */
class TraceEnCours {
    private data class Sommet(val mesures: JSONArray, val lat: Double, val lon: Double)
    private val sommets = mutableListOf<Sommet>()
    val size get() = sommets.size

    fun ajouter(mesures: JSONArray, moyenne: JSONObject) {
        sommets += Sommet(JSONArray(mesures.toString()), moyenne.getDouble("lat"), moyenne.getDouble("lon"))
    }

    fun dernierePosition() = sommets.lastOrNull()?.let { doubleArrayOf(it.lat, it.lon) }
    fun positions() = sommets.map { doubleArrayOf(it.lat, it.lon) }
    fun mesures() = JSONArray().also { a -> sommets.forEach { a.put(it.mesures) } }
    fun complet(geometrie: String) = size >= if (geometrie == "surface") 3 else 2
    fun mesuresFinales(geometrie: String): JSONArray? = if (complet(geometrie)) mesures() else null
    fun retirer(index: Int): Boolean {
        if (index !in sommets.indices) return false
        sommets.removeAt(index)
        return true
    }
    fun retirerDernier() = retirer(sommets.lastIndex)
    fun clear() = sommets.clear()
}
