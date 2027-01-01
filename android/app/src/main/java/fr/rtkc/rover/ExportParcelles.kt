// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONArray
import org.json.JSONObject

object ExportParcelles {
    private const val VERSION = 1
    private const val ENTETE_XML = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    private const val LAMBERT_93 = "urn:ogc:def:crs:EPSG::2154"

    /** Représentation locale versionnée. Les sommets sont des paires est, nord en mètres. */
    fun stocker(liste: List<ParcelleTerrain>): String {
        val parcelles = JSONArray()
        for (p in verifier(liste)) {
            val points = JSONArray()
            for (point in p.points) points.put(JSONArray().put(point.e).put(point.n))
            parcelles.put(JSONObject(attributs(p)).put("points", points))
        }
        return JSONObject().put("version", VERSION).put("parcelles", parcelles).toString()
    }

    fun lire(texte: String): List<ParcelleTerrain> {
        val racine = JSONObject(texte)
        require(racine.opt("version") == VERSION) { "Version de parcelles inconnue." }
        val parcelles = racine.getJSONArray("parcelles")
        return verifier(List(parcelles.length()) { i ->
            val p = parcelles.getJSONObject(i)
            val points = p.getJSONArray("points")
            ParcelleTerrain(
                id = champTexte(p, "id"),
                nom = champTexte(p, "nom"),
                nature = champTexte(p, "nature"),
                points = List(points.length()) { j ->
                    val xy = points.getJSONArray(j)
                    require(xy.length() == 2) { "Paire de coordonnées Lambert-93 attendue." }
                    PointPlan(nombre(xy, 0), nombre(xy, 1))
                },
                origine = champTexte(p, "origine", ""),
                ilot = champTexte(p, "ilot", ""),
                culture = champTexte(p, "culture", ""),
            )
        })
    }

    /** L'inverse du moteur donne latitude puis longitude. GeoJSON les écrit dans l'ordre inverse. */
    fun geojson(liste: List<ParcelleTerrain>, inverse: (PointPlan) -> Pair<Double, Double>): String {
        val features = JSONArray()
        for (p in verifier(liste)) {
            val anneau = JSONArray()
            for ((lon, lat) in anneauGeographique(p.points, inverse)) {
                anneau.put(JSONArray().put(lon).put(lat))
            }
            features.put(JSONObject()
                .put("type", "Feature")
                .put("id", p.id)
                .put("properties", JSONObject(metadonnees(p)))
                .put("geometry", JSONObject().put("type", "Polygon").put("coordinates", JSONArray().put(anneau))))
        }
        return JSONObject().put("type", "FeatureCollection").put("features", features).toString()
    }

    fun kml(liste: List<ParcelleTerrain>, inverse: (PointPlan) -> Pair<Double, Double>): String = buildString {
        append(ENTETE_XML).append("<kml xmlns=\"http://www.opengis.net/kml/2.2\"><Document>\n")
        for (p in verifier(liste)) {
            append("<Placemark>")
            balise("name", p.nom)
            append("<ExtendedData>")
            for ((cle, valeur) in metadonnees(p)) {
                append("<Data name=\"").append(cle).append("\">")
                balise("value", valeur)
                append("</Data>")
            }
            append("</ExtendedData>")
            append("<Polygon><outerBoundaryIs><LinearRing><coordinates>")
            append(anneauGeographique(p.points, inverse).joinToString(" ") { (lon, lat) -> "$lon,$lat" })
            append("</coordinates></LinearRing></outerBoundaryIs></Polygon></Placemark>\n")
        }
        append("</Document></kml>\n")
    }

    /** XML géographique avec géométries GML 3.2 et attributs de l'application. */
    fun gml(liste: List<ParcelleTerrain>): String = buildString {
        append(ENTETE_XML)
        append("<rtkc:FeatureCollection gml:id=\"parcelles\" xmlns:rtkc=\"urn:rtkc:parcelles:1\" xmlns:gml=\"http://www.opengis.net/gml/3.2\">\n")
        for ((i, p) in verifier(liste).withIndex()) {
            append("<rtkc:featureMember><rtkc:Parcelle gml:id=\"parcelle-").append(i + 1).append("\">")
            for ((cle, valeur) in metadonnees(p)) balise("rtkc:$cle", valeur)
            append("<rtkc:geometrie><gml:Polygon gml:id=\"polygone-").append(i + 1)
            append("\" srsName=\"").append(LAMBERT_93).append("\" srsDimension=\"2\">")
            append("<gml:exterior><gml:LinearRing><gml:posList>")
            append((p.points + p.points.first()).joinToString(" ") { "${it.e} ${it.n}" })
            append("</gml:posList></gml:LinearRing></gml:exterior></gml:Polygon></rtkc:geometrie>")
            append("</rtkc:Parcelle></rtkc:featureMember>\n")
        }
        append("</rtkc:FeatureCollection>\n")
    }

    private fun verifier(liste: List<ParcelleTerrain>): List<ParcelleTerrain> {
        val ids = HashSet<String>()
        return liste.map { p ->
            require(ids.add(p.id)) { "Identifiant de parcelle en double." }
            p.normalisee()
        }
    }

    private fun attributs(p: ParcelleTerrain): Map<String, String> = linkedMapOf(
        "id" to p.id, "nom" to p.nom, "nature" to p.nature, "origine" to p.origine, "ilot" to p.ilot, "culture" to p.culture,
    )

    private fun metadonnees(p: ParcelleTerrain): Map<String, Any> {
        val surface = p.aireM2
        return attributs(p) + mapOf(
            "surface_m2" to surface, "surface_ha" to surface / 10_000.0, "perimetre_m" to p.perimetreM,
        )
    }

    private fun champTexte(objet: JSONObject, cle: String, defaut: String? = null): String {
        val valeur = objet.opt(cle) ?: defaut
        require(valeur is String) { "Champ texte de parcelle attendu pour « $cle »." }
        return valeur
    }

    private fun nombre(xy: JSONArray, i: Int): Double {
        val n = xy.get(i) as? Number
        require(n != null && n.toDouble().isFinite()) { "Coordonnée Lambert-93 invalide." }
        return n.toDouble()
    }

    private fun anneauGeographique(
        points: List<PointPlan>,
        inverse: (PointPlan) -> Pair<Double, Double>,
    ): List<Pair<Double, Double>> {
        val coords = points.map { point ->
            val (lat, lon) = inverse(point)
            require(lat in -90.0..90.0 && lon in -180.0..180.0) { "Coordonnée géographique invalide." }
            lon to lat
        }
        // L'anneau extérieur est parcouru dans le sens inverse des aiguilles d'une montre.
        val (x0, y0) = coords.first()
        var doubleAire = 0.0
        for (i in 1 until coords.lastIndex) {
            val (x, y) = coords[i]
            val (suivantX, suivantY) = coords[i + 1]
            doubleAire += (x - x0) * (suivantY - y0) - (suivantX - x0) * (y - y0)
        }
        require(doubleAire != 0.0) { "Le contour géographique a une aire nulle." }
        val oriente = if (doubleAire > 0) coords else coords.asReversed()
        return oriente + oriente.first()
    }

    private fun StringBuilder.balise(nom: String, valeur: Any) {
        append('<').append(nom).append('>')
        val texte = valeur.toString()
        var i = 0
        while (i < texte.length) {
            val code = Character.codePointAt(texte, i)
            when (code) {
                '&'.code -> append("&amp;")
                '<'.code -> append("&lt;")
                '>'.code -> append("&gt;")
                '"'.code -> append("&quot;")
                '\''.code -> append("&apos;")
                '\r'.code -> append("&#13;")
                '\n'.code, '\t'.code, in 0x20..0xD7FF, in 0xE000..0xFFFD, in 0x10000..0x10FFFF -> appendCodePoint(code)
                else -> throw IllegalArgumentException("Un attribut contient un caractère interdit en XML.")
            }
            i += Character.charCount(code)
        }
        append("</").append(nom).append('>')
    }
}
