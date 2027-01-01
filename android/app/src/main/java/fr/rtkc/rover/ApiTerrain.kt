// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONException
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.net.SocketTimeoutException
import java.net.URI
import java.net.URISyntaxException
import java.net.URL
import javax.net.ssl.HttpsURLConnection
import javax.net.ssl.SSLException

/** Requêtes bloquantes, à exécuter hors du fil de l'interface. */
class ApiTerrain internal constructor(
    serveur: String,
    jeton: String,
    private val connexion: (URL) -> HttpsURLConnection,
) {
    constructor(serveur: String, jeton: String) :
        this(serveur, jeton, { url -> url.openConnection() as HttpsURLConnection })

    class Erreur(message: String) : IOException(message)

    val serveur = normaliser(serveur)
    private val jeton = jeton.trim().also {
        if (it.isNotEmpty() && !JETON.matches(it)) throw Erreur("Format du jeton d’appareil invalide.")
    }

    fun session(): JSONObject {
        if (jeton.isEmpty()) throw Erreur("La session du Hub exige un jeton d’appareil.")
        return requete("/rover/session", 200).also {
            if (it.optJSONArray("sessions") == null) throw Erreur("Réponse de session du Hub invalide.")
        }
    }

    fun signaler(rapport: JSONObject): String {
        val contenu = rapport.toString().toByteArray(Charsets.UTF_8)
        if (contenu.size > MAX_RAPPORT) throw Erreur("Signalement trop volumineux.")
        val retour = requete("/reports", 202, contenu)
        val reference = retour.optString("fingerprint")
        if (retour.opt("accepted") != true || !EMPREINTE.matches(reference)) {
            throw Erreur("Le Hub n’a pas confirmé le signalement.")
        }
        return reference
    }

    private fun requete(route: String, attendu: Int, contenu: ByteArray? = null): JSONObject {
        var ouverte: HttpsURLConnection? = null
        try {
            val http = connexion(URL("$serveur/api/v1$route")).also { ouverte = it }
            http.instanceFollowRedirects = false
            http.connectTimeout = 8_000
            http.readTimeout = 8_000
            http.useCaches = false
            http.setRequestProperty("Accept", "application/json")
            if (jeton.isNotEmpty()) http.setRequestProperty("Authorization", "Bearer $jeton")
            if (contenu != null) {
                http.requestMethod = "POST"
                http.doOutput = true
                http.setRequestProperty("Content-Type", "application/json; charset=utf-8")
                http.setFixedLengthStreamingMode(contenu.size)
                http.outputStream.use { it.write(contenu) }
            }
            val statut = http.responseCode
            if (statut != attendu) throw erreurHttp(statut, http.getHeaderField("Retry-After"))

            val octets = ByteArrayOutputStream()
            http.inputStream.use { source ->
                val tampon = ByteArray(4096)
                val debut = System.nanoTime()
                while (true) {
                    if (System.nanoTime() - debut > 8_000_000_000L) throw SocketTimeoutException()
                    val taille = source.read(tampon)
                    if (taille < 0) break
                    if (octets.size() + taille > MAX_REPONSE) throw Erreur("Réponse du Hub trop volumineuse.")
                    octets.write(tampon, 0, taille)
                }
            }
            return JSONObject(octets.toByteArray().toString(Charsets.UTF_8))
        } catch (e: Erreur) {
            throw e
        } catch (_: SSLException) {
            throw Erreur("Connexion HTTPS au Hub impossible.")
        } catch (_: SocketTimeoutException) {
            throw Erreur("Le Hub n’a pas répondu dans le délai prévu.")
        } catch (_: IOException) {
            throw Erreur("Le Hub est injoignable.")
        } catch (_: JSONException) {
            throw Erreur("Réponse du Hub illisible.")
        } finally {
            ouverte?.disconnect()
        }
    }

    private fun erreurHttp(statut: Int, attente: String?): Erreur = Erreur(
        when (statut) {
            in 300..399 -> "Le Hub a demandé une redirection. Vérifiez son adresse HTTPS."
            401 -> "Jeton d’appareil refusé par le Hub."
            403 -> "Le Hub refuse l’accès à cette fonction."
            404, 405 -> "Cette fonction est indisponible sur ce Hub."
            413 -> "Signalement trop volumineux."
            400, 422 -> "Le Hub a refusé la requête."
            429 -> {
                val secondes = attente?.trim()?.toIntOrNull()?.takeIf { it > 0 }
                if (secondes == null) "Quota du Hub atteint. Réessayez plus tard."
                else "Quota du Hub atteint. Réessayez dans $secondes s."
            }
            in 500..599 -> "Le Hub rencontre une erreur. Réessayez plus tard."
            else -> "Réponse inattendue du Hub."
        },
    )

    companion object {
        private val JETON = Regex("""rv1\.[A-Za-z0-9]{12}\.[A-Za-z0-9]{32}""")
        private val EMPREINTE = Regex("[0-9a-f]{24}")
        private const val MAX_RAPPORT = 32 * 1024
        private const val MAX_REPONSE = 128 * 1024

        /** Accepte la racine HTTPS du Hub et une adresse se terminant par /api/v1. */
        fun normaliser(s: String): String {
            val uri = try {
                URI(s.trim())
            } catch (_: URISyntaxException) {
                throw Erreur("Adresse HTTPS du Hub invalide.")
            }
            val chemin = uri.rawPath?.removeSuffix("/")
            if (!uri.scheme.equals("https", ignoreCase = true) || uri.host == null ||
                uri.rawUserInfo != null || uri.rawQuery != null || uri.rawFragment != null ||
                (uri.port != -1 && uri.port !in 1..65535) ||
                (chemin != "" && chemin != "/api/v1")
            ) {
                throw Erreur("Utilisez la racine HTTPS du Hub ou son adresse avec /api/v1.")
            }
            return "https://${uri.rawAuthority}"
        }
    }
}
