// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import kotlin.math.hypot

/** Les coordonnées sont projetées à l'écran avec le même calcul que pour le dessin. */
object SelectionCarte {
    data class Pixel(val x: Double, val y: Double)

    private fun distanceSegment(p: Pixel, a: Pixel, b: Pixel): Double {
        val dx = b.x - a.x
        val dy = b.y - a.y
        val longueurCarree = dx * dx + dy * dy
        if (longueurCarree == 0.0) return hypot(p.x - a.x, p.y - a.y)
        val t = ((dx * (p.x - a.x) + dy * (p.y - a.y)) / longueurCarree).coerceIn(0.0, 1.0)
        return hypot(p.x - a.x - t * dx, p.y - a.y - t * dy)
    }

    /** Distance à l'objet. L'intérieur d'une surface compte comme une sélection directe. */
    fun distance(p: Pixel, genre: String, sommets: List<Pixel>): Double {
        if (genre == "point" || sommets.size < 2) {
            return sommets.minOfOrNull { q -> hypot(p.x - q.x, p.y - q.y) } ?: Double.POSITIVE_INFINITY
        }
        var proche = Double.POSITIVE_INFINITY
        var interieur = false
        val surface = genre == "surface" && sommets.size >= 3
        val debut = if (surface) 0 else 1
        for (i in debut until sommets.size) {
            val a = sommets[if (i == 0) sommets.lastIndex else i - 1]
            val b = sommets[i]
            proche = minOf(proche, distanceSegment(p, a, b))
            if (surface && (a.y > p.y) != (b.y > p.y) &&
                p.x < a.x + (b.x - a.x) * (p.y - a.y) / (b.y - a.y)
            ) {
                interieur = !interieur
            }
        }
        return if (interieur) 0.0 else proche
    }

    /** En cas d'égalité, l'objet dessiné au premier plan est proposé en premier. */
    fun <T> proches(objets: List<T>, rayon: Double, distance: (T) -> Double): List<T> =
        objets.asReversed().mapNotNull { objet ->
            val ecart = distance(objet)
            (objet to ecart).takeIf { ecart <= rayon }
        }.sortedBy { it.second }.map { it.first }
}
