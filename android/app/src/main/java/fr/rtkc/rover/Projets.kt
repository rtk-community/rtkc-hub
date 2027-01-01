// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/** Un fichier par projet. Le premier conserve son chemin historique. */
object Projets {
    const val INITIAL = "releve"

    /** Le moteur écrit aussi les pièces dans photos/ à côté de chaque fichier. */
    fun fichier(dir: File, id: String): File {
        require(id.isNotBlank() && id == Releve.slug(id))
        return if (id == INITIAL) File(dir, "$INITIAL.gpkg") else File(dir, "projet-$id/$id.gpkg")
    }

    fun racine(actuel: File): File {
        val dir = requireNotNull(actuel.parentFile)
        return if (actuel.nameWithoutExtension == INITIAL) dir else requireNotNull(dir.parentFile)
    }

    fun disponibles(dir: File): List<String> {
        val noms = dir.listFiles().orEmpty().filter { it.isDirectory && it.name.startsWith("projet-") }
            .map { it.name.removePrefix("projet-") }
        return (noms + INITIAL).distinct().filter {
            it.isNotBlank() && it == Releve.slug(it) && fichier(dir, it).isFile
        }.sorted()
    }

    /** Seule la définition traverse les projets, jamais les mesures ou les pièces jointes. */
    fun modele(source: JSONObject): JSONObject = JSONObject()
        .put("nom", source.getString("nom"))
        .put("titre", source.opt("titre") ?: JSONObject.NULL)
        .put("geometrie", source.getString("geometrie"))
        .put("champs", JSONArray(source.getJSONArray("champs").toString()))

    fun ouvrir(f: File) = Releve.op("projet_ouvrir", "chemin" to f.path).getJSONArray("couches")

    fun creer(actuel: File, nom: String, couches: List<JSONObject>): File {
        val id = Releve.slug(nom)
        require(id.isNotEmpty()) { "Donnez un nom au projet." }
        val destination = fichier(racine(actuel), id)
        val definitions = couches.map(::modele)
        // Le moteur crée lui-même l’en-tête du GeoPackage. Un fichier vide serait refusé.
        val dir = requireNotNull(destination.parentFile)
        require(id != INITIAL && !dir.exists()) { "Le projet $id existe déjà." }
        check(dir.mkdir()) { "Impossible de créer le dossier du projet." }
        try {
            ouvrir(destination)
        } catch (e: Exception) {
            dir.delete()
            throw e
        }
        try {
            for (definition in definitions) Releve.op("couche_creer", "couche" to definition)
        } catch (e: Exception) {
            // Le moteur garde une seule session. Rétablir son fichier avant de retirer la création incomplète.
            ouvrir(actuel)
            destination.delete()
            dir.delete()
            throw e
        }
        return destination
    }
}
