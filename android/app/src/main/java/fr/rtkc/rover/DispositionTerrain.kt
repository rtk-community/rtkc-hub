// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

/** Dimensions de la fenêtre en dp, y compris en écran partagé. */
data class DispositionTerrain(val largeur: Int, val hauteur: Int, val echelle: Float) {
    val lateral = largeur >= 600 && largeur > hauteur
    val panneau = if (lateral) (largeur * 0.45f).toInt().coerceIn(300, 400) else largeur
    val largeurCarte = if (lateral) largeur - panneau else largeur
    val enteteMax = (hauteur * 0.27f).toInt().coerceAtLeast(48)
    val commandesMax = (hauteur * 0.43f).toInt().coerceAtLeast(96)
    val empiler = panneau < 300 || echelle > 1.25f
    val outilsCompacts = largeurCarte < 440 || hauteur < 500 || empiler
    val largeurOutils = minOf(if (outilsCompacts) 96 else 164, largeurCarte * 2 / 5)
    val largeurEtat = (largeurCarte - largeurOutils - 20).coerceIn(48, 260)
}
