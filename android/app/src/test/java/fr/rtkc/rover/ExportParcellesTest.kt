// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import java.io.ByteArrayInputStream
import javax.xml.parsers.DocumentBuilderFactory
import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import org.w3c.dom.Element

class ExportParcellesTest {
    private val points = listOf(
        PointPlan(700_000.0, 6_600_000.0), PointPlan(700_000.0, 6_600_100.0),
        PointPlan(700_100.0, 6_600_100.0), PointPlan(700_100.0, 6_600_000.0),
    )
    private val p = ParcelleTerrain("lot <1>", "Pré & talus <Est> \"A\" \n", "herbe",
        points, "Essai\rinterne", "I-7", "Mélange d'été 🌿")
    private fun inverse(xy: PointPlan) =
        (46.5 + (xy.n - 6_600_000) / 100_000.0) to (3.0 + (xy.e - 700_000) / 100_000.0)

    @Test fun relitLeFichierLocalEtRejetteUneVersionInconnue() {
        val texte = ExportParcelles.stocker(listOf(p.copy(points = points + points.first())))
        val relue = ExportParcelles.lire(texte).single()
        assertEquals(p, relue)
        assertEquals(emptyList<ParcelleTerrain>(), ExportParcelles.lire(ExportParcelles.stocker(emptyList())))
        val a = JSONObject(texte).put("version", 2)
        assertThrows(IllegalArgumentException::class.java) { ExportParcelles.lire(a.toString()) }
        assertThrows(IllegalArgumentException::class.java) { ExportParcelles.stocker(listOf(p, p)) }
    }

    @Test fun neTransformePasDesCoordonneesDeTypeTexte() {
        val texte = """{"version":1,"parcelles":[{"id":"essai","nom":"Pré","nature":"herbe","points":[["700000",6600000],[700100,6600000],[700000,6600100]]}]}"""
        assertThrows(IllegalArgumentException::class.java) { ExportParcelles.lire(texte) }
    }

    @Test fun geojsonRespecteLOrdreLongitudeLatitudeEtFermeLAnneau() {
        val f = JSONObject(ExportParcelles.geojson(listOf(p), ::inverse))
            .getJSONArray("features").getJSONObject(0)
        assertEquals(p.id, f.getString("id"))
        val proprietes = f.getJSONObject("properties")
        assertEquals(p.culture, proprietes.getString("culture"))
        assertEquals(10_000.0, proprietes.getDouble("surface_m2"), 1e-8)
        assertEquals(1.0, proprietes.getDouble("surface_ha"), 1e-8)
        val geo = f.getJSONObject("geometry")
        assertEquals("Polygon", geo.getString("type"))
        val anneau = geo.getJSONArray("coordinates").getJSONArray(0)
        val coords = List(anneau.length()) { i ->
            anneau.getJSONArray(i).let { it.getDouble(0) to it.getDouble(1) }
        }
        assertEquals(5, coords.size)
        assertEquals(coords.first(), coords.last())
        assertEquals(points.map { inverse(it).let { (lat, lon) -> lon to lat } }.toSet(), coords.toSet())
        val doubleAire = coords.zipWithNext().sumOf { (a, b) -> a.first * b.second - a.second * b.first }
        assertTrue(doubleAire > 0.0)
    }

    @Test fun kmlRelitLesAttributsEtFermeLAnneau() {
        val doc = xml(ExportParcelles.kml(listOf(p), ::inverse))
        val ns = "http://www.opengis.net/kml/2.2"
        assertEquals(ns, doc.namespaceURI)
        assertEquals(p.nom, enfant(doc, ns, "name").textContent)
        val donnees = doc.getElementsByTagNameNS(ns, "Data")
        val valeurs = (0 until donnees.length).associate { i ->
            val data = donnees.item(i) as Element
            data.getAttribute("name") to enfant(data, ns, "value").textContent
        }
        assertEquals(p.origine, valeurs["origine"])
        assertEquals(p.ilot, valeurs["ilot"])
        assertEquals(p.culture, valeurs["culture"])
        val coords = enfant(doc, ns, "coordinates").textContent.split(' ')
        assertEquals(5, coords.size)
        assertEquals(coords.first(), coords.last())
        assertTrue("3.0,46.5" in coords)
    }

    @Test fun gmlRelitLesMetadonneesLesIdsEtLaProjection() {
        val doc = xml(ExportParcelles.gml(listOf(p, p.copy(id = "2"))))
        val ns = "http://www.opengis.net/gml/3.2"
        val parcelles = doc.namespaceURI
        assertEquals(p.id, enfant(doc, parcelles, "id").textContent)
        assertEquals(p.nom, enfant(doc, parcelles, "nom").textContent)
        assertEquals(p.nature, enfant(doc, parcelles, "nature").textContent)
        assertEquals(p.origine, enfant(doc, parcelles, "origine").textContent)
        assertEquals(p.culture, enfant(doc, parcelles, "culture").textContent)
        assertEquals(p.ilot, enfant(doc, parcelles, "ilot").textContent)
        assertEquals(10_000.0, enfant(doc, parcelles, "surface_m2").textContent.toDouble(), 1e-8)
        assertEquals(1.0, enfant(doc, parcelles, "surface_ha").textContent.toDouble(), 1e-8)
        assertEquals(400.0, enfant(doc, parcelles, "perimetre_m").textContent.toDouble(), 1e-8)
        val polygones = doc.getElementsByTagNameNS(ns, "Polygon")
        assertEquals(2, polygones.length)
        val pg = polygones.item(0) as Element
        assertEquals("urn:ogc:def:crs:EPSG::2154", pg.getAttribute("srsName"))
        assertNotEquals(pg.getAttributeNS(ns, "id"), (polygones.item(1) as Element).getAttributeNS(ns, "id"))
        val coords = enfant(pg, ns, "posList").textContent.split(' ').map(String::toDouble).chunked(2)
        assertEquals(5, coords.size)
        assertEquals(coords.first(), coords.last())
        assertEquals(points.map { listOf(it.e, it.n) }.toSet(), coords.toSet())
    }

    @Test fun refuseCoordonneesGeographiquesInvalidesEtControleXml() {
        assertThrows(IllegalArgumentException::class.java) { ExportParcelles.geojson(listOf(p)) { 120.0 to 3.0 } }
        assertThrows(IllegalArgumentException::class.java) { ExportParcelles.kml(listOf(p)) { 46.5 to Double.NaN } }
        assertThrows(IllegalArgumentException::class.java) { ExportParcelles.gml(listOf(p.copy(nom = "x\u0000"))) }
    }

    private fun xml(texte: String): Element = DocumentBuilderFactory.newInstance().apply {
        isNamespaceAware = true
    }.newDocumentBuilder().parse(ByteArrayInputStream(texte.toByteArray(Charsets.UTF_8))).documentElement

    private fun enfant(racine: Element, ns: String, nom: String) =
        racine.getElementsByTagNameNS(ns, nom).item(0) as Element
}
