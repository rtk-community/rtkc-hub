package fr.rtkc.rover

import org.json.JSONArray
import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.Calendar

/**
 * Texte d'implantation, règles de mesure et exports, sans Android et sans récepteur.
 * Les mètres du triangle 3-4-5 et le déblai de 0,75 m sont les mêmes cas que
 * `espace-rover/releve/src/implantation.rs`.
 */
class ReleveTest {
    @Test
    fun implantationTriangleEtDeblai() {
        val t = Releve.texteImplantation("borne", 5.0, 36.86989764584402, 3.0, 4.0, -0.75, "fixed")
        assertEquals(
            "Vers borne : 5,000 m, gisement 36,9°\n" +
                "4,000 m au nord, 3,000 m à l'est\n" +
                "déblai 75,0 cm",
            t,
        )
    }

    @Test
    fun implantationOuestSudRemblaiEtAvertissement() {
        val t = Releve.texteImplantation("piquet", 2.5, 233.13010235415598, -2.0, -1.5, 0.1, "float")
        assertTrue(t.startsWith("Vers piquet : 2,500 m, gisement 233,1°"))
        assertTrue(t.contains("1,500 m au sud, 2,000 m à l'ouest"))
        assertTrue(t.contains("remblai 10,0 cm"))
        assertTrue(t.endsWith("⚠ pas en RTK fixe"))
    }

    @Test
    fun implantationSansHauteurResteMuette() {
        val t = Releve.texteImplantation("angle", 10.0, 0.0, 0.0, 10.0, null, "fixed")
        assertEquals("Vers angle : 10,00 m, gisement 0,0°\n10,000 m au nord, 0,000 m à l'est", t)
        assertFalse(t.contains("déblai"))
        assertFalse(t.contains("remblai"))
        assertFalse(t.contains("RTK"))
    }

    @Test
    fun hauteurDInstrumentNegativeNeRelevePasLeSol() {
        assertEquals(448.4, Releve.hauteurAuSol(450.2, 1.8), 1e-12)
        assertEquals(450.2, Releve.hauteurAuSol(450.2, -1.0), 0.0)
        assertEquals(0.0, Releve.saisiePositive("-0,2")!!, 0.0)
        assertEquals(1.75, Releve.saisiePositive("1,75")!!, 0.0)
        assertNull(Releve.saisiePositive(""))
        assertNull(Releve.saisiePositive("abc"))
    }

    @Test
    fun epoquesBornees() {
        assertEquals(12, Releve.epoquesSaisies("12"))
        assertEquals(1, Releve.epoquesSaisies("0"))
        assertEquals(1, Releve.epoquesSaisies("-3"))
        assertEquals(3600, Releve.epoquesSaisies("99999"))
        assertNull(Releve.epoquesSaisies("1,5"))
    }

    @Test
    fun reglesZeroDevientNull() {
        val r = Releve.rulesJson(true, 5, 3f, 10f)
        assertEquals(true, r.getBoolean("fixe_seulement"))
        assertEquals(5, r.getInt("epoques_min"))
        assertEquals(0.03, r.getDouble("dispersion_max_m"), 1e-12)
        assertEquals(10.0, r.getDouble("age_max_s"), 0.0)
        val libre = Releve.rulesJson(false, 1, 0f, 0f)
        assertTrue(libre.isNull("dispersion_max_m"))
        assertTrue(libre.isNull("age_max_s"))
        assertEquals(
            "fixe seulement, 5 époques au moins, dispersion ≤ 3,0 cm, corrections ≤ 10 s",
            Releve.rulesTextOf(true, 5, 3f, 10f),
        )
        assertEquals("toute qualité, 1 époques au moins", Releve.rulesTextOf(false, 1, 0f, 0f))
    }

    @Test
    fun mesureAcceptableOuRefusee() {
        val ok = JSONObject()
            .put("epoques", 5)
            .put("epoques_recues", 5)
            .put("part_fixe", 1.0)
            .put("ecart_e", 0.03)
            .put("ecart_n", 0.04)
            .put("refus", JSONArray())
        assertEquals(
            "Point : 5 époque(s) retenue(s) sur 5 · 100 % fixe · dispersion 5,0 cm\n✓ point acceptable",
            Releve.texteMesure("Point", ok, null),
        )
        val refus = JSONObject()
            .put("epoques", 2)
            .put("epoques_recues", 2)
            .put("part_fixe", 0.0)
        refus.put("refus", JSONArray().put("pas en RTK fixe").put("pas assez d'époques"))
        val alertes = JSONArray().put(JSONObject().put("type", "base").put("mountpoint", "BASE0"))
        val texte = Releve.texteMesure("Sommet 3", refus, alertes)
        assertTrue(texte.startsWith("Sommet 3 : 2 époque(s) retenue(s) sur 2 · 0 % fixe\n✗ pas en RTK fixe ; pas assez d'époques"))
        assertTrue(texte.contains("⚠ Alerte du hub : base BASE0"))
        assertTrue(Releve.proposerEnregistrementForce("point refusé : flottant", false))
        assertFalse(Releve.proposerEnregistrementForce("point refusé : flottant", true))
        assertFalse(Releve.proposerEnregistrementForce("réseau coupé", false))
    }

    @Test
    fun epoqueEtCoordonneesFrancaises() {
        val fix = JSONObject()
            .put("valid", true)
            .put("lat", 45.5)
            .put("lon", 3.25)
            .put("quality", "fixed")
            .put("height_ellipsoidal_m", 200.0)
            .put("sigma_lat_m", 0.01)
        val e = Releve.epoch(fix)!!
        assertEquals(45.5, e.getDouble("lat"), 0.0)
        assertEquals(200.0, e.getDouble("h"), 0.0)
        assertEquals("fixed", e.getString("qualite"))
        assertFalse(e.has("sigma_lon"))
        assertNull(Releve.epoch(null))
        assertNull(Releve.epoch(JSONObject().put("valid", false).put("lat", 1.0).put("lon", 2.0)))
        assertNull(Releve.epoch(JSONObject().put("valid", true).put("lon", 2.0)))
        assertEquals(
            "hors de France métropolitaine : pas de Lambert-93 ni d'altitude NGF",
            Releve.frLine(null),
        )
        val fr = JSONObject()
            .put("lambert93", JSONObject().put("e", 652469.023).put("n", 6862035.259))
            .put("cc", JSONObject().put("zone", "CC49").put("e", 1652469.0).put("n", 8186203.0))
            .put("altitude", JSONObject().put("h", 56.208).put("systeme", "NGF-IGN69").put("grille", "RAF20"))
        val ligne = Releve.frLine(fr)
        assertTrue(ligne.contains("CC49"))
        assertTrue(ligne.contains("NGF-IGN69 (RAF20)"))
        assertEquals("L93", Releve.projectionSaisie(""))
        assertEquals("L93", Releve.projectionSaisie("lambert-93"))
        assertEquals("CC42", Releve.projectionSaisie("cc42"))
        assertEquals("CC50", Releve.projectionSaisie("CC50"))
        assertNull(Releve.projectionSaisie("CC41"))
        assertNull(Releve.projectionSaisie("CC51"))
        assertNull(Releve.projectionSaisie("UTM31"))
    }

    @Test
    fun nomDeCoucheEtExports() {
        assertEquals("borne_nord", Releve.slug("Borné nord"))
        assertEquals("c_12_point", Releve.slug("12 point"))
        assertEquals("", Releve.slug("   "))
        assertEquals(40, Releve.slug("a".repeat(80)).length)
        assertEquals(40, Releve.slug("1" + "a".repeat(80)).length)
        assertTrue(Releve.slug("1" + "a".repeat(80)).startsWith("c_"))
        assertEquals("text/csv", Releve.mimeExport("csv"))
        assertEquals("application/geo+json", Releve.mimeExport("geojson"))
        assertEquals("application/geo+json", Releve.mimeExport("inconnu"))
        assertEquals("application/vnd.google-earth.kml+xml", Releve.mimeExport("kml"))
        assertEquals("image/vnd.dxf", Releve.mimeExport("dxf"))
        assertEquals(listOf("geojson", "csv", "kml", "dxf"), Releve.formatsExport.map { it.first })
        val cal = Calendar.getInstance()
        cal.set(2026, Calendar.NOVEMBER, 9, 14, 5, 30)
        assertEquals("releve-20261109-1405.gpkg", Releve.nomGeoPackage(cal.time))
        val mille = Releve.fmt(1234.5, 1)
        assertEquals("1\u202f234,5", mille)
    }
}
