// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.hypot
import kotlin.math.log10
import kotlin.math.pow
import kotlin.math.sin

internal object ProjectionRelief {
    const val LIMITE_AFFICHAGE = 3000

    data class Position(val est: Double, val nord: Double, val altitude: Double)
    data class Systeme(val repere: String, val altitude: String, val importe: Boolean = false)
    data class Point(val position: Position, val systeme: Systeme, val nom: String)
    data class Etendue(val centre: Position, val rayon: Double, val basse: Double, val haute: Double)
    data class Nuage(val systeme: Systeme, val points: List<Point>, val total: Int, val etendue: Etendue)
    data class Releve3D(val nuages: List<Nuage>, val pointsEcartes: Int)
    data class Comparaison(val distance: Double, val denivele: Double, val pente: Double?)

    private val qualitesMesurees = setOf("autonomous", "dgnss", "pps", "fixed", "float")

    private fun point(objet: JSONObject): Point? {
        val p = objet.optJSONObject("proprietes") ?: return null
        if (p.optString("qualite") !in qualitesMesurees || p.optLong("epoques", 0) <= 0) return null
        val e = p.optDouble("e_l93")
        val n = p.optDouble("n_l93")
        val z = p.optDouble("altitude_m")
        if (!coordonneesValides(e) || !coordonneesValides(n) || !coordonneesValides(z)) return null
        val repere = p.opt("repere") as? String ?: return null
        val altitude = p.opt("systeme_altitude") as? String ?: return null
        val systeme = Systeme(repere.trim(), altitude.trim())
        if (systeme.repere.isEmpty() || systeme.altitude.isEmpty()) return null
        val nom = (p.opt("nom") as? String)?.trim().orEmpty()
        return Point(Position(e, n, z), systeme, nom)
    }

    private fun coordonneesValides(v: Double) = v.isFinite() && abs(v) <= 1e9

    fun depuis(objets: List<JSONObject>): Releve3D {
        val groupes = linkedMapOf<Systeme, MutableList<Point>>()
        var ecartes = 0
        for (objet in objets) {
            // Les propriétés XYZ d'une ligne ou d'une surface ne décrivent que son premier sommet.
            if (objet.optString("geometrie") != "point") continue
            val point = point(objet)
            if (point == null) ecartes++ else groupes.getOrPut(point.systeme) { ArrayList() }.add(point)
        }
        val nuages = groupes.map { (systeme, points) -> nuage(systeme, points) }
            .sortedByDescending { it.total }
        return Releve3D(nuages, ecartes)
    }

    fun depuisXYZ(xyz: List<DoubleArray>, systeme: String): Releve3D {
        val repere = systeme.trim()
        if (repere.isEmpty()) return Releve3D(emptyList(), xyz.size)
        val axes = Systeme(repere, repere, importe = true)
        val points = xyz.mapNotNull { p ->
            if (p.size < 3 || !coordonneesValides(p[0]) || !coordonneesValides(p[1]) || !coordonneesValides(p[2]))
                null
            else Point(Position(p[0], p[1], p[2]), axes, "")
        }
        val nuages = if (points.isEmpty()) emptyList() else listOf(nuage(axes, points))
        return Releve3D(nuages, xyz.size - points.size)
    }

    private fun nuage(systeme: Systeme, points: List<Point>): Nuage {
        val eMin = points.minBy { it.position.est }
        val eMax = points.maxBy { it.position.est }
        val nMin = points.minBy { it.position.nord }
        val nMax = points.maxBy { it.position.nord }
        val zMin = points.minBy { it.position.altitude }
        val zMax = points.maxBy { it.position.altitude }
        val e = eMin.position.est
        val n = nMin.position.nord
        val z = zMin.position.altitude
        val de = eMax.position.est - e
        val dn = nMax.position.nord - n
        val dz = zMax.position.altitude - z
        val etendue = Etendue(
            Position(e + de / 2, n + dn / 2, z + dz / 2),
            (hypot(hypot(de, dn), dz) / 2).coerceAtLeast(0.5),
            z, zMax.position.altitude,
        )
        val visibles = if (points.size <= LIMITE_AFFICHAGE) points else {
            // Échantillon uniforme, avec conservation des extrêmes de chaque axe.
            val extremes = listOf(eMin, eMax, nMin, nMax, zMin, zMax)
            val pas = points.size.toDouble() / (LIMITE_AFFICHAGE - extremes.size)
            val indices = extremes.map { points.indexOf(it) }.toMutableSet()
            for (i in 0 until LIMITE_AFFICHAGE - extremes.size) indices.add((i * pas).toInt())
            indices.sorted().map { points[it] }
        }
        return Nuage(systeme, visibles, points.size, etendue)
    }

    fun comparer(a: Point, b: Point): Comparaison? {
        if (a.systeme != b.systeme) return null
        val distance = hypot(b.position.est - a.position.est, b.position.nord - a.position.nord)
        val denivele = b.position.altitude - a.position.altitude
        return Comparaison(distance, denivele, if (distance > 0) 100 * denivele / distance else null)
    }

    data class Plan(val x: Double, val y: Double)

    /** Projection orthographique centrée, avec une seule échelle pour Est, Nord et altitude. */
    class Camera(azimutDeg: Double, elevationDeg: Double, private val centre: Position) {
        private val ca = cos(azimutDeg * PI / 180)
        private val sa = sin(azimutDeg * PI / 180)
        private val ce = cos(elevationDeg * PI / 180)
        private val se = sin(elevationDeg * PI / 180)

        fun projeter(point: Position): Plan {
            val est = point.est - centre.est
            val nord = point.nord - centre.nord
            val z = point.altitude - centre.altitude
            val horizontal = est * ca - nord * sa
            val profondeur = est * sa + nord * ca
            return Plan(horizontal, -profondeur * se - z * ce)
        }
    }

    fun longueurEchelle(metres: Double): Double {
        val ordre = 10.0.pow(floor(log10(metres)))
        return ordre * when {
            metres >= 5 * ordre -> 5
            metres >= 2 * ordre -> 2
            else -> 1
        }
    }
}
