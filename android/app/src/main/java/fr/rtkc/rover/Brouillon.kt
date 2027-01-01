// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import android.util.AtomicFile
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

/** Conditions de calcul du relevé. Une reprise ne doit pas appliquer de nouveaux réglages. */
data class Conditions(val hauteur: Double, val regles: JSONObject, val base: JSONObject) {
    fun memeBase(autre: JSONObject) = base.optString("point_de_montage") == autre.optString("point_de_montage") &&
        base.optInt("id", -1) == autre.optInt("id", -1)
}

/** Un point en attente ou les sommets validés d'un tracé. Aucun objet créé à la lecture. */
data class Brouillon(val conditions: Conditions, val mesures: JSONArray, private val effectif: Long = -1) {
    fun coucheModifiee(couche: JSONObject) = effectif >= 0 && effectif != couche.optLong("objets", -1)

    fun texte(couche: JSONObject): String = JSONObject()
        .put("version", 1)
        .put("effectif", couche.optLong("objets", -1))
        .put("couche", couche.getString("nom"))
        .put("geometrie", couche.getString("geometrie"))
        .put("hauteur", conditions.hauteur)
        .put("regles", conditions.regles)
        .put("base", conditions.base)
        .put("sommets", mesures).toString()

    fun ecrire(fichier: File, couche: JSONObject) {
        val contenu = texte(couche).toByteArray()
        // Les anciens Android ne créent qu’un seul niveau de dossier.
        fichier.parentFile?.mkdirs()
        val f = AtomicFile(fichier)
        val out = f.startWrite()
        try {
            out.write(contenu)
            f.finishWrite(out)
        } catch (e: Exception) {
            f.failWrite(out)
            throw e
        }
    }

    companion object {
        fun fichier(dir: File, projet: File, couche: String) =
            File(File(File(dir, "brouillons"), projet.name), "$couche.json")

        fun lire(texte: String, couche: JSONObject): Brouillon {
            val b = JSONObject(texte)
            val type = couche.getString("geometrie")
            require(b.getInt("version") == 1 && b.getString("couche") == couche.getString("nom"))
            require(b.getString("geometrie") == type)
            val sommets = b.getJSONArray("sommets")
            require(sommets.length() > 0 && (type != "point" || sommets.length() == 1))
            for (i in 0 until sommets.length()) require(sommets.getJSONArray(i).length() > 0)
            val c = Conditions(b.getDouble("hauteur"), b.getJSONObject("regles"), b.getJSONObject("base"))
            return Brouillon(c, sommets, b.optLong("effectif", -1))
        }
    }
}
