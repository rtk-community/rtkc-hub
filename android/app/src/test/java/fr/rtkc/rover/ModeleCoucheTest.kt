// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ModeleCoucheTest {
    @Test
    fun modelesAvecLaBonneGeometrie() {
        val attendus = mapOf(
            "ligne" to setOf("Haie", "Ru", "Ruisseau", "Fossé", "Limite cadastrale indicative"),
            "point" to setOf("Point d’eau", "Borne"),
            "surface" to setOf("Parcelle", "Surface cadastrale indicative", "Mare", "Bassin"),
        )
        val modeles = ModeleCouche.entries
        val titres = modeles.groupBy { it.geometrie }.mapValues { (_, v) -> v.map { it.titre }.toSet() }
        assertEquals(attendus, titres)
        val noms = modeles.map { Releve.slug(it.titre) }
        assertEquals(modeles.size, noms.toSet().size)
        assertTrue(noms.all { it.matches(Regex("[a-z][a-z0-9_]{0,39}")) })
        assertTrue(modeles.all { it.champs == listOf("Nom", "Note") })
    }
}
