package fr.rtkc.rover

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.Date
import java.util.Locale
import kotlin.math.hypot

/**
 * Accès au relevé du cœur Rust (`espace-rover/releve`, opérations JSON documentées dans
 * `espace-rover/releve/src/api.rs`) : Lambert-93, altitudes NGF, couches en GeoPackage, point moyenné,
 * implantation. Aucun calcul géodésique ici : l'écran affiche ce que le cœur rend.
 */
object Releve {
    class Erreur(msg: String) : Exception(msg)

    /** Exécute une opération ; lève [Erreur] avec le message du cœur si elle échoue. */
    fun call(req: JSONObject): JSONObject {
        val raw = try {
            synchronized(verrou) { Core.nativeReleve(req.toString()) }
        } catch (e: Throwable) {
            throw Erreur("cœur du relevé indisponible : ${e.message}")
        } ?: throw Erreur(Core.nativeLastError() ?: "cœur du relevé muet")
        val r = JSONObject(raw)
        if (!r.optBoolean("ok")) throw Erreur(r.optString("erreur", "erreur inconnue"))
        return r
    }

    /** Le moteur et Android ont chacun leur SQLite. Ouvert par les deux dans un même processus, un fichier perd
     * les verrous de l'un quand l'autre le ferme : un seul y touche à la fois. */
    val verrou = Any()

    fun op(name: String, vararg kv: Pair<String, Any?>): JSONObject {
        val o = JSONObject().put("op", name)
        for ((k, v) in kv) o.put(k, v ?: JSONObject.NULL)
        return call(o)
    }

    /** Projet du téléphone : un GeoPackage dans le dossier de l'application (lisible en USB). */
    fun projectFile(ctx: Context): File {
        val dir = File(ctx.getExternalFilesDir(null) ?: ctx.filesDir, "releve")
        dir.mkdirs()
        return Projets.fichier(dir, Prefs(ctx).projetActif)
    }

    /** Époque pour le cœur, depuis le `fix` de la position du rover ; null sans position. */
    fun epoch(fix: JSONObject?): JSONObject? {
        if (fix == null || !fix.optBoolean("valid") || fix.isNull("lat") || fix.isNull("lon")) return null
        fun copy(o: JSONObject, to: String, from: String) {
            if (!fix.isNull(from)) o.put(to, fix.get(from))
        }
        val e = JSONObject()
            .put("lat", fix.getDouble("lat"))
            .put("lon", fix.getDouble("lon"))
            .put("qualite", fix.optString("quality"))
        copy(e, "h", "height_ellipsoidal_m")
        copy(e, "sigma_lat", "sigma_lat_m")
        copy(e, "sigma_lon", "sigma_lon_m")
        copy(e, "sigma_h", "sigma_height_m")
        copy(e, "age", "correction_age_s")
        copy(e, "satellites", "satellites_used")
        return e
    }

    /** Règles d'acceptation d'un point, depuis les réglages. */
    fun rules(prefs: Prefs): JSONObject =
        rulesJson(prefs.releveFixe, prefs.releveEpoques, prefs.releveDispersionCm, prefs.releveAgeMax)

    /**
     * Même objet que [rules], sans Android : 0 en dispersion ou en âge veut dire « sans limite »
     * et part en JSON null (le cœur ne refuse alors pas sur ce critère).
     */
    fun rulesJson(fixe: Boolean, epoques: Int, dispersionCm: Float, ageMaxS: Float): JSONObject = JSONObject()
        .put("fixe_seulement", fixe)
        .put("epoques_min", epoques)
        .put("dispersion_max_m", if (dispersionCm > 0f) dispersionCm / 100.0 else JSONObject.NULL)
        .put("age_max_s", if (ageMaxS > 0f) ageMaxS.toDouble() else JSONObject.NULL)

    fun rulesText(prefs: Prefs): String =
        rulesTextOf(prefs.releveFixe, prefs.releveEpoques, prefs.releveDispersionCm, prefs.releveAgeMax)

    fun rulesTextOf(fixe: Boolean, epoques: Int, dispersionCm: Float, ageMaxS: Float): String = buildString {
        append(if (fixe) "fixe seulement" else "toute qualité")
        append(", $epoques époques au moins")
        if (dispersionCm > 0f) append(", dispersion ≤ ${fmt(dispersionCm.toDouble(), 1)} cm")
        if (ageMaxS > 0f) append(", corrections ≤ ${fmt(ageMaxS.toDouble(), 0)} s")
    }

    /** Époques saisies : entier entre 1 et 3600. Null si le texte n'est pas un entier. */
    fun epoquesSaisies(texte: String): Int? =
        texte.trim().toIntOrNull()?.coerceIn(1, 3600)

    /**
     * Nombre saisi (virgule ou point), ramené à 0 s'il est négatif.
     * Null si le texte n'est pas un nombre : le réglage précédent est gardé.
     * La hauteur d'instrument suit la même borne que la dispersion et l'âge.
     */
    fun saisiePositive(texte: String): Double? {
        val v = texte.trim().replace(',', '.').toDoubleOrNull() ?: return null
        return v.coerceAtLeast(0.0)
    }

    /** Hauteur ellipsoïdale ramenée au sol. Une hauteur d'instrument négative compte pour 0. */
    fun hauteurAuSol(hauteurEllipsoide: Double, hauteurInstrument: Double): Double =
        hauteurEllipsoide - hauteurInstrument.coerceAtLeast(0.0)

    /** Nombre à la française : virgule décimale, espace fine pour les milliers. */
    fun fmt(v: Double, decimals: Int): String {
        val s = String.format(Locale.FRANCE, "%,.${decimals}f", v)
        return s.replace(' ', ' ')
    }

    /**
     * Projection saisie pour une implantation : Lambert-93, ou une conique conforme CC42 à CC50.
     * Vide vaut Lambert-93. Null si le texte n'est pas une de ces projections.
     */
    fun projectionSaisie(s: String): String? {
        val t = s.trim().uppercase().replace(" ", "").replace("-", "")
        if (t.isEmpty() || t == "L93" || t == "LAMBERT93") return "L93"
        val m = Regex("^CC(4[2-9]|50)$").matchEntire(t) ?: return null
        return "CC${m.groupValues[1]}"
    }

    /** Coordonnées françaises d'une position (bloc `fr` du cœur), sur une ligne. */
    fun frLine(fr: JSONObject?): String {
        if (fr == null) return "hors de France métropolitaine : pas de Lambert-93 ni d'altitude NGF"
        val l = fr.optJSONObject("lambert93") ?: return ""
        val sb = StringBuilder("L93  E ${fmt(l.optDouble("e"), 2)}  N ${fmt(l.optDouble("n"), 2)}")
        val cc = fr.optJSONObject("cc")
        if (cc != null && cc.optString("zone").isNotEmpty()) {
            sb.append("  ·  ").append(cc.optString("zone"))
            sb.append("  E ${fmt(cc.optDouble("e"), 2)}  N ${fmt(cc.optDouble("n"), 2)}")
        }
        val a = fr.optJSONObject("altitude")
        if (a != null && !a.isNull("h")) {
            sb.append("  ·  ").append(fmt(a.getDouble("h"), 2)).append(" m ").append(a.optString("systeme"))
            val grille = a.optString("grille")
            if (grille.isNotEmpty()) sb.append(" (").append(grille).append(")")
        }
        return sb.toString()
    }

    /** Champs d'une couche (`champs` de sa définition). */
    fun fields(layer: JSONObject): List<JSONObject> {
        val a = layer.optJSONArray("champs") ?: JSONArray()
        return (0 until a.length()).map { a.getJSONObject(it) }
    }

    fun geometryLabel(g: String): String = when (g) {
        "point" -> "points"
        "ligne" -> "lignes"
        "surface" -> "surfaces"
        else -> g
    }

    /**
     * Texte d'implantation affiché par l'écran. Les mètres viennent du cœur (`implanter`) :
     * ici on ne fait que les dire. Distance sous 10 m : 3 décimales, sinon 2. Gisement :
     * 1 décimale. `dalt_m` positif ou nul est un remblai (cible plus haute), négatif un déblai.
     */
    fun texteImplantation(
        libelle: String,
        distanceM: Double,
        gisementDeg: Double,
        deM: Double,
        dnM: Double,
        daltM: Double?,
        qualite: String,
    ): String {
        val ew = if (deM >= 0) "est" else "ouest"
        val ns = if (dnM >= 0) "nord" else "sud"
        val dz = if (daltM == null) "" else {
            "\n${if (daltM >= 0) "remblai" else "déblai"} ${fmt(kotlin.math.abs(daltM) * 100, 1)} cm"
        }
        val avert = if (qualite != "fixed") "\n⚠ pas en RTK fixe" else ""
        return "Vers $libelle : ${fmt(distanceM, if (distanceM < 10) 3 else 2)} m, gisement ${fmt(gisementDeg, 1)}°\n" +
            "${fmt(kotlin.math.abs(dnM), 3)} m au $ns, ${fmt(kotlin.math.abs(deM), 3)} m à l'$ew" + dz + avert
    }

    /** Ligne d'alerte quand le hub signale la base. Vide s'il n'y a rien. */
    fun texteAlertes(alerts: JSONArray?): String {
        if (alerts == null || alerts.length() == 0) return ""
        return "\n⚠ Alerte du hub : " + (0 until alerts.length()).joinToString(" ; ") { i ->
            val a = alerts.getJSONObject(i)
            "${a.optString("type")} ${a.optString("mountpoint")}".trim()
        }
    }

    fun texteDispersion(m: JSONObject): String {
        if (m.isNull("ecart_e") || m.isNull("ecart_n")) return ""
        return " · dispersion ${fmt(hypot(m.getDouble("ecart_e"), m.getDouble("ecart_n")) * 100, 1)} cm"
    }

    /** ✓ si le cœur n'a rien refusé, sinon ✗ et les raisons. */
    fun texteVerdict(refus: JSONArray?): String {
        if (refus == null || refus.length() == 0) return "✓ point acceptable"
        return "✗ " + (0 until refus.length()).joinToString(" ; ") { refus.getString(it) }
    }

    /** Aperçu de la mesure en cours (point ou sommet). */
    fun texteMesure(libelle: String, m: JSONObject, alertes: JSONArray?): String {
        val disp = texteDispersion(m)
        val verdict = texteVerdict(m.optJSONArray("refus"))
        return "$libelle · moyenne sur ${m.optInt("epoques")}/${m.optInt("epoques_recues")} époques" +
            " · ${fmt(100 * m.optDouble("part_fixe"), 0)} % fixe$disp\n$verdict${texteAlertes(alertes)}"
    }

    /** Nom de table ou de champ : minuscules sans accent, chiffres, « _ ». */
    fun slug(s: String): String {
        val n = java.text.Normalizer.normalize(s.lowercase(Locale.ROOT), java.text.Normalizer.Form.NFD)
            .replace(Regex("\\p{M}+"), "")
            .replace(Regex("[^a-z0-9]+"), "_")
            .trim('_')
            .take(40)
        return if (n.isNotEmpty() && n[0].isDigit()) "c_$n".take(40) else n
    }

    val formatsExport = listOf(
        "geojson" to "GeoJSON · géométrie et attributs",
        "csv" to "CSV · tableau",
        "kml" to "KML · visualisation",
        "dxf" to "DXF · Lambert-93 en mètres",
    )

    /** Type MIME du fichier proposé à l'enregistrement. */
    fun mimeExport(format: String): String = when (format) {
        "csv" -> "text/csv"
        "kml" -> "application/vnd.google-earth.kml+xml"
        "dxf" -> "image/vnd.dxf"
        else -> "application/geo+json"
    }

    fun nomGeoPackage(horodatage: Date): String {
        val f = java.text.SimpleDateFormat("yyyyMMdd-HHmm", Locale.ROOT)
        return "releve-${f.format(horodatage)}.gpkg"
    }

    /**
     * Vrai quand l'écran doit proposer « enregistrer quand même » : le cœur a refusé
     * et l'opérateur n'a pas déjà passé outre.
     */
    fun proposerEnregistrementForce(message: String, dejaAccepte: Boolean): Boolean =
        !dejaAccepte && message.contains("refusé")
}
