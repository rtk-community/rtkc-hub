// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import java.util.UUID
import org.junit.Assert.*
import org.junit.Test

class RegistreParcellesTest {
    private val p = ParcelleTerrain(
        "essai", "Pré", "culture",
        listOf(PointPlan(700_000.0, 6_600_000.0), PointPlan(700_100.0, 6_600_000.0),
            PointPlan(700_100.0, 6_600_100.0), PointPlan(700_000.0, 6_600_100.0)),
        origine = "source initiale", ilot = "I-7", culture = "prairie",
    )
    private val axe = listOf(PointPlan(700_030.0, 6_599_999.0), PointPlan(700_030.0, 6_600_101.0))

    @Test fun separeParLAxeEtConserveLesAttributs() {
        val (a, b) = RegistreParcelles.diviser(p, axe, "", "  ")
        assertEquals(0.3, a.aireHa, 1e-8)
        assertEquals(0.7, b.aireHa, 1e-8)
        assertEquals("Pré A", a.nom)
        assertEquals("Pré B", b.nom)
        assertNotEquals(a.id, b.id)
        for (enfant in listOf(a, b)) {
            assertEquals(enfant.id, UUID.fromString(enfant.id).toString())
            assertEquals(p.id, enfant.origine)
            assertEquals(p.nature, enfant.nature)
            assertEquals(p.ilot, enfant.ilot)
            assertEquals(p.culture, enfant.culture)
        }
    }

    @Test fun saisitLaSurfaceDeLAUneOuLAutrePartie() {
        val (a, b) = RegistreParcelles.diviser(p, axe, " 0,65 ", "")
        assertEquals(0.65, a.aireHa, 1e-8)
        assertEquals(0.35, b.aireHa, 1e-8)
        val (c, d) = RegistreParcelles.diviser(p, axe, "", "0.61")
        assertEquals(0.39, c.aireHa, 1e-8)
        assertEquals(0.61, d.aireHa, 1e-8)
    }

    @Test fun controleLaSommeALaLimiteDuCentiemeDeMetreCarre() {
        val (a, b) = RegistreParcelles.diviser(p, axe, "0,6", "0,400001")
        assertEquals(6_000.0, a.aireM2, 1e-6)
        assertEquals(4_000.0, b.aireM2, 1e-6)
        assertThrows(IllegalArgumentException::class.java) {
            RegistreParcelles.diviser(p, axe, "0,6", "0,400002")
        }
        assertThrows(IllegalArgumentException::class.java) {
            RegistreParcelles.diviser(p, axe, "0,6", "0,399998")
        }
    }

    @Test fun rejetteLesMesuresEtAxesInvalides() {
        for (valeur in listOf("NaN", "Infinity", "1e308", "0", "-1", "abc", "1", "0x1.0p-2")) {
            assertThrows(IllegalArgumentException::class.java) { RegistreParcelles.diviser(p, axe, valeur, "") }
            assertThrows(IllegalArgumentException::class.java) { RegistreParcelles.diviser(p, axe, "", valeur) }
        }
        assertThrows(IllegalArgumentException::class.java) { RegistreParcelles.diviser(p, listOf(axe.first()), "", "") }
        assertThrows(IllegalArgumentException::class.java) { RegistreParcelles.diviser(p, axe + axe.first(), "", "") }
    }

    @Test fun annuleSeulementUneFratriePresenteSansDescendance() {
        val enfants = RegistreParcelles.diviser(p, axe, "", "")
        val (a, b) = enfants
        val autre = p.copy(id = "autre", nom = "Autre")
        val toutes = listOf(p, autre) + enfants
        assertEquals(listOf(autre, a, b), RegistreParcelles.actives(toutes))
        assertEquals(listOf(p, autre), RegistreParcelles.annuler(toutes, a))
        assertEquals(listOf(p, autre), RegistreParcelles.annuler(toutes, b))
        val petits = RegistreParcelles.diviser(a, axe, "0.1", "")
        val avecPetits = toutes + petits
        assertEquals(listOf(autre, b) + petits, RegistreParcelles.actives(avecPetits))
        assertThrows(IllegalArgumentException::class.java) { RegistreParcelles.annuler(avecPetits, b) }
        assertThrows(IllegalArgumentException::class.java) { RegistreParcelles.annuler(toutes, p) }
        assertThrows(IllegalArgumentException::class.java) { RegistreParcelles.annuler(listOf(a, b), b) }
        assertThrows(IllegalArgumentException::class.java) { RegistreParcelles.annuler(listOf(p, a), a) }
        assertEquals(toutes, RegistreParcelles.annuler(avecPetits, petits.first()))
    }
}
