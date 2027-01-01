// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import java.io.ByteArrayOutputStream
import java.io.InputStream
import org.json.JSONArray
import org.json.JSONObject
import kotlin.math.PI
import kotlin.math.atan
import kotlin.math.sinh

enum class ReseauCarte(val label: String, internal val typeWfs: String) {
    EAU("Cours d’eau", "BDTOPO_V3:troncon_hydrographique"),
    ELECTRICITE("Lignes électriques aériennes", "BDTOPO_V3:ligne_electrique"),
}

internal object ReseauxCarte {
    const val ZOOM_MIN = 14
    const val ZOOM_EMPRISE_MAX = 16
    private const val LIMITE_ENTITES = 600
    private const val LIMITE_SOMMETS = 40_000
    private const val LIMITE_OCTETS = 2 * 1024 * 1024

    data class Tuiles(val z: Int, val gauche: Int, val haut: Int, val droite: Int, val bas: Int) {
        fun url(reseau: ReseauCarte): String {
            val n = 1 shl z
            fun lon(x: Int) = x.toDouble() / n * 360.0 - 180.0
            fun lat(y: Int) = Math.toDegrees(atan(sinh(PI * (1.0 - 2.0 * y / n))))
            // En WFS 2.0, l'URN EPSG:4326 de l’emprise impose latitude, puis longitude.
            val boite = "${lat(bas)},${lon(gauche)},${lat(haut)},${lon(droite)},urn:ogc:def:crs:EPSG::4326"
            // Les positions GeoJSON renvoyées sont longitude, latitude, hauteur éventuelle.
            return "https://data.geopf.fr/wfs/ows?SERVICE=WFS&VERSION=2.0.0&REQUEST=GetFeature" +
                "&TYPENAMES=${reseau.typeWfs}&BBOX=$boite&SRSNAME=EPSG:4326&OUTPUTFORMAT=application/json&COUNT=$LIMITE_ENTITES"
        }
    }

    /** Emprise par limites de tuiles XYZ, stable lors des petits déplacements. */
    fun tuiles(z: Int, gauche: Int, haut: Int, droite: Int, bas: Int): Tuiles? {
        if (z !in ZOOM_MIN..ZOOM_EMPRISE_MAX) return null
        val n = 1 shl z
        if (gauche !in 0 until droite || droite > n || haut !in 0 until bas || bas > n) return null
        // Évite les requêtes très larges en vue d’ensemble ou sur les écrans de grande taille.
        if ((droite - gauche).toLong() * (bas - haut) > 24) return null
        return Tuiles(z, gauche, haut, droite, bas)
    }

    data class Traits(val lignes: List<List<DoubleArray>>, val tronque: Boolean)

    fun octets(source: InputStream): ByteArray {
        val contenu = ByteArrayOutputStream()
        val tampon = ByteArray(8192)
        while (true) {
            val n = source.read(tampon)
            if (n < 0) break
            require(contenu.size() + n <= LIMITE_OCTETS) { "Réponse cartographique trop volumineuse." }
            contenu.write(tampon, 0, n)
        }
        return contenu.toByteArray()
    }

    fun lire(source: InputStream): Traits {
        val collection = JSONObject(octets(source).toString(Charsets.UTF_8))
        require(collection.optString("type") == "FeatureCollection") { "Réponse cartographique invalide." }
        val elements = collection.getJSONArray("features")
        val lignes = mutableListOf<List<DoubleArray>>()
        var sommets = 0

        fun ajouter(coordonnees: JSONArray) {
            if (coordonnees.length() < 2) return
            require(coordonnees.length() <= LIMITE_SOMMETS - sommets) { "Trop de sommets à afficher." }
            // Une ligne mal formée est écartée en entier pour éviter de joindre deux tronçons.
            val ligne = ArrayList<DoubleArray>(coordonnees.length())
            for (i in 0 until coordonnees.length()) {
                val p = coordonnees.optJSONArray(i) ?: return
                val lon = p.optDouble(0)
                val lat = p.optDouble(1)
                if (lon !in -180.0..180.0 || lat !in -85.051129..85.051129) return
                ligne += doubleArrayOf(lat, lon)
            }
            sommets += ligne.size
            lignes += ligne
        }

        for (i in 0 until minOf(elements.length(), LIMITE_ENTITES)) {
            val geom = elements.optJSONObject(i)?.optJSONObject("geometry") ?: continue
            val coordonnees = geom.optJSONArray("coordinates") ?: continue
            when (geom.optString("type")) {
                "LineString" -> ajouter(coordonnees)
                "MultiLineString" -> for (j in 0 until coordonnees.length()) coordonnees.optJSONArray(j)?.let(::ajouter)
            }
        }
        val tronque = elements.length() >= LIMITE_ENTITES ||
            collection.optLong("numberMatched", -1) > collection.optLong("numberReturned", elements.length().toLong())
        return Traits(lignes, tronque)
    }
}
