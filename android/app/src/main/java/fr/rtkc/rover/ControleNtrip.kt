// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.content.pm.PackageManager
import android.hardware.usb.UsbManager
import android.os.Build
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView

/** Commandes du client NTRIP depuis l'écran de relevé. */
internal class ControleNtrip(
    private val activite: Activity,
    private val prefs: Prefs,
    private val disponible: () -> Boolean,
    private val message: (String) -> Unit,
) {
    fun afficher() {
        val espace = (20 * activite.resources.displayMetrics.density).toInt()
        val boite = LinearLayout(activite).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(espace, espace / 2, espace, espace / 2)
        }
        val etat = TextView(activite).apply {
            textSize = 16f
            setPadding(0, 0, 0, espace / 2)
            boite.addView(this)
        }
        val dialogue = AlertDialog.Builder(activite)
            .setTitle("Corrections NTRIP")
            .setView(ScrollView(activite).apply { addView(boite) })
            .setNegativeButton("Fermer", null)
            .create()
        val profil = bouton(boite, "Changer de profil…") {
            if (modifiable()) choisirProfil()
        }
        val service = bouton(boite, "Démarrer le rover") {
            if (modifiable()) {
                if (RoverService.snapshot.running) {
                    if (RoverService.snapshot.casterActif != prefs.casterSelectionne()) confirmerArret()
                    else envoyer(RoverService.ACTION_STOP)
                } else {
                    demarrer()
                }
            }
        }
        val reglages = bouton(boite, "Réglages du récepteur et des profils") {
            if (modifiable()) {
                dialogue.dismiss()
                ouvrirReglages()
            }
        }
        val actualiser = object : Runnable {
            override fun run() {
                if (!dialogue.isShowing || activite.isDestroyed || activite.isFinishing) return
                val s = RoverService.snapshot
                val souhaite = prefs.casterSelectionne()
                val texte = buildString {
                    append(ClientNtrip.details(s.running, s.casterActif, souhaite, s.status, s.position))
                    if (s.running) append("\nRécepteur · ").append(s.link)
                    if (!disponible()) append("\nTerminez la saisie ou l’implantation pour modifier les réglages.")
                }
                if (etat.text.toString() != texte) etat.text = texte
                val commande = when {
                    !s.running -> "Démarrer le rover"
                    s.casterActif != souhaite -> "Arrêter pour appliquer le profil"
                    else -> "Arrêter le rover"
                }
                if (service.text.toString() != commande) service.text = commande
                for (b in listOf(profil, service, reglages)) b.isEnabled = disponible()
                etat.postDelayed(this, 1000)
            }
        }
        dialogue.setOnDismissListener { etat.removeCallbacks(actualiser) }
        dialogue.show()
        actualiser.run()
    }

    private fun bouton(parent: LinearLayout, titre: String, onClick: () -> Unit) =
        Button(activite).apply {
            isAllCaps = false
            text = titre
            minHeight = (48 * activite.resources.displayMetrics.density).toInt()
            setOnClickListener { onClick() }
            parent.addView(this)
        }

    private fun modifiable(): Boolean {
        if (disponible()) return true
        message("Terminez la saisie ou l’implantation avant de modifier les corrections.")
        return false
    }

    private fun choisirProfil() {
        val profils = listOf<Caster?>(null) + prefs.casters().sortedBy { it.name }
        val courant = profils.indexOfFirst { it?.id.orEmpty() == prefs.selectedCaster }.coerceAtLeast(0)
        val titres = profils.map(ClientNtrip::libelle) + "Choisir le profil Centipède standard"
        AlertDialog.Builder(activite)
            .setTitle("Profil NTRIP au prochain démarrage")
            .setSingleChoiceItems(titres.toTypedArray(), courant) { dialogue, i ->
                if (modifiable()) {
                    if (i == profils.size) prefs.choisirCentipede()
                    else prefs.selectedCaster = profils[i]?.id.orEmpty()
                }
                dialogue.dismiss()
            }
            .setNegativeButton("Annuler", null)
            .show()
    }

    private fun confirmerArret() {
        AlertDialog.Builder(activite)
            .setTitle("Appliquer le profil NTRIP")
            .setMessage("Le récepteur et les corrections seront arrêtés. Appuyez ensuite sur « Démarrer le rover » pour charger le profil choisi.")
            .setPositiveButton("Arrêter") { _, _ ->
                if (modifiable()) envoyer(RoverService.ACTION_STOP)
            }
            .setNegativeButton("Annuler", null)
            .show()
    }

    private fun ouvrirReglages() {
        activite.startActivity(Intent(activite, MainActivity::class.java))
    }

    private fun demarrer() {
        val motif = when (prefs.linkKind) {
            "usb" -> {
                val manager = activite.getSystemService(UsbManager::class.java)
                val dev = UsbSerialLink.find(activite, prefs.usbDevice)
                when {
                    dev == null -> "Branchez ou choisissez un récepteur USB."
                    manager?.hasPermission(dev) != true -> "Autorisez le récepteur USB depuis les réglages."
                    else -> null
                }
            }
            "bt", "ble" -> {
                val adresse = if (prefs.linkKind == "bt") prefs.btAddress else prefs.bleAddress
                when {
                    adresse.isBlank() -> "Choisissez un récepteur Bluetooth."
                    Build.VERSION.SDK_INT >= 31 &&
                        activite.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) != PackageManager.PERMISSION_GRANTED ->
                        "Autorisez le Bluetooth depuis l’écran des réglages."
                    else -> null
                }
            }
            "tcp" -> if (prefs.tcpAddress.isBlank()) "Renseignez l’adresse du récepteur TCP." else null
            else -> null
        }
        if (motif == null) {
            confirmerGga(activite, prefs) { envoyer(RoverService.ACTION_START) }
        } else {
            AlertDialog.Builder(activite)
                .setTitle("Récepteur à configurer")
                .setMessage(motif)
                .setPositiveButton("Réglages") { _, _ -> if (modifiable()) ouvrirReglages() }
                .setNegativeButton("Annuler", null)
                .show()
        }
    }

    private fun envoyer(action: String) {
        try {
            RoverService.send(activite, action)
        } catch (_: Exception) {
            message("Commande du rover indisponible. Vérifiez le récepteur et ses autorisations.")
        }
    }
}

internal fun confirmerGga(ecran: Activity, prefs: Prefs, demarrer: () -> Unit) {
    val c = prefs.casterSelectionne()
    if (c == null || !ClientNtrip.envoieGga(c)) return demarrer()
    val transport = if (c.tls) "TLS" else "connexion sans chiffrement"
    AlertDialog.Builder(ecran)
        .setTitle("Transmettre votre position ?")
        .setMessage("Le récepteur enverra sa position GGA à ${c.host}:${c.port}/${c.mountpoint} toutes les 10 s ($transport).")
        .setPositiveButton("Démarrer") { _, _ -> if (prefs.casterSelectionne() == c) demarrer() }
        .setNegativeButton("Annuler", null).show()
}
