// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min

/** Coordonnées planaires Lambert-93, en mètres. */
data class PointPlan(val e: Double, val n: Double)

/** Découpe d’un contour simple, fermé implicitement. */
object DecoupeParcelle {
    private const val TOLERANCE_M = 1e-7

    fun aire(contour: List<PointPlan>): Double = aireBrute(normaliser(contour))

    fun perimetre(contour: List<PointPlan>): Double = longueur(normaliser(contour))

    fun normaliser(contour: List<PointPlan>): List<PointPlan> {
        require(contour.all { it.e.isFinite() && it.n.isFinite() }) { "Coordonnées Lambert-93 invalides." }
        val points = if (contour.size > 1 && distance(contour.first(), contour.last()) <= TOLERANCE_M) {
            contour.dropLast(1)
        } else {
            contour.toList()
        }
        require(points.size >= 3) { "Le contour doit contenir au moins trois sommets distincts." }
        for (i in points.indices) {
            val a = points[i]
            val b = points[(i + 1) % points.size]
            val taille = distance(a, b)
            require(taille.isFinite() && taille > TOLERANCE_M) { "Deux sommets voisins se confondent." }
        }
        for (i in points.indices) {
            val a = points[i]
            val b = points[(i + 1) % points.size]
            val c = points[(i + 2) % points.size]
            require(orientation(a, b, c) != 0 || !surSegment(a, b, c) && !surSegment(b, c, a)) {
                "Le contour revient sur lui-même."
            }
            for (j in i + 2 until points.size) {
                if (i == 0 && j == points.lastIndex) continue
                val d = points[j]
                val e = points[(j + 1) % points.size]
                require(!seCoupent(a, b, d, e)) { "Le contour se croise ou se touche." }
            }
        }
        val surface = aireBrute(points)
        require(surface.isFinite() && surface > 0) { "Le contour a une surface nulle ou invalide." }
        require(longueur(points).isFinite()) { "Le contour a un périmètre invalide." }
        return points
    }

    /**
     * La partie A se situe à gauche dans le sens départ → fin. Une surface cible déplace la droite
     * parallèlement. Les deux parties doivent chacune former un contour simple et non vide.
     */
    fun decouper(
        contour: List<PointPlan>,
        depart: PointPlan,
        fin: PointPlan,
        hectaresA: Double? = null,
    ): Pair<List<PointPlan>, List<PointPlan>> {
        val points = normaliser(contour)
        val taille = distance(depart, fin)
        require(taille.isFinite() && taille > TOLERANCE_M) { "Indiquez deux points distincts pour la coupe." }
        val directionE = (fin.e - depart.e) / taille
        val directionN = (fin.n - depart.n) / taille
        val origine = points.first()
        fun signe(p: PointPlan) = directionE * (p.n - origine.n) - directionN * (p.e - origine.e)
        val signes = points.map(::signe)
        val minimale = signes.min()
        val maximale = signes.max()
        require(minimale.isFinite() && maximale.isFinite()) { "Direction de coupe invalide." }

        val surface = aireBrute(points)
        // L'erreur possible vient du déplacement des intersections et de l'arrondi en mètres.
        val toleranceSurface = max(longueur(points) * TOLERANCE_M, surface * 1e-12)
        val cible = hectaresA?.times(10_000.0)
        val seuil = if (cible == null) {
            signe(depart)
        } else {
            require(cible.isFinite() && cible > 0 && cible < surface) {
                "La surface de la partie A doit être positive et inférieure à celle de la parcelle."
            }
            chercherSeuil(points, signes, minimale, maximale, cible)
        }
        require(seuil.isFinite() && seuil > minimale + TOLERANCE_M && seuil < maximale - TOLERANCE_M) {
            "La droite doit traverser l’intérieur de la parcelle."
        }
        val a = contourCoupe(points, signes, seuil, gardeGauche = true)
        val b = contourCoupe(points, signes, seuil, gardeGauche = false)
        require(abs(aireBrute(a) + aireBrute(b) - surface) <= toleranceSurface) {
            "La découpe ne conserve pas la surface du contour."
        }
        require(cible == null || abs(aireBrute(a) - cible) <= toleranceSurface) {
            "La surface demandée est trop proche d’une limite pour obtenir une découpe précise."
        }
        return a to b
    }

    private fun chercherSeuil(
        points: List<PointPlan>, signes: List<Double>, minimale: Double, maximale: Double, cible: Double,
    ): Double {
        var bas = minimale
        var haut = maximale
        // L’aire à gauche décroît quand le seuil monte, même si la coupe provisoire est disjointe.
        repeat(64) {
            val milieu = bas + (haut - bas) / 2
            if (milieu == bas || milieu == haut) return milieu
            val aire = aireBrute(couper(points, signes, milieu, gardeGauche = true))
            if (aire > cible) bas = milieu else haut = milieu
        }
        return bas + (haut - bas) / 2
    }

    private fun contourCoupe(
        points: List<PointPlan>, signes: List<Double>, seuil: Double, gardeGauche: Boolean,
    ): List<PointPlan> {
        val coupe = couper(points, signes, seuil, gardeGauche).toMutableList()
        // Une coupe qui suit une arête peut laisser un aller-retour sans surface le long de la droite.
        // On supprime ces retours locaux. Un raccord entre deux parties distinctes reste détecté.
        var i = 0
        var verifies = 0
        while (coupe.size > 2 && verifies < coupe.size) {
            val a = coupe[(i + coupe.size - 1) % coupe.size]
            val b = coupe[i]
            val c = coupe[(i + 1) % coupe.size]
            if (distance(a, b) <= TOLERANCE_M || orientation(a, b, c) == 0) {
                coupe.removeAt(i)
                i = (i + coupe.size - 1) % coupe.size
                verifies = 0
            } else {
                i = (i + 1) % coupe.size
                verifies++
            }
        }
        return try {
            normaliser(coupe)
        } catch (_: IllegalArgumentException) {
            throw IllegalArgumentException("La découpe doit former un seul contour simple de chaque côté de la droite.")
        }
    }

    private fun couper(
        points: List<PointPlan>, signes: List<Double>, seuil: Double, gardeGauche: Boolean,
    ): List<PointPlan> {
        val facteur = if (gardeGauche) 1 else -1
        fun distanceSignee(i: Int): Double {
            val d = facteur * (signes[i] - seuil)
            return if (abs(d) <= TOLERANCE_M) 0.0 else d
        }

        val sortie = ArrayList<PointPlan>()
        for (i in points.indices) {
            val j = (i + 1) % points.size
            val a = points[i]
            val b = points[j]
            val da = distanceSignee(i)
            val db = distanceSignee(j)
            if (da >= 0) sortie.add(a)
            if (da > 0 && db < 0 || da < 0 && db > 0) {
                val t = da / (da - db)
                sortie.add(PointPlan(a.e + t * (b.e - a.e), a.n + t * (b.n - a.n)))
            }
        }
        return sortie
    }

    private fun aireBrute(points: List<PointPlan>): Double {
        if (points.size < 3) return 0.0
        // Les produits se font près de l'origine locale pour éviter la perte de précision.
        val origine = points.first()
        var somme = 0.0
        var compensation = 0.0
        for (i in 1 until points.lastIndex) {
            val a = points[i]
            val b = points[i + 1]
            val produit = (a.e - origine.e) * (b.n - origine.n) - (b.e - origine.e) * (a.n - origine.n)
            val terme = produit - compensation
            val prochain = somme + terme
            compensation = (prochain - somme) - terme
            somme = prochain
        }
        return abs(somme) / 2
    }

    private fun longueur(points: List<PointPlan>): Double =
        points.indices.sumOf { distance(points[it], points[(it + 1) % points.size]) }

    private fun distance(a: PointPlan, b: PointPlan): Double = hypot(a.e - b.e, a.n - b.n)

    private fun orientation(a: PointPlan, b: PointPlan, p: PointPlan): Int {
        val longueur = distance(a, b)
        val d = (b.e - a.e) / longueur * (p.n - a.n) - (b.n - a.n) / longueur * (p.e - a.e)
        return when {
            d > TOLERANCE_M -> 1
            d < -TOLERANCE_M -> -1
            else -> 0
        }
    }

    private fun surSegment(a: PointPlan, b: PointPlan, p: PointPlan): Boolean =
        p.e >= min(a.e, b.e) - TOLERANCE_M && p.e <= max(a.e, b.e) + TOLERANCE_M &&
            p.n >= min(a.n, b.n) - TOLERANCE_M && p.n <= max(a.n, b.n) + TOLERANCE_M

    private fun seCoupent(a: PointPlan, b: PointPlan, c: PointPlan, d: PointPlan): Boolean {
        if (max(a.e, b.e) + TOLERANCE_M < min(c.e, d.e) || max(c.e, d.e) + TOLERANCE_M < min(a.e, b.e) ||
            max(a.n, b.n) + TOLERANCE_M < min(c.n, d.n) || max(c.n, d.n) + TOLERANCE_M < min(a.n, b.n)) return false
        val abc = orientation(a, b, c)
        val abd = orientation(a, b, d)
        val cda = orientation(c, d, a)
        val cdb = orientation(c, d, b)
        return abc * abd < 0 && cda * cdb < 0 ||
            abc == 0 && surSegment(a, b, c) || abd == 0 && surSegment(a, b, d) ||
            cda == 0 && surSegment(c, d, a) || cdb == 0 && surSegment(c, d, b)
    }
}
