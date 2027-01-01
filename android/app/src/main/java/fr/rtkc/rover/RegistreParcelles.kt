// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import java.math.BigDecimal
import java.util.UUID

/** Historique des découpes. Les contours parents sont conservés pour permettre une annulation. */
object RegistreParcelles {
    private val TOLERANCE_SURFACE = BigDecimal("0.01")

    fun actives(toutes: List<ParcelleTerrain>): List<ParcelleTerrain> {
        val parents = toutes.mapNotNullTo(HashSet()) { it.origine.takeIf(String::isNotBlank) }
        return toutes.filterNot { it.id in parents }
    }

    /** Deux enfants. Pour les surfaces saisies, la partie A est à gauche de l'axe orienté. */
    fun diviser(parent: ParcelleTerrain, axe: List<PointPlan>, haA: String, haB: String): List<ParcelleTerrain> {
        require(parent.id.isNotBlank()) { "Parcelle d’origine sans identifiant." }
        require(axe.size == 2) { "Indiquez les deux points de l’axe de découpe." }
        val a = surfaceSaisie(haA, "A")
        val b = surfaceSaisie(haB, "B")
        val hectaresA = if (a == null && b == null) null else {
            val total = BigDecimal.valueOf(parent.aireM2)
            require((a == null || a < total) && (b == null || b < total)) {
                "Chaque surface doit être inférieure à celle de la parcelle."
            }
            if (a != null && b != null) {
                require((a + b - total).abs() <= TOLERANCE_SURFACE) {
                    "La somme des surfaces A et B doit correspondre à la parcelle à 0,01 m² près."
                }
            }
            val cibleA = a ?: total - checkNotNull(b)
            cibleA.movePointLeft(4).toDouble()
        }
        val (pointsA, pointsB) = DecoupeParcelle.decouper(parent.points, axe[0], axe[1], hectaresA)

        fun enfant(suffixe: String, points: List<PointPlan>) = parent.copy(
            id = UUID.randomUUID().toString(),
            nom = "${parent.nom} $suffixe",
            points = points,
            origine = parent.id,
        )
        return listOf(enfant("A", pointsA), enfant("B", pointsB))
    }

    /** Annule uniquement une découpe dont les deux enfants sont encore des feuilles. */
    fun annuler(toutes: List<ParcelleTerrain>, enfant: ParcelleTerrain): List<ParcelleTerrain> {
        val choisie = toutes.singleOrNull { it.id == enfant.id }
        require(choisie != null && choisie.origine.isNotBlank()) { "Cette parcelle n’a pas de découpe à annuler." }
        val idParent = choisie.origine
        require(toutes.count { it.id == idParent } == 1) { "La parcelle d’origine n’est plus disponible." }
        val enfants = toutes.filter { it.origine == idParent }
        val fratrie = enfants.mapTo(HashSet()) { it.id }
        require(enfants.size == 2 && fratrie.size == 2 && idParent !in fratrie) {
            "Les deux parties de la découpe doivent être présentes."
        }
        require(toutes.none { it.origine in fratrie }) {
            "Annulez d’abord les découpes réalisées sur les deux parties."
        }
        return toutes.filterNot { it.id in fratrie }
    }

    /** Convertit les hectares saisis en mètres carrés pour comparer le total décimal sans arrondi. */
    private fun surfaceSaisie(texte: String, partie: String): BigDecimal? {
        val saisie = texte.trim()
        if (saisie.isEmpty()) return null
        val ha = saisie.replace(',', '.').toBigDecimalOrNull()
        require(ha != null && ha.toDouble().let { it.isFinite() && it > 0.0 }) {
            "Indiquez une surface positive en hectares pour la partie $partie."
        }
        val m2 = ha.movePointRight(4)
        require(m2.toDouble().isFinite()) { "Surface de la partie $partie trop grande." }
        return m2
    }
}
