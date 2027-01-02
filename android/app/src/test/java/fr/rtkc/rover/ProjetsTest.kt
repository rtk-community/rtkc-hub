// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import java.io.File
import java.nio.file.Files

class ProjetsTest {
    @Test fun modeleIndependant() {
        val couche = JSONObject("""{"nom":"bords","geometrie":"ligne","titre":"Bords","objets":7,
            "champs":[{"nom":"etat","type":"liste","valeurs":["a","b"],"obligatoire":true}]}""")
        val modele = Projets.modele(couche)
        assertFalse(modele.has("objets"))
        assertEquals("ligne", modele.getString("geometrie"))
        assertEquals("Bords", modele.getString("titre"))
        val champ = modele.getJSONArray("champs").getJSONObject(0)
        assertTrue(champ.getBoolean("obligatoire"))
        champ.getJSONArray("valeurs").put("c")
        assertEquals(2, couche.getJSONArray("champs").getJSONObject(0).getJSONArray("valeurs").length())
    }

    @Test fun neRemplacePasLeProjetExistant() {
        val dir = Files.createTempDirectory("projets").toFile()
        try {
            val actuel = File(dir, "releve.gpkg").apply { writeText("initial") }
            val autre = Projets.fichier(dir, "essai")
            autre.parentFile!!.mkdir()
            autre.writeText("existant")
            assertEquals(dir, Projets.racine(autre))
            assertNotEquals(actuel.parent, autre.parent)
            File(dir, "releve.gpkg-wal").createNewFile()
            File(dir, "dossier.gpkg").mkdir()
            assertEquals(listOf("essai", "releve"), Projets.disponibles(dir))
            for (nom in listOf("Relevé", "Essai", "  ")) {
                assertThrows(IllegalArgumentException::class.java) { Projets.creer(actuel, nom, emptyList()) }
            }
            assertEquals("initial", actuel.readText())
            assertEquals("existant", autre.readText())
        } finally { dir.deleteRecursively() }
    }
}
