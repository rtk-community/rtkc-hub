// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.database.sqlite.SQLiteDatabase
import android.graphics.Bitmap
import android.provider.MediaStore
import android.widget.Button
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import java.io.File

/** Gestion du formulaire et consultation des photos intégrées au GeoPackage. */
internal class PhotosReleve(private val activite: Activity) {
    companion object {
        private const val CHOISIR = 43
        private const val PRENDRE = 44

        private fun termine(saisie: SaisieAttributs, erreur: String?) {
            saisie.demande = null
            saisie.erreur = erreur
            saisie.actualiser?.invoke()
        }
    }

    private data class Photo(val fid: Long, val champ: String)
    private var lectureEnCours = false

    fun champ(conteneur: LinearLayout, etiquette: String, nom: String, saisie: SaisieAttributs): () -> Unit {
        val ligne = LinearLayout(activite)
        val statut = TextView(activite)
        conteneur.addView(statut)
        conteneur.addView(ligne)
        fun action(label: String, description: String, onClick: () -> Unit): Button {
            return Button(activite).apply {
                text = label
                contentDescription = "$description · $etiquette"
                setOnClickListener { onClick() }
                ligne.addView(this, LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f))
            }
        }
        val ajouter = action("Ajouter…", "Ajouter une photo") {
            if (saisie.demande == null && !lectureEnCours) choisir(etiquette, nom, saisie)
        }
        val voir = action("Voir", "Voir la photo") {
            saisie.photos[nom]?.let { octets ->
                enArrierePlan({ PhotoReleve.image(octets) }) {
                    if (saisie.actualiser != null && saisie.photos[nom] === octets) afficher(etiquette, it)
                }
            }
        }
        val retirer = action("Retirer", "Retirer la photo") {
            if (saisie.demande == null) {
                saisie.photos.remove(nom)
                saisie.actualiser?.invoke()
            }
        }
        return {
            val associee = saisie.photos.containsKey(nom)
            val libre = saisie.demande == null
            statut.text = if (associee) "Photo jointe" else "Aucune photo"
            ajouter.isEnabled = libre
            voir.isEnabled = associee && libre
            retirer.isEnabled = associee && libre
        }
    }

    private fun choisir(titre: String, nom: String, saisie: SaisieAttributs) {
        AlertDialog.Builder(activite)
            .setTitle(titre)
            .setItems(arrayOf("Choisir une image", "Prendre une photo (aperçu)")) { _, i ->
                if (saisie.demande != null) return@setItems
                val intention = if (i == 0) {
                    Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("image/*")
                } else {
                    Intent(MediaStore.ACTION_IMAGE_CAPTURE)
                }
                val code = if (i == 0) CHOISIR else PRENDRE
                saisie.demande = SaisieAttributs.Demande(nom, code)
                saisie.actualiser?.invoke()
                try {
                    @Suppress("DEPRECATION")
                    activite.startActivityForResult(intention, code)
                } catch (_: android.content.ActivityNotFoundException) {
                    termine(saisie, "Aucune application disponible")
                } catch (_: SecurityException) {
                    termine(saisie, "Accès à l’application refusé")
                }
            }.show()
    }

    fun resultat(requete: Int, resultat: Int, retour: Intent?, saisie: SaisieAttributs?): Boolean {
        if (requete != CHOISIR && requete != PRENDRE) return false
        val demande = saisie?.demande
        if (demande == null) {
            if (resultat == Activity.RESULT_OK) message("Formulaire interrompu, la photo n’a pas été ajoutée")
            return true
        }
        if (demande.code != requete || demande.chargement) return true
        if (resultat != Activity.RESULT_OK) {
            termine(saisie, null)
            return true
        }
        demande.chargement = true
        val contenu = activite.applicationContext.contentResolver
        // Le résultat met à jour l'état retenu, y compris si l'activité change pendant le décodage.
        Thread {
            val octets = runCatching {
                val image = if (requete == CHOISIR) {
                    val uri = requireNotNull(retour?.data) { "Aucune image reçue" }
                    val entree = requireNotNull(contenu.openInputStream(uri)) { "Fichier indisponible" }
                    PhotoReleve.image(entree.use { PhotoReleve.lire(it) })
                } else {
                    @Suppress("DEPRECATION")
                    requireNotNull(retour?.getParcelableExtra<Bitmap>("data")) { "Aucun aperçu reçu de l’appareil photo" }
                }
                try {
                    PhotoReleve.jpeg(image)
                } finally {
                    image.recycle()
                }
            }
            android.os.Handler(android.os.Looper.getMainLooper()).post {
                if (saisie.demande !== demande) return@post
                val erreur = octets.fold({
                    if (saisie.joindre(demande.champ, it)) null else "Les photos de cet objet dépasseraient 4 Mio"
                }, { it.message ?: "Photo indisponible" })
                termine(saisie, erreur)
            }
        }.start()
        return true
    }

    fun exportTropVolumineux(projet: File, couche: String): Boolean = base(projet) { db ->
        db.rawQuery(
            "SELECT COALESCE(SUM(length(contenu)), 0) FROM releve_photos WHERE couche = ?", arrayOf(couche),
        ).use { c -> c.moveToFirst() && c.getLong(0) > PhotoReleve.LIMITE_SOURCE }
    }

    fun fidPhotoEnregistree(projet: File, couche: String, attributs: org.json.JSONObject): Long? {
        for (champ in attributs.keys()) {
            val nom = attributs.optJSONObject(champ)?.optString("nom") ?: continue
            if (!nom.matches(Regex("[0-9a-f]{32}\\.jpg"))) continue
            val fid = base(projet) { db ->
                db.rawQuery(
                    "SELECT fid FROM releve_photos WHERE couche = ? AND champ = ? AND substr(nom, -36) = ?",
                    arrayOf(couche, champ, nom),
                ).use { c -> if (c.moveToFirst()) c.getLong(0) else null }
            }
            if (fid != null) return fid
        }
        return null
    }

    fun consulter(projet: File, couche: String, titres: Map<String, String>, estActive: () -> Boolean) {
        if (titres.isEmpty()) return message("Aucun champ photo dans cette couche")
        enArrierePlan({
            base(projet) { db ->
                db.rawQuery(
                    "SELECT fid, champ FROM releve_photos WHERE couche = ? ORDER BY fid, champ", arrayOf(couche),
                ).use { c -> buildList { while (c.moveToNext()) add(Photo(c.getLong(0), c.getString(1))) } }
            }
        }) { photos ->
            if (!estActive()) return@enArrierePlan
            if (photos.isEmpty()) return@enArrierePlan message("Aucune photo dans cette couche")
            val noms = photos.map { "Objet n° ${it.fid} · ${titres[it.champ] ?: it.champ}" }
            AlertDialog.Builder(activite)
                .setTitle("Photos de la couche")
                .setItems(noms.toTypedArray()) { _, i ->
                    val p = photos[i]
                    enArrierePlan({
                        val octets = base(projet) { db ->
                            // Lire un seul BLOB et borner sa taille avant d'allouer le CursorWindow.
                            db.rawQuery(
                                """SELECT contenu FROM releve_photos
                                    WHERE couche = ? AND fid = ? AND champ = ?
                                    AND length(contenu) BETWEEN 1 AND CAST(? AS INTEGER)""".trimIndent(),
                                arrayOf(couche, p.fid.toString(), p.champ, PhotoReleve.LIMITE_PHOTO.toString()),
                            ).use { c ->
                                require(c.moveToFirst()) { "Photo absente ou supérieure à 1 Mio" }
                                c.getBlob(0)
                            }
                        }
                        PhotoReleve.image(octets)
                    }) { if (estActive()) afficher(noms[i], it) }
                }
                .setNegativeButton("Fermer", null)
                .show()
        }
    }

    private fun <T> base(projet: File, lire: (SQLiteDatabase) -> T): T =
        synchronized(Releve.verrou) {
            SQLiteDatabase.openDatabase(projet.absolutePath, null, SQLiteDatabase.OPEN_READONLY).use(lire)
        }

    private fun afficher(titre: String, photo: Bitmap) {
        val image = ImageView(activite).apply {
            setImageBitmap(photo)
            adjustViewBounds = true
            scaleType = ImageView.ScaleType.FIT_CENTER
            contentDescription = titre
        }
        val d = AlertDialog.Builder(activite).setTitle(titre).setView(image)
            .setPositiveButton("Fermer", null).create()
        d.setOnDismissListener { image.setImageDrawable(null) }
        d.show()
    }

    private fun message(texte: String) = Toast.makeText(activite, texte, Toast.LENGTH_LONG).show()

    private fun <T> enArrierePlan(
        travail: () -> T,
        echec: (String) -> Unit = ::message,
        fini: (T) -> Unit,
    ) {
        if (lectureEnCours) return echec("Lecture d’une photo en cours")
        lectureEnCours = true
        Thread {
            val sortie = try {
                Result.success(travail())
            } catch (e: Exception) {
                Result.failure(e)
            }
            activite.runOnUiThread {
                lectureEnCours = false
                if (!activite.isFinishing && !activite.isDestroyed) {
                    sortie.fold(fini) { echec(it.message ?: "Photo indisponible") }
                }
            }
        }.start()
    }
}
