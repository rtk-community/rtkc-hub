// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import android.app.Activity
import android.app.AlertDialog
import android.os.SystemClock
import android.text.Editable
import android.text.InputType
import android.text.TextWatcher
import android.view.View
import android.widget.*
import kotlin.concurrent.thread

/** Lecture à la demande. Les observations et le texte de la question restent locaux par défaut. */
internal class AssistantTerrain(private val ecran: Activity) {
    private val marge = (16 * ecran.resources.displayMetrics.density).toInt()
    private fun colonne() = LinearLayout(ecran).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(marge, marge / 2, marge, marge)
    }
    private fun LinearLayout.texte(t: String) = TextView(ecran).apply {
        text = t
        textSize = 16f
        setPadding(0, marge / 2, 0, marge / 2)
    }.also { addView(it) }
    private fun LinearLayout.bouton(nom: String, action: () -> Unit) = Button(ecran).apply {
        text = nom
        isAllCaps = false
        setOnClickListener { action() }
    }.also { addView(it) }
    private fun dialogue(titre: String, vue: View) = AlertDialog.Builder(ecran)
        .setTitle(titre).setView(ScrollView(ecran).apply { addView(vue) })
        .setNegativeButton("Fermer", null).create()

    private fun instantane() = RoverService.snapshot.let { AssistanceRover(it.running, it.position, it.status) }

    fun ouvrir() {
        val contenu = colonne()
        val etat = contenu.texte("")
        val reponse = contenu.texte("")
        val question = EditText(ecran).apply {
            hint = "Pourquoi ai-je perdu le fixe ?"
            isSaveEnabled = false
            maxLines = 3
        }
        var sujet = instantane().priorite()
        fun actualiser(choix: AssistanceRover.Sujet? = null) {
            val bilan = instantane()
            sujet = choix ?: bilan.priorite()
            etat.text = bilan.local() + "\nGalileo OSNMA · " +
                StatutGalileo.texte(RoverService.snapshot.status.takeIf { bilan.marche }) +
                "\nSV indique le nombre de satellites dont les données sont authentifiées selon le récepteur, sur le nombre rapporté. Cette indication ne garantit pas la position."
            reponse.text = bilan.conseil(sujet)
        }
        actualiser()
        contenu.bouton("Actualiser le diagnostic") { actualiser() }
        contenu.texte("Question locale · fixe RTK, GGA, corrections, choix de base. Réponses guidées par les mesures.")
        contenu.addView(question)
        contenu.bouton("Expliquer") {
            val choix = AssistanceRover.sujet(question.text.toString())
            if (choix == null) reponse.text = "Sujet incertain. Essayez « Pourquoi NEAR ? » ou « Retard RTCM »."
            else actualiser(choix)
        }
        contenu.bouton("Session du Hub et signalement…") { hub(sujet) }
        dialogue("Assistant terrain", contenu).show()
    }

    private fun hub(initial: AssistanceRover.Sujet) {
        val contenu = colonne()
        val fenetre = dialogue("Mon Hub", contenu)
        contenu.texte("Adresse HTTPS du Hub, distincte du caster NTRIP. Le jeton d’appareil sert à retrouver vos sessions. Laissez-le vide pour un signalement anonyme.")
        val adresse = EditText(ecran).apply {
            hint = "https://…"
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI
            isSingleLine = true
        }
        val jeton = EditText(ecran).apply {
            hint = "Jeton d’appareil facultatif"
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
            isSaveEnabled = false
            isSingleLine = true
        }
        contenu.addView(adresse)
        contenu.addView(jeton)
        val resultat = contenu.texte("")
        adresse.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {}
            override fun afterTextChanged(s: Editable?) {
                jeton.text.clear()
                resultat.text = ""
            }
        })
        fenetre.setOnDismissListener { jeton.text.clear() }
        var occupe = false
        fun requete(envoi: Boolean, action: () -> String) {
            if (occupe) return
            occupe = true
            adresse.isEnabled = false
            jeton.isEnabled = false
            resultat.text = if (envoi) "Envoi en cours…" else "Lecture en cours…"
            thread(name = "rover-hub") {
                val texte = try {
                    action()
                } catch (e: ApiTerrain.Erreur) {
                    e.message ?: "Erreur du Hub"
                } catch (_: Exception) {
                    "Réponse indisponible."
                }
                ecran.runOnUiThread {
                    if (fenetre.isShowing && !ecran.isDestroyed) {
                        occupe = false
                        adresse.isEnabled = true
                        jeton.isEnabled = true
                        resultat.text = texte
                    }
                }
            }
        }
        fun api() = try {
            ApiTerrain(adresse.text.toString(), jeton.text.toString())
        } catch (e: ApiTerrain.Erreur) {
            resultat.text = e.message
            null
        }
        contenu.bouton("Lire les sessions de cet appareil") {
            if (occupe) return@bouton
            val client = api() ?: return@bouton
            val maintenant = SystemClock.elapsedRealtime()
            if (maintenant < prochainAcces) {
                resultat.text = "Patientez 10 secondes entre deux lectures."
                return@bouton
            }
            prochainAcces = maintenant + 10000
            requete(false) {
                val retour = client.session()
                val sessions = retour.getJSONArray("sessions")
                buildString {
                    append("Instantané · ").append(retour.optString("observed_at_utc", "heure inconnue"))
                    append("\nÀ actualiser après ").append(retour.optInt("stale_after_s", 20)).append(" s.")
                    if (sessions.length() == 0) append("\nAucune session associée. Vérifiez le profil d’appareil utilisé pour NTRIP.")
                    for (i in 0 until sessions.length()) {
                        append("\n\n").append(AssistanceRover.session(sessions.getJSONObject(i)))
                    }
                }
            }
        }
        contenu.texte("Problème observé")
        val sujets = AssistanceRover.Sujet.entries
        val choix = Spinner(ecran).apply {
            adapter = ArrayAdapter(ecran, android.R.layout.simple_spinner_dropdown_item, sujets.map { it.libelle })
            setSelection(initial.ordinal)
        }
        contenu.addView(choix)
        val joindre = CheckBox(ecran).apply { text = "Joindre les indicateurs techniques sans coordonnées" }
        contenu.addView(joindre)
        contenu.bouton("Prévisualiser le signalement") {
            if (occupe) return@bouton
            val client = api() ?: return@bouton
            val version = ecran.packageManager.getPackageInfo(ecran.packageName, 0).versionName ?: "?"
            val rapport = instantane().rapport(sujets[choix.selectedItemPosition], joindre.isChecked, version)
            val identite = if (jeton.text.isBlank()) "Sans jeton" else "Avec jeton d’appareil"
            AlertDialog.Builder(ecran).setTitle("Confirmer l’envoi")
                .setMessage("${client.serveur}/api/v1/reports\n$identite\n\n${rapport.toString(2)}")
                .setNegativeButton("Annuler", null)
                .setPositiveButton("Envoyer") { _, _ ->
                    requete(true) { "Signalement accepté · ${client.signaler(rapport)}" }
                }.show()
        }
        fenetre.show()
    }

    private companion object {
        var prochainAcces = 0L
    }
}
