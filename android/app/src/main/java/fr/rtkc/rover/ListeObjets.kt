// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.os.Handler
import android.os.Looper
import android.text.Editable
import android.text.TextWatcher
import android.view.LayoutInflater
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.view.inputmethod.EditorInfo
import android.widget.BaseAdapter
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.TextView
import org.json.JSONObject
import java.util.concurrent.Executors
import java.util.concurrent.Future

internal object ListeObjets {
    fun ouvrir(
        activite: Activity,
        titre: String,
        couche: JSONObject,
        objets: List<JSONObject>,
        choisir: (RechercheObjets.Ligne) -> Unit,
    ) {
        fun dp(v: Int) = (v * activite.resources.displayMetrics.density + 0.5f).toInt()
        val aide = TextView(activite).apply {
            accessibilityLiveRegion = View.ACCESSIBILITY_LIVE_REGION_POLITE
            text = "Chargement…"
        }
        val recherche = EditText(activite).apply {
            hint = "Nom, attribut ou n° d’objet"
            setSingleLine()
            minHeight = dp(48)
            imeOptions = EditorInfo.IME_ACTION_DONE
        }
        val adaptateur = Lignes(activite, dp(48))
        val liste = ListView(activite).apply { adapter = adaptateur }
        val panneau = LinearLayout(activite).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(8))
            isFocusableInTouchMode = true
            addView(recherche)
            addView(aide)
            addView(liste, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
        }
        val dialogue = AlertDialog.Builder(activite)
            .setTitle(titre)
            .setView(panneau)
            .setNegativeButton("Retour", null)
            .create()
        val ui = Handler(Looper.getMainLooper())
        val service = Executors.newSingleThreadExecutor()
        // Index et filtrage sont exécutés dans l'ordre sur le même thread.
        var index: RechercheObjets? = null
        var filtre = 0
        var attente: Runnable? = null
        var travail: Future<*>? = null

        fun filtrer() {
            attente?.let(ui::removeCallbacks)
            travail?.cancel(false)
            val saisie = recherche.text.toString()
            val version = ++filtre
            liste.isEnabled = false
            val lancer = Runnable {
                travail = service.submit {
                    val resultat = runCatching {
                        val donnees = index ?: RechercheObjets(couche, objets).also { index = it }
                        donnees.chercher(saisie)
                    }
                    ui.post {
                        if (!dialogue.isShowing || activite.isDestroyed || version != filtre) return@post
                        val lignes = resultat.getOrNull().orEmpty()
                        adaptateur.afficher(lignes)
                        aide.text = when {
                            resultat.isFailure -> "Lecture des objets impossible"
                            objets.isEmpty() -> "Aucun objet dans cette couche"
                            lignes.isEmpty() -> "Aucun résultat"
                            lignes.size == 1 -> "1 objet sur ${objets.size}"
                            else -> "${lignes.size} objets sur ${objets.size}"
                        }
                        liste.setSelection(0)
                        liste.isEnabled = true
                    }
                }
            }
            attente = lancer
            ui.postDelayed(lancer, if (saisie.isEmpty()) 0 else 120)
        }

        recherche.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) { filtrer() }
            override fun afterTextChanged(s: Editable?) {}
        })
        liste.setOnItemClickListener { _, _, position, _ ->
            if (liste.isEnabled) {
                val objet = adaptateur.getItem(position)
                dialogue.dismiss()
                choisir(objet)
            }
        }
        fun liberer() {
            attente?.let(ui::removeCallbacks)
            travail?.cancel(false)
            service.shutdownNow()
        }
        dialogue.setOnDismissListener { liberer() }
        panneau.addOnAttachStateChangeListener(object : View.OnAttachStateChangeListener {
            override fun onViewAttachedToWindow(v: View) {}
            override fun onViewDetachedFromWindow(v: View) { liberer() }
        })
        dialogue.window?.setSoftInputMode(
            WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_HIDDEN or WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE,
        )
        dialogue.show()
        dialogue.window?.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
        panneau.requestFocus()
        filtrer()
    }

    private class Lignes(private val contexte: Context, private val hauteur: Int) : BaseAdapter() {
        private var lignes = emptyList<RechercheObjets.Ligne>()

        fun afficher(resultats: List<RechercheObjets.Ligne>) {
            lignes = resultats
            notifyDataSetChanged()
        }

        override fun getCount() = lignes.size
        override fun getItem(position: Int) = lignes[position]
        override fun getItemId(position: Int) = getItem(position).numero
        override fun hasStableIds() = true

        override fun getView(position: Int, convertView: View?, parent: ViewGroup): View {
            val ligne = convertView as? TextView ?: (LayoutInflater.from(contexte)
                .inflate(android.R.layout.simple_list_item_1, parent, false) as TextView).apply {
                minHeight = hauteur
            }
            ligne.text = getItem(position).titre
            return ligne
        }
    }
}
