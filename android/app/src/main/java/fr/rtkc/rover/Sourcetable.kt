package fr.rtkc.rover

import java.io.ByteArrayOutputStream
import java.net.InetSocketAddress
import java.net.Socket
import kotlin.math.asin
import kotlin.math.cos
import kotlin.math.sin
import kotlin.math.sqrt

/** Table des sources d'un caster pour choisir le point de montage. */
object Sourcetable {
    data class Entry(
        val mountpoint: String,
        val identifier: String,
        val format: String,
        val lat: Double?,
        val lon: Double?,
        val km: Double? = null,
        val exigeGga: Boolean = false,
    ) {
        val label: String
            get() = buildString {
                append(mountpoint)
                if (identifier.isNotEmpty() && identifier != mountpoint) append(" — ").append(identifier)
                if (km != null) append(" — %.1f km".format(km))
                if (format.isNotEmpty()) append(" (").append(format).append(')')
                if (exigeGga) append(" · GGA requis")
            }
    }

    /**
     * Lit la table (requête NTRIP 1, réponse brute sans découpage en blocs) ; au plus 2 Mo, 8 s.
     * Les points de montage virtuels (NEAR, VBS…) sont en tête, puis les bases par distance si la
     * position est connue.
     */
    fun fetch(host: String, port: Int, lat: Double?, lon: Double?): List<Entry> {
        Socket().use { s ->
            s.connect(InetSocketAddress(host, port), 8000)
            s.soTimeout = 8000
            val req = "GET / HTTP/1.0\r\nUser-Agent: NTRIP RtkcRover/0.1\r\nAccept: */*\r\n\r\n"
            s.getOutputStream().write(req.toByteArray(Charsets.US_ASCII))
            val out = ByteArrayOutputStream()
            val buf = ByteArray(8192)
            val input = s.getInputStream()
            while (out.size() < 2_000_000) {
                val n = input.read(buf)
                if (n < 0) break
                out.write(buf, 0, n)
                if (out.toString("ISO-8859-1").contains("ENDSOURCETABLE")) break
            }
            return sort(parse(out.toString("UTF-8")), lat, lon)
        }
    }

    fun parse(text: String): List<Entry> = text.lineSequence()
        .map { it.trim() }
        .filter { it.startsWith("STR;") }
        .mapNotNull { line ->
            val f = line.split(';')
            if (f.size < 11 || f[1].isEmpty()) {
                null
            } else {
                Entry(f[1], f[2], f[3], f[9].toDoubleOrNull(), f[10].toDoubleOrNull(),
                    exigeGga = f.getOrNull(11) == "1" || ClientNtrip.exigeGga(f[1]))
            }
        }
        .toList()

    fun sort(list: List<Entry>, lat: Double?, lon: Double?): List<Entry> {
        val withKm = list.map { e ->
            if (lat != null && lon != null && e.lat != null && e.lon != null && (e.lat != 0.0 || e.lon != 0.0)) {
                e.copy(km = km(lat, lon, e.lat, e.lon))
            } else {
                e
            }
        }
        return withKm.sortedWith(
            compareBy<Entry>({ if (ClientNtrip.exigeGga(it.mountpoint)) 0 else 1 },
                { it.km ?: Double.MAX_VALUE }, { it.mountpoint }),
        )
    }

    fun km(lat1: Double, lon1: Double, lat2: Double, lon2: Double): Double {
        val r = Math.PI / 180
        val a = sin((lat2 - lat1) * r / 2).let { it * it } +
            cos(lat1 * r) * cos(lat2 * r) * sin((lon2 - lon1) * r / 2).let { it * it }
        return 2 * 6371.0 * asin(minOf(1.0, sqrt(a)))
    }
}
