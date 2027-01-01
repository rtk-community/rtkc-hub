// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.junit.Assert.*
import org.junit.Test

class ParcelleTerrainTest {
    private val carre = listOf(
        PointPlan(700_000.0, 6_600_000.0),
        PointPlan(700_100.0, 6_600_000.0),
        PointPlan(700_100.0, 6_600_100.0),
        PointPlan(700_000.0, 6_600_100.0),
    )

    @Test fun mesureEnMetresEtEnHectares() {
        val p = ParcelleTerrain("exemple", "Carré", "culture", carre + carre.first())
        assertEquals(10_000.0, p.aireM2, 1e-8)
        assertEquals(1.0, p.aireHa, 1e-8)
        assertEquals(400.0, p.perimetreM, 1e-8)
        assertEquals(4, p.normalisee().points.size)
        assertEquals(p.id, p.normalisee().id)
        assertEquals("", p.culture)
    }

    @Test fun refuseUnIdentifiantVideOuUnContourInvalide() {
        val p = ParcelleTerrain("", "", "", carre)
        assertThrows(IllegalArgumentException::class.java) { p.normalisee() }
        assertThrows(IllegalArgumentException::class.java) {
            p.copy(id = "exemple", points = carre.take(2)).normalisee()
        }
        assertThrows(IllegalArgumentException::class.java) {
            p.copy(id = "exemple", points = carre.dropLast(1) + PointPlan(Double.NaN, 0.0)).normalisee()
        }
    }
}
