// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import android.database.sqlite.SQLiteDatabase
import android.database.sqlite.SQLiteStatement
import org.json.JSONObject
import java.io.File

/** Édition de champs utilisateur dans un GeoPackage de relevé. */
object EditionAttributs {
    data class Changement(val champ: String, val avant: Any?, val apres: Any?)

    val types = setOf("texte", "nombre", "entier", "liste", "case", "date")
    private val nom = Regex("[a-z][a-z0-9_]{0,39}")
    private val prefixesReserves = listOf("gpkg_", "sqlite_", "rtree_", "releve_")
    // Voir QUALITE et valider dans c_port/rover/src/rl_couches.c.
    private val champsReserves = setOf(
        "fid", "geom", "horodatage", "lat", "lon", "h_ellipsoide_m", "e_l93", "n_l93",
        "altitude_m", "systeme_altitude", "hauteur_instrument_m", "qualite", "epoques",
        "fixe_pct", "ecart_type_e_m", "ecart_type_n_m", "ecart_type_u_m", "sigma_plan_m",
        "sigma_haut_m", "age_corrections_max_s", "satellites", "base", "base_id",
        "repere", "longueur_m", "surface_m2",
    )
    private val formatDate = Regex("([0-9]{4})-([0-9]{2})-([0-9]{2})")

    fun initiale(champ: JSONObject, proprietes: JSONObject): String? {
        val cle = champ.getString("nom")
        if (proprietes.isNull(cle)) return null
        return when (proprietes[cle]) {
            true -> "oui"
            false -> "non"
            else -> proprietes.get(cle).toString()
        }
    }

    fun valeursListe(champ: JSONObject): List<String> {
        val valeurs = champ.optJSONArray("valeurs") ?: return emptyList()
        return (0 until valeurs.length()).map(valeurs::getString)
    }

    private fun dateValide(saisie: String): Boolean {
        val date = formatDate.matchEntire(saisie) ?: return false
        val (annee, mois, jour) = date.groupValues.drop(1).map(String::toInt)
        val bissextile = annee % 4 == 0 && (annee % 100 != 0 || annee % 400 == 0)
        val jours = when (mois) {
            2 -> if (bissextile) 29 else 28
            4, 6, 9, 11 -> 30
            in 1..12 -> 31
            else -> return false
        }
        return jour in 1..jours
    }

    /** Les valeurs inchangées restent intactes, même dans un projet ancien. */
    fun changements(couche: JSONObject, proprietes: JSONObject, saisies: Map<String, String?>): List<Changement> {
        val champs = Releve.fields(couche).associateBy { it.getString("nom") }
        return saisies.mapNotNull { (cle, saisie) ->
            val champ = champs[cle]
            require(cle.matches(nom) && cle !in champsReserves && champ?.optString("type") in types) {
                "Champ non modifiable « $cle »"
            }
            checkNotNull(champ)
            if (saisie == initiale(champ, proprietes)) return@mapNotNull null
            val titre = champ.optString("titre").takeIf { !champ.isNull("titre") && it.isNotBlank() } ?: cle
            val type = champ.getString("type")
            val valeur = saisie?.takeUnless(String::isBlank)
            val apres: Any? = if (valeur == null) {
                require(!champ.optBoolean("obligatoire")) { "« $titre » est obligatoire" }
                null
            } else {
                val convertie: Any? = when (type) {
                    "texte" -> valeur
                    "nombre" -> valeur.trim().replace(',', '.').toDoubleOrNull()?.takeIf(Double::isFinite)
                    "entier" -> valeur.trim().toLongOrNull()
                    "liste" -> valeur.takeIf { it in valeursListe(champ) }
                    "case" -> when (valeur) {
                        "oui" -> true
                        "non" -> false
                        else -> null
                    }
                    "date" -> valeur.takeIf(::dateValide)
                    else -> null
                }
                requireNotNull(convertie) { "Valeur invalide pour « $titre »" }
            }
            Changement(cle, if (proprietes.isNull(cle)) null else proprietes[cle], apres)
        }
    }

    internal data class Requete(val sql: String, val parametres: List<Any?>)

    /** Les conditions sur les valeurs lues évitent d'écraser une modification intervenue entre-temps. */
    internal fun requete(couche: String, fid: Long, valeurs: List<Changement>): Requete? {
        require(couche.matches(nom) && prefixesReserves.none(couche::startsWith)) { "Couche invalide" }
        require(valeurs.all { it.champ.matches(nom) && it.champ !in champsReserves }) { "Champ non modifiable" }
        if (valeurs.isEmpty()) return null
        val miseAJour = valeurs.joinToString { "\"${it.champ}\" = ?" }
        val conditions = valeurs.joinToString(" AND ") { "\"${it.champ}\" IS ?" }
        return Requete(
            """UPDATE "$couche" SET $miseAJour WHERE fid = ? AND $conditions""",
            valeurs.map { it.apres } + listOf(fid) + valeurs.map { it.avant },
        )
    }

    fun enregistrer(fichier: File, couche: String, fid: Long, valeurs: List<Changement>) {
        val modification = requete(couche, fid, valeurs) ?: return
        val options = SQLiteDatabase.OPEN_READWRITE or SQLiteDatabase.NO_LOCALIZED_COLLATORS
        synchronized(Releve.verrou) {
            SQLiteDatabase.openDatabase(fichier.path, null, options).use { db ->
                db.beginTransactionNonExclusive()
                try {
                    val reconnue = db.rawQuery(
                        "SELECT 1 FROM gpkg_contents JOIN releve_couches ON nom = table_name " +
                            "WHERE table_name = ? AND data_type = 'features'",
                        arrayOf(couche),
                    ).use { it.moveToFirst() }
                    check(reconnue) { "Cette couche n’est plus disponible" }
                    db.compileStatement(modification.sql).use { requete ->
                        modification.parametres.forEachIndexed { i, valeur -> requete.lier(i + 1, valeur) }
                        check(requete.executeUpdateDelete() == 1) {
                            "L’objet a changé ou a été supprimé. Rouvrez sa fiche."
                        }
                    }
                    db.execSQL(
                        "UPDATE gpkg_contents SET last_change = strftime('%Y-%m-%dT%H:%M:%fZ','now') WHERE table_name = ?",
                        arrayOf(couche),
                    )
                    db.setTransactionSuccessful()
                } finally {
                    db.endTransaction()
                }
            }
        }
    }

    private fun SQLiteStatement.lier(index: Int, valeur: Any?) {
        when (valeur) {
            null -> bindNull(index)
            is Boolean -> bindLong(index, if (valeur) 1 else 0)
            is Float, is Double -> bindDouble(index, (valeur as Number).toDouble())
            is Number -> bindLong(index, valeur.toLong())
            is String -> bindString(index, valeur)
            else -> error("Type d’attribut inconnu")
        }
    }
}
