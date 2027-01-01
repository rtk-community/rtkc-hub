// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.junit.Assert.*
import org.junit.Test
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.sin

class DecoupeParcelleTest {
    private fun p(e: Number, n: Number) = PointPlan(700_000 + e.toDouble(), 6_600_000 + n.toDouble())
    private val carre = listOf(p(0, 0), p(100, 0), p(100, 100), p(0, 100))

    @Test fun contourFermeEtGrandeOrigineLambert93() {
        val ferme = carre + carre.first()
        assertEquals(carre, DecoupeParcelle.normaliser(ferme))
        assertEquals(10_000.0, DecoupeParcelle.aire(ferme), 1e-8)
        assertEquals(400.0, DecoupeParcelle.perimetre(ferme), 1e-8)
        assertEquals(10_000.0, DecoupeParcelle.aire(carre.reversed()), 1e-8)
    }

    @Test fun directionDeCoupeEtSensDuContourIndependants() {
        val depart = p(30, 0)
        val fin = p(30, 100)
        val (a, b) = DecoupeParcelle.decouper(carre, depart, fin)
        assertEquals(3_000.0, DecoupeParcelle.aire(a), 1e-8)
        assertEquals(7_000.0, DecoupeParcelle.aire(b), 1e-8)
        assertTrue(a.all { it.e <= depart.e })
        assertTrue(b.all { it.e >= depart.e })
        val (c, d) = DecoupeParcelle.decouper(carre.reversed(), fin, depart)
        assertEquals(a.toSet(), d.toSet())
        assertEquals(b.toSet(), c.toSet())
    }

    @Test fun axeObliqueSurDeuxSommets() {
        val (a, b) = DecoupeParcelle.decouper(carre, carre[0], carre[2])
        assertEquals(3, a.size)
        assertEquals(3, b.size)
        assertEquals(5_000.0, DecoupeParcelle.aire(a), 1e-8)
        assertEquals(5_000.0, DecoupeParcelle.aire(b), 1e-8)
    }

    @Test fun translateLaDroitePourAtteindreLaSurfaceDemandee() {
        val (a, b) = DecoupeParcelle.decouper(carre, p(-10, 0), p(-10, 100), 0.23)
        assertEquals(2_300.0, DecoupeParcelle.aire(a), 1e-6)
        assertEquals(7_700.0, DecoupeParcelle.aire(b), 1e-6)
        assertEquals(p(23, 0).e, a.maxOf { it.e }, 1e-7)
    }

    @Test fun concaveConnecteOuDisjoint() {
        val u = listOf(p(0, 0), p(8, 0), p(8, 8), p(6, 8), p(6, 2), p(2, 2), p(2, 8), p(0, 8))
        val (a, b) = DecoupeParcelle.decouper(u, p(0, 1), p(8, 1))
        assertEquals(32.0, DecoupeParcelle.aire(a), 1e-8)
        assertEquals(8.0, DecoupeParcelle.aire(b), 1e-8)
        val (superieure, inferieure) = DecoupeParcelle.decouper(u, p(0, 2), p(8, 2), 0.0032)
        assertEquals(32.0, DecoupeParcelle.aire(superieure), 1e-6)
        assertEquals(8.0, DecoupeParcelle.aire(inferieure), 1e-6)
        for (cible in listOf(null, 0.0016)) {
            val e = assertThrows(IllegalArgumentException::class.java) {
                DecoupeParcelle.decouper(u, p(0, 4), p(8, 4), cible)
            }
            assertTrue(e.message!!.contains("seul contour simple"))
        }
    }

    @Test fun coupeQuiSuitUneAretePuisTraverseLaParcelle() {
        val l = listOf(p(0, 0), p(8, 0), p(8, 2), p(2, 2), p(2, 8), p(0, 8))
        val (a, b) = DecoupeParcelle.decouper(l, p(0, 2), p(8, 2))
        assertEquals(12.0, DecoupeParcelle.aire(a), 1e-8)
        assertEquals(16.0, DecoupeParcelle.aire(b), 1e-8)
    }

    @Test fun refuseCroisementsRetoursEtRepetitions() {
        val invalides = listOf(
            emptyList(), listOf(p(0, 0), p(1, 0), p(2, 0)),
            listOf(p(0, 0), p(100, 100), p(100, 0), p(0, 100)),
            listOf(p(0, 0), p(100, 0), p(10, 0), p(100, 100), p(0, 100)),
            listOf(p(0, 0), p(100, 0), p(100, 100), p(60, 0), p(0, 100)),
            carre + listOf(carre[0], p(20, 20), p(20, 30), p(30, 30), p(30, 20), p(20, 20), carre[0]),
            carre.take(2) + listOf(carre[1]) + carre.drop(2),
            carre + PointPlan(Double.POSITIVE_INFINITY, 0.0),
        )
        for (contour in invalides) {
            assertThrows("Contour $contour", IllegalArgumentException::class.java) {
                DecoupeParcelle.normaliser(contour)
            }
        }
    }

    @Test fun refuseLigneEtSurfaceInvalides() {
        for ((depart, fin) in listOf(p(0, 0) to p(0, 0), p(0, 0) to p(100, 0), p(200, 0) to p(200, 100))) {
            assertThrows(IllegalArgumentException::class.java) { DecoupeParcelle.decouper(carre, depart, fin) }
        }
        for (ha in listOf(0.0, -0.5, 1.0, 2.0, Double.NaN, Double.POSITIVE_INFINITY)) {
            assertThrows(IllegalArgumentException::class.java) {
                DecoupeParcelle.decouper(carre, p(50, 0), p(50, 100), ha)
            }
        }
    }

    @Test fun conserveLesSurfacesSurDesCoupesObliques() {
        val contour = (0 until 16).map { i ->
            val theta = i * 2 * PI / 16
            p(cos(theta) * 430, sin(theta) * 260)
        }
        val totale = DecoupeParcelle.aire(contour)
        for (i in 0 until 16) {
            val angle = (i + 0.31) * 2 * PI / 16
            val part = totale * (i + 1.0) / 17
            val (a, b) = DecoupeParcelle.decouper(contour, p(0, 0), p(cos(angle) * 100, sin(angle) * 100), part / 10_000)
            assertEquals(part, DecoupeParcelle.aire(a), 1e-5)
            assertEquals(totale, DecoupeParcelle.aire(a) + DecoupeParcelle.aire(b), 1e-5)
            assertNotEquals(a.last(), a.first())
            assertNotEquals(b.last(), b.first())
        }
    }
}
