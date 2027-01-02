// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import android.database.sqlite.SQLiteDatabase
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.system.Os
import java.io.File
import java.io.InputStream
import java.io.OutputStream
import java.util.Locale
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicLong
import kotlin.math.PI
import kotlin.math.atan
import kotlin.math.sinh

internal object MbTilesGrille {
    const val ZOOM_MAX = 22
    private val FORMATS_RASTER = setOf("png", "jpg", "jpeg", "webp")

    fun formatRaster(format: String?) =
        format?.trim()?.lowercase(Locale.ROOT) in FORMATS_RASTER

    fun tms(scheme: String?): Boolean = when (scheme?.trim()?.lowercase(Locale.ROOT)) {
        null, "", "tms" -> true
        "xyz" -> false
        else -> throw IllegalArgumentException("Schéma de tuiles non pris en charge")
    }

    /** Ligne à lire dans la base pour une coordonnée écran XYZ. */
    fun ligne(z: Int, x: Int, y: Int, tms: Boolean): Int? {
        if (z !in 0..ZOOM_MAX) return null
        val n = 1 shl z
        if (x !in 0 until n || y !in 0 until n) return null
        return if (tms) n - 1 - y else y
    }

    data class Vue(val lat: Double, val lon: Double, val zoom: Double)

    fun vue(center: String?, z: Int, x: Int, row: Int, tms: Boolean, zmax: Int): Vue {
        val morceaux = center?.split(',', limit = 4)?.map { it.trim().toDoubleOrNull() }
        if (morceaux?.size == 3) {
            val (lon, lat, zoom) = morceaux
            if (lon != null && lat != null && zoom != null && lon in -180.0..180.0 &&
                lat in -85.0..85.0 && zoom.isFinite()
            ) {
                return Vue(lat, lon, zoom.coerceIn(z.toDouble(), zmax.toDouble()))
            }
        }
        val y = requireNotNull(ligne(z, x, row, tms))
        val n = (1 shl z).toDouble()
        val lon = (x + 0.5) / n * 360.0 - 180.0
        val lat = Math.toDegrees(atan(sinh(PI * (1.0 - 2.0 * (y + 0.5) / n))))
        return Vue(lat.coerceIn(-85.0, 85.0), lon, z.toDouble())
    }

    fun copier(origine: InputStream, destination: OutputStream, max: Long) {
        val tampon = ByteArray(64 * 1024)
        var total = 0L
        while (true) {
            val n = origine.read(tampon)
            if (n < 0) break
            total += n.toLong()
            require(total <= max) { "Fichier MBTiles trop volumineux" }
            destination.write(tampon, 0, n)
        }
    }
}

/** Une carte raster locale. Le schéma peut exposer tiles et metadata sous forme de vues. */
internal class MbTiles private constructor(
    private val db: SQLiteDatabase,
    val nom: String,
    val attribution: String,
    val minZoom: Int,
    val maxZoom: Int,
    val vue: MbTilesGrille.Vue,
    private val tms: Boolean,
) : AutoCloseable {
    val cle = sequence.incrementAndGet()

    @Synchronized
    fun bitmap(z: Int, x: Int, y: Int): Bitmap? {
        if (z !in minZoom..maxZoom || !db.isOpen) return null
        val row = MbTilesGrille.ligne(z, x, y, tms) ?: return null
        return db.rawQuery(
            "SELECT CASE WHEN length(tile_data) <= CAST(? AS INTEGER) THEN tile_data END FROM tiles " +
                "WHERE zoom_level = ? AND tile_column = ? AND tile_row = ? LIMIT 1",
            arrayOf(TAILLE_TUILE.toString(), z.toString(), x.toString(), row.toString()),
        ).use { c ->
            if (!c.moveToFirst() || c.isNull(0)) return null
            val bytes = c.getBlob(0)
            val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
            BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
            if (bounds.outWidth !in 2..1024 || bounds.outHeight !in 2..1024 ||
                bounds.outMimeType !in MIME_RASTER
            ) return null
            val options = BitmapFactory.Options().apply {
                inSampleSize = if (maxOf(bounds.outWidth, bounds.outHeight) > 512) 2 else 1
            }
            BitmapFactory.decodeByteArray(bytes, 0, bytes.size, options)
        }
    }

    @Synchronized
    override fun close() = db.close()

    companion object {
        const val SOURCE = "MBTILES"
        private val MIME_RASTER = setOf("image/png", "image/jpeg", "image/webp")
        private const val TAILLE_TUILE = 1_500_000
        private const val TAILLE_FOND = 2L * 1024 * 1024 * 1024
        private val sequence = AtomicLong()
        val fichiers = Executors.newSingleThreadExecutor()

        private data class Adresse(val z: Int, val x: Int, val ligne: Int)

        private fun borne(db: SQLiteDatabase, ordre: String): Adresse {
            val sql = "SELECT zoom_level, tile_column, tile_row FROM tiles ORDER BY zoom_level $ordre LIMIT 1"
            return db.rawQuery(sql, null).use { c ->
                require(c.moveToFirst()) { "Le fichier ne contient aucune tuile" }
                val z = c.getLong(0)
                val x = c.getLong(1)
                val row = c.getLong(2)
                require(!c.isNull(0) && !c.isNull(1) && !c.isNull(2) &&
                    z in 0L..MbTilesGrille.ZOOM_MAX.toLong() &&
                    x in 0 until (1L shl z.toInt()) && row in 0 until (1L shl z.toInt())
                ) { "Coordonnées de tuile hors limites" }
                Adresse(z.toInt(), x.toInt(), row.toInt())
            }
        }

        fun ouvrir(file: File): MbTiles {
            val db = SQLiteDatabase.openDatabase(
                file.path, null, SQLiteDatabase.OPEN_READONLY or SQLiteDatabase.NO_LOCALIZED_COLLATORS,
            )
            try {
                val meta = mutableMapOf<String, String>()
                db.rawQuery(
                    "SELECT name, substr(value, 1, 200) FROM metadata " +
                        "WHERE name IN ('name','format','attribution','center','scheme') LIMIT 32",
                    null,
                ).use { c ->
                    while (c.moveToNext()) if (!c.isNull(1)) meta[c.getString(0)] = c.getString(1)
                }
                require(MbTilesGrille.formatRaster(meta["format"])) { "Format attendu PNG, JPEG ou WebP" }
                val tms = MbTilesGrille.tms(meta["scheme"])
                val min = borne(db, "ASC")
                val max = borne(db, "DESC")
                val nom = meta["name"]?.trim()?.takeIf { it.isNotEmpty() } ?: "Fond hors ligne"
                val attribution = meta["attribution"]?.replace(Regex("<[^>]+>"), "")?.trim()
                val vue = MbTilesGrille.vue(meta["center"], min.z, min.x, min.ligne, tms, max.z)
                val fond = MbTiles(db, nom, attribution.orEmpty().ifEmpty { nom }, min.z, max.z, vue, tms)
                val y = requireNotNull(MbTilesGrille.ligne(min.z, min.x, min.ligne, tms))
                val test = fond.bitmap(min.z, min.x, y)
                require(test != null) { "La première tuile raster est illisible" }
                test.recycle()
                return fond
            } catch (e: Exception) {
                db.close()
                throw e
            }
        }

        fun importer(input: InputStream, fichier: File) {
            val temporaire = File(fichier.parentFile, "fond-en-cours.mbtiles")
            try {
                temporaire.outputStream().use { out ->
                    MbTilesGrille.copier(input, out, TAILLE_FOND)
                    out.fd.sync()
                }
                ouvrir(temporaire).close()
                // Le fichier validé remplace le précédent par un renommage atomique, sur le même volume.
                Os.rename(temporaire.path, fichier.path)
            } finally {
                temporaire.delete()
            }
        }
    }
}
