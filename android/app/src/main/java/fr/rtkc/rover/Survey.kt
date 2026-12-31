package fr.rtkc.rover

import org.json.JSONArray
import org.json.JSONObject
import java.util.Locale
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.sqrt

/**
 * Relevé de points : moyenne des époques, ramenée au sol par la hauteur d'instrument, exports CSV
 * et GeoJSON. Mêmes calculs et mêmes colonnes que l'application web (`rover-app.js`).
 */
object Survey {
    /** Une époque : position et précisions données par le cœur (`fix` de `/api/v1/position`). */
    data class Sample(
        val lat: Double,
        val lon: Double,
        val hEll: Double?,
        val alt: Double?,
        val quality: String,
        val sLat: Double?,
        val sLon: Double?,
        val sAlt: Double?,
        val sats: Int,
        val age: Double?,
    )

    data class Point(
        val name: String,
        val code: String,
        val time: String,
        val lat: Double,
        val lon: Double,
        val hEll: Double?,
        val alt: Double?,
        val hi: Double,
        val n: Int,
        val fixedRatio: Double,
        val quality: String,
        val sdE: Double?,
        val sdN: Double?,
        val sdU: Double?,
        val sigmaH: Double?,
        val sigmaV: Double?,
        val sats: Double,
        val ageMax: Double?,
        val base: String,
    )

    /** Une altitude MSL seule ne donne pas une hauteur au-dessus de l'ellipsoïde. */
    fun ellipsoidHeight(fix: JSONObject): Double? {
        fun metres(key: String) = fix.optDouble(key).takeIf { it.isFinite() }
        metres("height_ellipsoidal_m")?.let { return it }
        val altitude = metres("height_msl_m") ?: return null
        val separation = metres("geoid_separation_m") ?: return null
        return altitude + separation
    }

    fun sample(fix: JSONObject): Sample? {
        fun d(k: String): Double? = if (fix.isNull(k)) null else fix.optDouble(k).takeIf { !it.isNaN() }
        val lat = d("lat") ?: return null
        val lon = d("lon") ?: return null
        val msl = d("height_msl_m")
        val hEll = ellipsoidHeight(fix)
        return Sample(
            lat, lon, hEll, msl, fix.optString("quality"), d("sigma_lat_m"), d("sigma_lon_m"),
            d("sigma_height_m"), fix.optInt("satellites_used"), d("correction_age_s"),
        )
    }

    /** Rang d'une qualité, du meilleur au pire : fixe, flottant, différentielle, autonome. */
    private fun rank(q: String) = when (q) {
        "fixed" -> 5
        "float" -> 4
        "dgnss" -> 3
        "autonomous" -> 2
        else -> 1
    }

    fun average(samples: List<Sample>, hi: Double, name: String, code: String, time: String, base: String): Point? {
        val n = samples.size
        if (n == 0) return null
        val lat = samples.sumOf { it.lat } / n
        val lon = samples.sumOf { it.lon } / n
        val hs = samples.mapNotNull { it.hEll }
        val hEll = if (hs.isEmpty()) null else hs.average()
        val alts = samples.mapNotNull { it.alt }
        val r = Math.PI / 180
        val big = 6378137.0
        fun sd(values: List<Double>): Double? =
            if (values.size < 2) null else sqrt(values.sumOf { it * it } / (values.size - 1))
        val worst = samples.minByOrNull { rank(it.quality) }!!.quality
        val gst = samples.filter { it.sLat != null && it.sLon != null }
        val gstV = samples.mapNotNull { it.sAlt }
        val ages = samples.mapNotNull { it.age }
        return Point(
            name = name, code = code, time = time, lat = lat, lon = lon,
            hEll = hEll?.let { it - hi }, alt = if (alts.isEmpty()) null else alts.average() - hi, hi = hi, n = n,
            fixedRatio = samples.count { it.quality == "fixed" }.toDouble() / n,
            quality = Quality.label(worst),
            sdE = sd(samples.map { (it.lon - lon) * r * big * cos(lat * r) }),
            sdN = sd(samples.map { (it.lat - lat) * r * big }),
            sdU = if (hEll == null) null else sd(hs.map { it - hEll }),
            sigmaH = if (gst.isEmpty()) null else gst.sumOf { hypot(it.sLat!!, it.sLon!!) } / gst.size,
            sigmaV = if (gstV.isEmpty()) null else gstV.average(),
            sats = samples.sumOf { it.sats }.toDouble() / n,
            ageMax = ages.maxOrNull(),
            base = base,
        )
    }

    private fun num(v: Double?, d: Int) = if (v == null || v.isNaN()) "" else String.format(Locale.ROOT, "%.${d}f", v)

    /** Cellule CSV (« ; ») ; un texte commençant par = + - @ est neutralisé pour les tableurs. */
    fun cell(v: String, text: Boolean = true): String {
        var s = v
        if (text && s.isNotEmpty() && s[0] in "=+-@") s = "'$s"
        return if (s.any { it == ';' || it == '"' || it == '\n' || it == '\r' }) "\"" + s.replace("\"", "\"\"") + "\"" else s
    }

    private val HEAD = listOf(
        "nom", "code", "date_utc", "latitude", "longitude", "h_ellipsoide_m", "altitude_m",
        "hauteur_instrument_m", "epoques", "fixe_pct", "qualite", "ecart_type_e_m", "ecart_type_n_m",
        "ecart_type_u_m", "sigma_plan_m", "sigma_haut_m", "satellites", "age_corrections_max_s", "base",
    )

    fun csv(points: List<Point>): String = buildString {
        append(HEAD.joinToString(";")).append("\r\n")
        for (p in points) {
            append(
                listOf(
                    cell(p.name), cell(p.code), cell(p.time, false), num(p.lat, 9), num(p.lon, 9),
                    num(p.hEll, 3), num(p.alt, 3), num(p.hi, 3), p.n.toString(),
                    num(100 * p.fixedRatio, 0), cell(p.quality, false), num(p.sdE, 3), num(p.sdN, 3),
                    num(p.sdU, 3), num(p.sigmaH, 3), num(p.sigmaV, 3), num(p.sats, 1), num(p.ageMax, 1),
                    cell(p.base),
                ).joinToString(";"),
            ).append("\r\n")
        }
    }

    private fun round(v: Double?, d: Int): Any = if (v == null || v.isNaN()) JSONObject.NULL else num(v, d).toDouble()

    fun geoJson(points: List<Point>): String {
        val features = JSONArray()
        for (p in points) {
            val coords = JSONArray().put(round(p.lon, 9)).put(round(p.lat, 9))
            if (p.hEll != null) coords.put(round(p.hEll, 3))
            features.put(
                JSONObject()
                    .put("type", "Feature")
                    .put("geometry", JSONObject().put("type", "Point").put("coordinates", coords))
                    .put(
                        "properties",
                        JSONObject()
                            .put("nom", p.name).put("code", p.code).put("date_utc", p.time)
                            .put("h_ellipsoide_m", round(p.hEll, 3)).put("altitude_m", round(p.alt, 3))
                            .put("hauteur_instrument_m", round(p.hi, 3)).put("epoques", p.n)
                            .put("fixe_pct", Math.round(100 * p.fixedRatio)).put("qualite", p.quality)
                            .put("ecart_type_e_m", round(p.sdE, 3)).put("ecart_type_n_m", round(p.sdN, 3))
                            .put("ecart_type_u_m", round(p.sdU, 3)).put("sigma_plan_m", round(p.sigmaH, 3))
                            .put("sigma_haut_m", round(p.sigmaV, 3)).put("satellites", round(p.sats, 1))
                            .put("age_corrections_max_s", round(p.ageMax, 1)).put("base", p.base),
                    ),
            )
        }
        return JSONObject().put("type", "FeatureCollection").put("features", features).toString(1) + "\n"
    }

    fun toJson(p: Point): JSONObject = JSONObject()
        .put("name", p.name).put("code", p.code).put("time", p.time).put("lat", p.lat).put("lon", p.lon)
        .put("h_ell", p.hEll ?: JSONObject.NULL).put("alt", p.alt ?: JSONObject.NULL).put("hi", p.hi)
        .put("n", p.n).put("fixed_ratio", p.fixedRatio).put("quality", p.quality)
        .put("sd_e", p.sdE ?: JSONObject.NULL).put("sd_n", p.sdN ?: JSONObject.NULL)
        .put("sd_u", p.sdU ?: JSONObject.NULL).put("sigma_h", p.sigmaH ?: JSONObject.NULL)
        .put("sigma_v", p.sigmaV ?: JSONObject.NULL).put("sats", p.sats)
        .put("age_max", p.ageMax ?: JSONObject.NULL).put("base", p.base)

    fun fromJson(o: JSONObject): Point {
        fun d(k: String): Double? = if (o.isNull(k)) null else o.optDouble(k)
        return Point(
            o.optString("name"), o.optString("code"), o.optString("time"), o.optDouble("lat"), o.optDouble("lon"),
            d("h_ell"), d("alt"), o.optDouble("hi"), o.optInt("n"), o.optDouble("fixed_ratio"), o.optString("quality"),
            d("sd_e"), d("sd_n"), d("sd_u"), d("sigma_h"), d("sigma_v"), o.optDouble("sats"), d("age_max"),
            o.optString("base"),
        )
    }

    /** Nom suivant proposé : P12 → P13, B007 → B008. */
    fun nextName(name: String): String {
        val m = Regex("^(.*?)(\\d+)$").find(name) ?: return ""
        val digits = m.groupValues[2]
        return m.groupValues[1] + (digits.toLong() + 1).toString().padStart(digits.length, '0')
    }
}
