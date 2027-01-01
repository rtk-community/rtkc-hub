// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import java.io.ByteArrayInputStream
import java.net.URI
import org.junit.Assert.*
import org.junit.Test

class ReseauxCarteTest {
    @Test fun limiteLEmpriseEtLesEntitesWfs() {
        assertNull(ReseauxCarte.tuiles(13, 1, 1, 4, 4))
        assertNull(ReseauxCarte.tuiles(16, 0, 0, 65_536, 65_536))
        assertNull(ReseauxCarte.tuiles(14, 8_100, 5_800, 8_110, 5_810))
        assertNull(ReseauxCarte.tuiles(15, -1, 10, 4, 12))
        val tuiles = requireNotNull(ReseauxCarte.tuiles(14, 8_320, 5_800, 8_322, 5_802))
        val eau = URI(tuiles.url(ReseauCarte.EAU))
        assertEquals("https", eau.scheme)
        assertEquals("data.geopf.fr", eau.host)
        val q = eau.query.split('&').associate { it.substringBefore('=') to it.substringAfter('=') }
        assertEquals("BDTOPO_V3:troncon_hydrographique", q["TYPENAMES"])
        assertEquals("600", q["COUNT"])
        assertEquals("EPSG:4326", q["SRSNAME"])
        val boite = q.getValue("BBOX").split(',')
        val sud = boite[0].toDouble()
        val ouest = boite[1].toDouble()
        val nord = boite[2].toDouble()
        val est = boite[3].toDouble()
        assertTrue(sud in 45.0..50.0 && ouest in 0.0..5.0)
        assertTrue(sud < nord && ouest < est)
        assertEquals("urn:ogc:def:crs:EPSG::4326", boite[4])
        assertTrue("TYPENAMES=BDTOPO_V3:ligne_electrique" in tuiles.url(ReseauCarte.ELECTRICITE))
    }

    @Test fun litLesLignesEtIgnoreLesCoordonneesInvalides() {
        val texte = """
            {"type":"FeatureCollection","numberMatched":4,"numberReturned":3,"features":[
              {"geometry":{"type":"LineString","coordinates":[[3.0,46.5,110],[3.1,46.6,112]]}},
              {"geometry":{"type":"MultiLineString","coordinates":[[[3,46],[4,47]],[[3,46],[3,802],[4,47]]]}},
              {"geometry":null}
            ]}
        """.trimIndent()
        val traits = ReseauxCarte.lire(texte.byteInputStream())
        assertEquals(2, traits.lignes.size)
        assertArrayEquals(doubleArrayOf(46.5, 3.0), traits.lignes.first().first(), 0.0)
        assertArrayEquals(doubleArrayOf(47.0, 4.0), traits.lignes.last().last(), 0.0)
        assertTrue(traits.tronque)
    }

    @Test fun refuseLesReponsesNonCartographiquesEtTropVolumineuses() {
        val vide = ReseauxCarte.lire("""{"type":"FeatureCollection","features":[]}""".byteInputStream())
        assertTrue(vide.lignes.isEmpty())
        assertFalse(vide.tronque)
        assertThrows(IllegalArgumentException::class.java) {
            ReseauxCarte.lire("""{"type":"Feature","features":[]}""".byteInputStream())
        }
        assertThrows(IllegalArgumentException::class.java) {
            ReseauxCarte.octets(ByteArrayInputStream(ByteArray(2 * 1024 * 1024 + 1)))
        }
    }

    @Test fun conserveLesFondsLocauxDistinctsDuCadastre() {
        val fonds = TileMap.Source.fonds
        assertTrue(listOf(TileMap.Source.PLAN, TileMap.Source.ORTHO, TileMap.Source.OSM).all { it in fonds })
        assertFalse(TileMap.Source.CADASTRE in fonds)
        assertTrue("PM_0_18" in TileMap.Source.ORTHO_1950.tile(12, 2080, 1450))
        assertTrue("ORTHOIMAGERY.ORTHOPHOTOS.1950-1965" in TileMap.Source.ORTHO_1950.tile(12, 2080, 1450))
        val ancienne = TileMap.Source.ORTHO_1965.tile(12, 2080, 1450)
        assertTrue("ORTHOIMAGERY.ORTHOPHOTOS.1965-1980" in ancienne)
        assertTrue("STYLE=BDORTHOHISTORIQUE" in ancienne)
        assertTrue("TILECOL=2080&TILEROW=1450" in ancienne)
    }
}
