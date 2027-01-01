// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import fr.rtkc.rover.ProjectionRelief.Camera
import fr.rtkc.rover.ProjectionRelief.Point
import fr.rtkc.rover.ProjectionRelief.Position
import fr.rtkc.rover.ProjectionRelief.Systeme
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test

class ProjectionReliefTest {
    private val origine = Position(700000.0, 6600000.0, 250.0)
    private val systeme = Systeme("RGF93 v2b", "NGF-IGN69 (RAF20)")

    private fun objet(z: Double, s: Systeme = systeme) = JSONObject()
        .put("geometrie", "point")
        .put("proprietes", JSONObject().put("e_l93", origine.est).put("n_l93", origine.nord)
            .put("altitude_m", z).put("systeme_altitude", s.altitude).put("repere", s.repere)
            .put("qualite", "fixed").put("epoques", 5))

    @Test fun afficheUniquementLesPointsMesuresCompletsDansLeurRepere() {
        val ignore = objet(123.0).also { it.getJSONObject("proprietes").remove("altitude_m") }
        val importe = objet(125.0).also { it.getJSONObject("proprietes").put("qualite", "importe") }
        val sansRepere = objet(123.0).also { it.getJSONObject("proprietes").remove("repere") }
        val estime = objet(123.0).also { it.getJSONObject("proprietes").put("qualite", "dead_reckoning") }
        val autreAltitude = systeme.copy(altitude = "NGF-IGN78 (RAC23)")
        val autreRepere = systeme.copy(repere = "Repère d'essai")
        val ligne = objet(900.0).put("geometrie", "ligne")
        val jeu = ProjectionRelief.depuis(listOf(objet(0.0), objet(15.0), objet(-4.0, autreAltitude),
            objet(85.0, autreRepere), ignore, importe, ligne, sansRepere, estime))
        assertEquals(4, jeu.pointsEcartes)
        assertEquals(3, jeu.nuages.size)
        assertEquals(2, jeu.nuages.first().total)
        assertEquals(0.0, jeu.nuages.first().etendue.basse, 0.0)
    }

    @Test fun projetteLesTroisAxesAutourDeLOrigineLocale() {
        val face = Camera(0.0, 0.0, origine)
        assertEquals(3.0, face.projeter(origine.copy(est = origine.est + 3)).x, 1e-10)
        assertEquals(-8.0, face.projeter(origine.copy(altitude = origine.altitude + 8)).y, 1e-10)
        val dessus = Camera(0.0, 90.0, origine)
        assertEquals(-4.0, dessus.projeter(origine.copy(nord = origine.nord + 4)).y, 1e-10)
        assertEquals(0.0, dessus.projeter(origine.copy(altitude = origine.altitude + 8)).y, 1e-10)
        val tourne = Camera(90.0, 90.0, origine)
        val est = tourne.projeter(origine.copy(est = origine.est + 3))
        assertEquals(0.0, est.x, 1e-10)
        assertEquals(-3.0, est.y, 1e-10)
    }

    @Test fun comparaisonsSigneesDansUnMemeSysteme() {
        val a = Point(origine, systeme, "A")
        val b = Point(Position(origine.est + 30, origine.nord + 40, origine.altitude + 10), systeme, "B")
        val difference = requireNotNull(ProjectionRelief.comparer(a, b))
        assertEquals(50.0, difference.distance, 1e-10)
        assertEquals(10.0, difference.denivele, 1e-10)
        assertEquals(20.0, difference.pente!!, 1e-10)
        assertEquals(-10.0, ProjectionRelief.comparer(b, a)!!.denivele, 1e-10)
        assertNull(ProjectionRelief.comparer(a, a.copy(position = a.position.copy(altitude = 245.0)))!!.pente)
        assertNull(ProjectionRelief.comparer(a, b.copy(systeme = systeme.copy(altitude = "NGF-IGN78"))))
    }

    @Test fun conserveLesXYZImportesDansLeurPropreNuage() {
        val xyz = listOf(doubleArrayOf(123.0, -30.0, -2.0), doubleArrayOf(250.0, 100.0, 125.0),
            doubleArrayOf(1.0, 2.0), doubleArrayOf(1.0, 2.0, Double.NaN))
        val r = ProjectionRelief.depuisXYZ(xyz, "Repère local métrique")
        val n = r.nuages.single()
        assertEquals(2, n.points.size)
        assertEquals(2, r.pointsEcartes)
        assertEquals(Position(123.0, -30.0, -2.0), n.points.first().position)
        assertEquals("Repère local métrique", n.systeme.repere)
        assertTrue(ProjectionRelief.depuisXYZ(xyz, "").nuages.isEmpty())
        val mesure = ProjectionRelief.depuis(listOf(objet(45.0))).nuages.single()
        assertNull(ProjectionRelief.comparer(n.points.first(), mesure.points.first()))
    }

    @Test fun grosNuageBorneConserveLesAltitudesExtremes() {
        val limite = ProjectionRelief.LIMITE_AFFICHAGE
        val points = List(limite + 60) { objet(45.0 + it) }
        val nuage = ProjectionRelief.depuis(points).nuages.single()
        assertTrue(nuage.points.size <= limite)
        assertEquals(points.size, nuage.total)
        assertEquals(nuage.etendue.basse, nuage.points.minOf { it.position.altitude }, 0.0)
        assertEquals(nuage.etendue.haute, nuage.points.maxOf { it.position.altitude }, 0.0)
        assertEquals(20.0, ProjectionRelief.longueurEchelle(34.0), 0.0)
        assertEquals(0.2, ProjectionRelief.longueurEchelle(0.23), 1e-10)
    }
}
