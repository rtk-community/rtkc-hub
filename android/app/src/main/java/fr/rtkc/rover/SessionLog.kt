package fr.rtkc.rover

import android.content.Context
import android.os.Build
import org.json.JSONObject
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileOutputStream
import java.io.OutputStream
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

/**
 * Enregistrement d'une session pour le diagnostic, dans le stockage privé de l'application :
 * - `recepteur.nmea` : les octets du récepteur tels quels (GGA, GSA, GSV, GST… et tout binaire) ;
 * - `etat.csv` : une ligne par seconde (liaison, qualité, satellites, précision, âge et état des
 *   corrections, point de montage, distance à la base) ;
 * - `journal.txt` : les événements de l'application.
 * Aucun mot de passe n'y figure. Les trois dernières sessions sont gardées (300 Mo au plus) ;
 * « Exporter le journal » en fait une archive .zip à enregistrer ou à envoyer.
 */
class SessionLog private constructor(val dir: File) {
    private val raw: OutputStream = BufferedOutputStream(FileOutputStream(File(dir, "recepteur.nmea"), true), 64 * 1024)
    private val state = File(dir, "etat.csv").printWriter()
    private val journal = File(dir, "journal.txt").printWriter()
    private var rawBytes = 0L
    @Volatile private var closed = false

    companion object {
        private const val KEEP = 3
        private const val MAX_RAW = 100L * 1024 * 1024
        private val STAMP = SimpleDateFormat("yyyyMMdd-HHmmss", Locale.ROOT)

        fun root(ctx: Context) = File(ctx.filesDir, "sessions")

        /** Nouvelle session ; les plus anciennes au-delà de [KEEP] sont effacées. */
        fun start(ctx: Context): SessionLog? = try {
            val r = root(ctx)
            r.mkdirs()
            val old = r.listFiles()?.filter { it.isDirectory }?.sortedBy { it.name } ?: emptyList()
            for (d in old.dropLast(KEEP - 1)) d.deleteRecursively()
            val d = File(r, "session-" + STAMP.format(Date()))
            d.mkdirs()
            SessionLog(d).also { it.header(ctx) }
        } catch (_: Exception) {
            null
        }

        /** Dernière session enregistrée (en cours ou non). */
        fun latest(ctx: Context): File? =
            root(ctx).listFiles()?.filter { it.isDirectory }?.maxByOrNull { it.name }

        /** Archive .zip d'une session (fichiers à plat). */
        fun zip(dir: File, out: OutputStream) {
            ZipOutputStream(out).use { z ->
                for (f in dir.listFiles()?.sortedBy { it.name } ?: emptyList()) {
                    if (!f.isFile) continue
                    z.putNextEntry(ZipEntry("${dir.name}/${f.name}"))
                    f.inputStream().use { it.copyTo(z) }
                    z.closeEntry()
                }
            }
        }
    }

    private fun header(ctx: Context) {
        val v = try {
            @Suppress("DEPRECATION")
            ctx.packageManager.getPackageInfo(ctx.packageName, 0).versionName
        } catch (_: Exception) {
            "?"
        }
        note("Rover de RTK Community $v — ${Build.MANUFACTURER} ${Build.MODEL}, Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})")
        state.println("heure_locale;liaison;qualite;satellites;hdop;sigma_plan_m;sigma_haut_m;age_corrections_s;corrections;point_de_montage;base_km;lat;lon;h_ell_m")
        state.flush()
    }

    /** Octets lus du récepteur. */
    @Synchronized fun receiver(b: ByteArray, n: Int) {
        if (closed || n <= 0 || rawBytes > MAX_RAW) return
        try {
            raw.write(b, 0, n)
            rawBytes += n
        } catch (_: Exception) {
        }
    }

    @Synchronized fun note(line: String) {
        if (closed) return
        val t = SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.ROOT).format(Date())
        journal.println("$t  $line")
        journal.flush()
    }

    /** Une ligne d'état (appelée chaque seconde). */
    @Synchronized fun tick(link: String, position: JSONObject?) {
        if (closed) return
        val fix = position?.optJSONObject("fix")
        val c = position?.optJSONObject("corrections")
        fun d(o: JSONObject?, k: String): String =
            if (o == null || o.isNull(k)) "" else o.optDouble(k).toString()
        fun s(o: JSONObject?, k: String): String =
            if (o == null || o.isNull(k)) "" else o.optString(k).replace(';', ',')
        val sh = if (fix != null && !fix.isNull("sigma_lat_m") && !fix.isNull("sigma_lon_m")) {
            "%.3f".format(Locale.ROOT, Math.hypot(fix.optDouble("sigma_lat_m"), fix.optDouble("sigma_lon_m")))
        } else {
            ""
        }
        val t = SimpleDateFormat("HH:mm:ss", Locale.ROOT).format(Date())
        state.println(
            listOf(
                t, link.replace(';', ','), s(fix, "quality"), s(fix, "satellites_used"), d(fix, "hdop"), sh,
                d(fix, "sigma_height_m"), d(fix, "correction_age_s"), s(c, "state"), s(c, "mountpoint"),
                d(c, "base_distance_km"), d(fix, "lat"), d(fix, "lon"), d(fix, "height_ellipsoidal_m"),
            ).joinToString(";"),
        )
        state.flush()
        try {
            raw.flush()
        } catch (_: Exception) {
        }
    }

    @Synchronized fun close() {
        if (closed) return
        closed = true
        try { raw.close() } catch (_: Exception) { }
        state.close()
        journal.close()
    }
}
