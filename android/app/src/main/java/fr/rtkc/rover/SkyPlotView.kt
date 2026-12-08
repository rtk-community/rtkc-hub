package fr.rtkc.rover

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Typeface
import android.view.View
import org.json.JSONObject
import kotlin.math.cos
import kotlin.math.sin

/**
 * Vue du ciel (skyplot) : satellites en vue d'après les GSV du récepteur, placés par azimut et
 * élévation (centre : zénith, bord : horizon ; cercles à 30° et 60°). Une couleur par
 * constellation ; pastille pleine si le satellite sert à la solution (GSA), vide sinon.
 */
class SkyPlotView(ctx: Context) : View(ctx) {
    data class Sat(val sys: String, val prn: Int, val el: Double, val az: Double, val snr: Int?, val used: Boolean)

    companion object {
        /** Lettre RINEX, nom et couleur de chaque constellation (noms du cœur `rover-core`). */
        private val SYSTEMS = linkedMapOf(
            "gps" to Triple("G", "GPS", Color.rgb(37, 99, 235)),
            "galileo" to Triple("E", "Galileo", Color.rgb(124, 58, 237)),
            "glonass" to Triple("R", "GLONASS", Color.rgb(220, 38, 38)),
            "beidou" to Triple("C", "BeiDou", Color.rgb(234, 88, 12)),
            "qzss" to Triple("J", "QZSS", Color.rgb(13, 148, 136)),
            "navic" to Triple("I", "NavIC", Color.rgb(161, 98, 7)),
            "sbas" to Triple("S", "SBAS", Color.rgb(107, 114, 128)),
        )

        fun parse(fix: JSONObject?): List<Sat> {
            val a = fix?.optJSONArray("satellites") ?: return emptyList()
            val out = ArrayList<Sat>()
            for (i in 0 until a.length()) {
                val o = a.optJSONObject(i) ?: continue
                if (o.isNull("elevation_deg") || o.isNull("azimuth_deg")) continue
                out += Sat(
                    sys = o.optString("constellation"),
                    prn = o.optInt("prn"),
                    el = o.optDouble("elevation_deg"),
                    az = o.optDouble("azimuth_deg"),
                    snr = if (o.isNull("snr_dbhz")) null else o.optInt("snr_dbhz"),
                    used = o.optBoolean("used"),
                )
            }
            return out
        }

        /** « GPS 8/10 · Galileo 5/7 » : satellites utilisés sur satellites placés, par constellation. */
        fun legend(sats: List<Sat>): String {
            if (sats.isEmpty()) return "aucun satellite en vue pour le moment"
            return SYSTEMS.entries.mapNotNull { (key, v) ->
                val all = sats.filter { it.sys == key }
                if (all.isEmpty()) null else "${v.second} ${all.count { it.used }}/${all.size}"
            }.joinToString("  ·  ") + "  (utilisés/en vue)"
        }
    }

    private var sats: List<Sat> = emptyList()
    private val d = resources.displayMetrics.density
    private val grid = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = d
        color = Color.rgb(190, 196, 193)
    }
    private val axis = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = 13 * d
        textAlign = Paint.Align.CENTER
        color = Color.rgb(90, 96, 93)
        typeface = Typeface.DEFAULT_BOLD
    }
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val ring = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 2 * d
    }
    private val label = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = 9 * d
        textAlign = Paint.Align.CENTER
        typeface = Typeface.DEFAULT_BOLD
    }

    fun update(fix: JSONObject?) {
        sats = parse(fix)
        invalidate()
    }

    fun satellites(): List<Sat> = sats

    override fun onMeasure(widthSpec: Int, heightSpec: Int) {
        val w = MeasureSpec.getSize(widthSpec)
        val side = minOf(w, (300 * d).toInt())
        setMeasuredDimension(w, side)
    }

    override fun onDraw(c: Canvas) {
        super.onDraw(c)
        val cx = width / 2f
        val cy = height / 2f
        val r = minOf(width, height) / 2f - 18 * d
        if (r <= 0f) return
        for (el in intArrayOf(0, 30, 60)) c.drawCircle(cx, cy, r * (90 - el) / 90f, grid)
        c.drawLine(cx - r, cy, cx + r, cy, grid)
        c.drawLine(cx, cy - r, cx, cy + r, grid)
        val lift = axis.textSize / 3f
        c.drawText("N", cx, cy - r - 5 * d, axis)
        c.drawText("S", cx, cy + r + 5 * d + axis.textSize * 0.8f, axis)
        c.drawText("E", cx + r + 9 * d, cy + lift, axis)
        c.drawText("O", cx - r - 9 * d, cy + lift, axis)
        val dot = 10 * d
        // Les satellites non utilisés d'abord : les pastilles pleines restent au-dessus.
        for (s in sats.sortedBy { it.used }) {
            val info = SYSTEMS[s.sys] ?: Triple("?", s.sys, Color.GRAY)
            val dist = r * (90.0 - s.el.coerceIn(0.0, 90.0)) / 90.0
            val a = Math.toRadians(s.az)
            val x = (cx + dist * sin(a)).toFloat()
            val y = (cy - dist * cos(a)).toFloat()
            if (s.used) {
                fill.color = info.third
                c.drawCircle(x, y, dot, fill)
                label.color = Color.WHITE
            } else {
                fill.color = Color.WHITE
                c.drawCircle(x, y, dot, fill)
                ring.color = info.third
                c.drawCircle(x, y, dot - d, ring)
                label.color = info.third
            }
            c.drawText("${info.first}${s.prn}", x, y + label.textSize / 3f, label)
        }
    }
}
