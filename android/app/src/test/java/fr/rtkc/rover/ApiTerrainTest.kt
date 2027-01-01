// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject
import org.junit.Assert.*
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.net.SocketTimeoutException
import java.net.URL
import java.security.cert.Certificate
import javax.net.ssl.HttpsURLConnection

class ApiTerrainTest {
    private class Reponse(url: URL, val statut: Int, val json: String) : HttpsURLConnection(url) {
        var deconnectee = false
        var lectures = 0
        var attente: String? = null
        var erreur: IOException? = null
        val sortie = ByteArrayOutputStream()

        override fun connect() = Unit
        override fun disconnect() { deconnectee = true }
        override fun usingProxy() = false
        override fun getResponseCode(): Int = erreur?.let { throw it } ?: statut
        override fun getHeaderField(name: String): String? = if (name == "Retry-After") attente else null
        override fun getInputStream() = json.byteInputStream().also { lectures++ }
        override fun getOutputStream() = sortie
        override fun getCipherSuite() = ""
        override fun getLocalCertificates(): Array<Certificate>? = null
        override fun getServerCertificates() = emptyArray<Certificate>()
    }

    private val adresse = "https://hub.example.invalid:8443"
    private val jeton = "rv1.appareil0000." + "a".repeat(32)
    private val empreinte = "0123456789abcdef01234567"

    @Test fun normaliseUniquementLesAdressesHttpsDuHub() {
        for (chemin in listOf("", "/", "/api/v1", "/api/v1/")) {
            assertEquals(adresse, ApiTerrain.normaliser(" $adresse$chemin "))
        }
        for (adresseInvalide in listOf(
            adresse.replace("https", "http"),
            "$adresse/api/v1?x=y", "$adresse#test", "$adresse/autre", "$adresse/%61pi/v1",
            "https://exemple@hub.example.invalid", "https://hub.example.invalid:70000", "hub.example.invalid",
        )) {
            assertThrows(ApiTerrain.Erreur::class.java) { ApiTerrain.normaliser(adresseInvalide) }
        }
    }

    @Test fun sessionAppelleLaRouteEtJointLeJeton() {
        lateinit var http: Reponse
        val api = ApiTerrain("$adresse/api/v1", jeton) { url ->
            assertEquals("$adresse/api/v1/rover/session", url.toString())
            Reponse(url, 200, """{"sessions":[{"served_mountpoint":"BASE-EXEMPLE"}]}""").also { http = it }
        }
        assertEquals(1, api.session().getJSONArray("sessions").length())
        assertEquals("GET", http.requestMethod)
        assertEquals("Bearer $jeton", http.getRequestProperty("Authorization"))
        assertFalse(http.instanceFollowRedirects)
        assertTrue(http.connectTimeout > 0 && http.readTimeout > 0)
        assertTrue(http.deconnectee)
    }

    @Test fun exigeUnJetonPourSession() {
        val api = ApiTerrain(adresse, "") { error("requête inattendue") }
        assertThrows(ApiTerrain.Erreur::class.java) { api.session() }
        assertThrows(ApiTerrain.Erreur::class.java) { ApiTerrain(adresse, "$jeton\r\nSuite") }
    }

    @Test fun signalementAnonymeAccepte() {
        lateinit var http: Reponse
        val api = ApiTerrain(adresse, "") { url ->
            assertEquals("$adresse/api/v1/reports", url.toString())
            Reponse(url, 202, """{"accepted":true,"fingerprint":"$empreinte"}""").also { http = it }
        }
        val objet = JSONObject().put("message", "Incident simulé")
        assertEquals(empreinte, api.signaler(objet))
        assertEquals("POST", http.requestMethod)
        assertNull(http.getRequestProperty("Authorization"))
        assertEquals("application/json; charset=utf-8", http.getRequestProperty("Content-Type"))
        assertEquals(objet.toString(), http.sortie.toByteArray().toString(Charsets.UTF_8))
        assertTrue(http.deconnectee)
    }

    @Test fun redirectionsEtQuotaNeDeclenchentPasDeNouvelleRequete() {
        for (statut in listOf(307, 401, 429)) {
            var appels = 0
            lateinit var http: Reponse
            val api = ApiTerrain(adresse, jeton) { url ->
                appels++
                Reponse(url, statut, "corps à ignorer").apply { attente = "30" }.also { http = it }
            }
            val e = assertThrows(ApiTerrain.Erreur::class.java) { api.session() }
            assertEquals(1, appels)
            assertEquals(0, http.lectures)
            assertTrue(http.deconnectee)
            if (statut == 429) assertTrue(e.message!!.contains("30 s"))
        }
    }

    @Test fun refuseLesReponsesSansConfirmationOuTropVolumineuses() {
        for (json in listOf("""{"accepted":false,"fingerprint":"$empreinte"}""", """{"accepted":true}""", "{" + " ".repeat(128 * 1024))) {
            val api = ApiTerrain(adresse, "") { Reponse(it, 202, json) }
            assertThrows(ApiTerrain.Erreur::class.java) { api.signaler(JSONObject()) }
        }
        val api = ApiTerrain(adresse, jeton) { Reponse(it, 200, "{}") }
        assertThrows(ApiTerrain.Erreur::class.java) { api.session() }
        val sansEnvoi = ApiTerrain(adresse, "") { error("requête inattendue") }
        assertThrows(ApiTerrain.Erreur::class.java) {
            sansEnvoi.signaler(JSONObject().put("message", "à".repeat(16_384)))
        }
    }

    @Test fun neReprendNiNePropageLesDetailsDeConnexion() {
        var appels = 0
        val api = ApiTerrain(adresse, jeton) { url ->
            appels++
            Reponse(url, 200, "").apply { erreur = SocketTimeoutException("$adresse $jeton") }
        }
        val e = assertThrows(ApiTerrain.Erreur::class.java) { api.session() }
        assertEquals(1, appels)
        assertFalse(e.message!!.contains(adresse))
        assertFalse(e.message!!.contains(jeton))
        assertNull(e.cause)
    }
}
