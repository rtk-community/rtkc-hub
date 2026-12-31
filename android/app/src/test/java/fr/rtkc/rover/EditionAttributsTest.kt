// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class EditionAttributsTest {
    private val couche = JSONObject(
        """{"nom":"parcelles","champs":[
            {"nom":"nom","type":"texte","obligatoire":true},
            {"nom":"note","type":"nombre"},
            {"nom":"quantite","type":"entier"},
            {"nom":"etat","type":"liste","valeurs":["bon","à revoir"]},
            {"nom":"verifie","type":"case"},
            {"nom":"date","type":"date"},
            {"nom":"photo","type":"photo"}
        ]}""",
    )
    private val propr = JSONObject(
        """{"nom":"Limite","note":3.2,"quantite":7,"etat":"bon","verifie":true,"date":"2024-02-29",
            "photo":"photos/limite.jpg","qualite":"fixed","epoques":5}""",
    )

    @Test fun seulesLesValeursSaisiesEtModifieesSontPreparees() {
        val saisies = mapOf("nom" to "L’autre limite", "note" to "3.2", "quantite" to null, "etat" to "bon", "verifie" to "non")
        assertEquals(
            listOf(
                EditionAttributs.Changement("nom", "Limite", "L’autre limite"),
                EditionAttributs.Changement("quantite", 7, null),
                EditionAttributs.Changement("verifie", true, false),
            ),
            EditionAttributs.changements(couche, propr, saisies),
        )
        assertEquals("photos/limite.jpg", propr.getString("photo"))
        assertEquals("fixed", propr.getString("qualite"))
    }

    @Test fun typesDesValeurs() {
        val saisies = mapOf("note" to " -2,5 ", "quantite" to "9000000000", "etat" to "à revoir", "date" to "2000-02-29")
        assertEquals(
            listOf(-2.5, 9_000_000_000L, "à revoir", "2000-02-29"),
            EditionAttributs.changements(couche, propr, saisies).map { it.apres },
        )
        val vide = JSONObject("""{"note":null}""")
        assertEquals(listOf(EditionAttributs.Changement("note", null, 0.0)),
            EditionAttributs.changements(couche, vide, mapOf("note" to "0")))
        assertTrue(EditionAttributs.changements(couche, vide, mapOf("note" to null)).isEmpty())
    }

    @Test fun contraintesDeSaisieEtChampsProteges() {
        for ((cle, saisie) in listOf(
            "nom" to "  ", "note" to "Infinity", "quantite" to "2.5", "etat" to "indéfini",
            "verifie" to "peut-être", "date" to "1900-02-29", "date" to "2024-04-31",
            "photo" to "supprimer", "qualite" to "float",
        )) {
            assertThrows(IllegalArgumentException::class.java) {
                EditionAttributs.changements(couche, propr, mapOf(cle to saisie))
            }
        }
        val champsInvalides = JSONObject("""{"champs":[{"nom":"geom","type":"texte"},{"nom":"a-b","type":"texte"}]}""")
        for (cle in listOf("geom", "a-b")) {
            assertThrows(IllegalArgumentException::class.java) {
                EditionAttributs.changements(champsInvalides, propr, mapOf(cle to "invalide"))
            }
        }
    }

    @Test fun unEtatHistoriqueInchangeEstPreserve() {
        val historique = JSONObject("""{"etat":"inconnu","verifie":null}""")
        assertTrue(EditionAttributs.changements(couche, historique, mapOf("etat" to "inconnu", "verifie" to null)).isEmpty())
    }
    @Test fun requeteParametreeAvecValeursAttendues() {
        val valeurs = EditionAttributs.changements(couche, propr, mapOf("nom" to "L’autre limite", "quantite" to null))
        val requete = requireNotNull(EditionAttributs.requete("parcelles", 45L, valeurs))
        assertEquals(
            """UPDATE "parcelles" SET "nom" = ?, "quantite" = ? WHERE fid = ? AND "nom" IS ? AND "quantite" IS ?""",
            requete.sql,
        )
        assertEquals(listOf("L’autre limite", null, 45L, "Limite", 7), requete.parametres)
        assertThrows(IllegalArgumentException::class.java) {
            EditionAttributs.requete("gpkg_contents", 45L, valeurs)
        }
    }
}
