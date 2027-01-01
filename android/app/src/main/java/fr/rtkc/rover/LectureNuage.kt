// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import java.io.DataInputStream
import java.io.EOFException
import java.io.InputStream
import java.io.InputStreamReader
import java.io.Reader
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.Random
import kotlin.math.abs

/** Import XYZ en mètres et LAS brut, sans présumer du système de coordonnées. */
internal object LectureNuage {
    private const val LIMITE_POINTS = 30_000
    private const val LIMITE_LIGNE = 1024
    private val espaces = Regex("[ \t]+")
    private val signatureLas = "LASF".toByteArray(Charsets.US_ASCII)
    private val taillesPoints = intArrayOf(20, 28, 26, 34, 57, 63, 30, 36, 38, 59, 67)
    private const val LAZ = "Le format LAZ compressé n’est pas pris en charge. Choisissez un fichier LAS brut."

    data class Resultat(val points: List<DoubleArray>, val total: Long)

    /** L'appelant garde la fermeture de l'entrée. */
    fun lire(entree: InputStream): Resultat {
        val source = entree.buffered(64 * 1024)
        source.mark(signatureLas.size)
        val las = signatureLas.all { source.read() == it.toInt() }
        source.reset()
        return if (las) {
            try {
                lireLas(DataInputStream(source))
            } catch (_: EOFException) {
                throw IllegalArgumentException("Le fichier LAS est tronqué.")
            }
        } else {
            lireXyz(InputStreamReader(source, Charsets.US_ASCII).buffered())
        }
    }

    /** En-tête et points décrits dans la spécification ASPRS LAS 1.4 R15, § 2. */
    private fun lireLas(source: DataInputStream): Resultat {
        val octets = ByteArray(375)
        source.readFully(octets, 0, 227)
        val h = ByteBuffer.wrap(octets).order(ByteOrder.LITTLE_ENDIAN)
        val mineure = h.get(25).toInt()
        val minimum = when (mineure) {
            2 -> 227
            3 -> 235
            4 -> 375
            else -> 0
        }
        require(h.get(24).toInt() == 1 && minimum > 0) { "Versions LAS prises en charge : 1.2, 1.3 et 1.4." }
        val taille = h.getShort(94).toUShort().toInt()
        val debutPoints = h.getInt(96).toUInt().toLong()
        require(taille >= minimum && debutPoints >= taille) { "En-tête LAS invalide." }
        val format = h.get(104).toUByte().toInt()
        require(format and 0xc0 == 0) { LAZ }
        val formatMax = when (mineure) { 2 -> 3; 3 -> 5; else -> 10 }
        val taillePoint = h.getShort(105).toUShort().toInt()
        require(format <= formatMax && taillePoint >= taillesPoints[format]) { "Format de point LAS invalide." }
        source.readFully(octets, 227, minimum - 227)
        val historique = h.getInt(107).toUInt().toLong()
        val total = if (mineure < 4 || format <= 5 && historique > 0) historique else h.getLong(247)
        require(total > 0) { "Le fichier LAS n’annonce aucun point ou contient un nombre de points invalide." }
        val echelles = DoubleArray(3) { h.getDouble(131 + 8 * it) }
        val origines = DoubleArray(3) { h.getDouble(155 + 8 * it) }
        require(echelles.all { it.isFinite() && it > 0 } && origines.all { it.isFinite() }) {
            "Échelles ou décalages de coordonnées LAS invalides."
        }
        source.passer(taille.toLong() - minimum)
        passerVersPoints(source, debutPoints - taille, h.getInt(100).toUInt().toLong())

        val buffer = ByteArray(taillePoint)
        val record = ByteBuffer.wrap(buffer).order(ByteOrder.LITTLE_ENDIAN)
        val p = DoubleArray(3)
        val echantillon = Echantillon()
        var index = 0L
        while (index < total) {
            if (Thread.currentThread().isInterrupted) throw java.io.InterruptedIOException()
            source.readFully(buffer)
            for (axe in 0..2) p[axe] = record.getInt(axe * 4) * echelles[axe] + origines[axe]
            echantillon.ajouter(p)
            index++
        }
        return echantillon.resultat()
    }

    private fun passerVersPoints(source: DataInputStream, disponible: Long, nombreVlr: Long) {
        val vlr = ByteArray(54)
        val h = ByteBuffer.wrap(vlr).order(ByteOrder.LITTLE_ENDIAN)
        require(nombreVlr <= disponible / vlr.size) { "Enregistrements d’en-tête LAS invalides." }
        var reste = disponible
        var lus = 0L
        while (lus < nombreVlr) {
            require(reste >= vlr.size) { "En-tête LAS au-delà du début des points." }
            source.readFully(vlr)
            reste -= vlr.size
            val id = h.getShort(18).toUShort().toInt()
            val auteur = String(vlr, 2, 16, Charsets.US_ASCII).trimEnd('\u0000', ' ')
            require(id != 22204 || auteur != "laszip encoded") { LAZ }
            val longueur = h.getShort(20).toUShort().toLong()
            require(longueur <= reste) { "Enregistrement d’en-tête LAS tronqué." }
            source.passer(longueur)
            reste -= longueur
            lus++
        }
        source.passer(reste)
    }

    private fun InputStream.passer(n: Long) {
        var reste = n
        while (reste > 0) {
            val skip = skip(reste)
            if (skip > 0) {
                reste -= skip
            } else {
                if (read() < 0) throw EOFException()
                reste--
            }
        }
    }

    private fun lireXyz(source: Reader): Resultat {
        val echantillon = Echantillon()
        val p = DoubleArray(3)
        var numero = 0L
        while (true) {
            if (Thread.currentThread().isInterrupted) throw java.io.InterruptedIOException()
            val ligne = lireLigne(source)?.trim() ?: break
            numero++
            if (ligne.isEmpty() || ligne.startsWith("#")) continue
            val colonnes = ligne.split(espaces, limit = 4)
            require(colonnes.size == 3) { "Ligne XYZ $numero : trois coordonnées en mètres attendues." }
            for (axe in 0..2) p[axe] = colonnes[axe].toDoubleOrNull() ?: Double.NaN
            echantillon.ajouter(p) { "Ligne XYZ $numero : coordonnées invalides." }
        }
        return echantillon.resultat()
    }

    private fun lireLigne(source: Reader): String? {
        val ligne = StringBuilder()
        while (true) {
            if (Thread.currentThread().isInterrupted) throw java.io.InterruptedIOException()
            val c = source.read()
            if (c < 0) return if (ligne.isEmpty()) null else ligne.toString()
            if (c == '\n'.code) return ligne.toString()
            require(ligne.length < LIMITE_LIGNE) { "Ligne trop longue pour un fichier XYZ à trois colonnes." }
            ligne.append(c.toChar())
        }
    }

    private class Echantillon {
        private val hasard = Random(87L)
        private val points = ArrayList<DoubleArray>()
        private val extremes = arrayOfNulls<DoubleArray>(6)
        private var total = 0L

        fun ajouter(p: DoubleArray, erreur: () -> String = { "Coordonnées de point LAS invalides." }) {
            require(p.all { it.isFinite() && abs(it) <= 1e9 }, erreur)
            total++
            // Échantillonnage uniforme en un passage. La mémoire reste bornée sans nombre de points préalable.
            val indice = if (total <= LIMITE_POINTS) total - 1 else tirer(total)
            var sauve: DoubleArray? = null
            if (indice < LIMITE_POINTS) {
                sauve = p.copyOf()
                if (indice == points.size.toLong()) points.add(sauve) else points[indice.toInt()] = sauve
            }
            for (axe in 0..2) {
                val minimum = extremes[2 * axe]
                val maximum = extremes[2 * axe + 1]
                if (minimum == null || p[axe] < minimum[axe]) {
                    if (sauve == null) sauve = p.copyOf()
                    extremes[2 * axe] = sauve
                }
                if (maximum == null || p[axe] > maximum[axe]) {
                    if (sauve == null) sauve = p.copyOf()
                    extremes[2 * axe + 1] = sauve
                }
            }
        }

        private fun tirer(borne: Long): Long {
            // Conversion d'un tirage à 63 bits sans biais de reste.
            var bits: Long
            var reste: Long
            do {
                bits = hasard.nextLong().ushr(1)
                reste = bits % borne
            } while (bits - reste + (borne - 1) < 0)
            return reste
        }

        fun resultat(): Resultat {
            require(points.isNotEmpty()) { "Le fichier ne contient aucun point." }
            if (total <= LIMITE_POINTS) return Resultat(points, total)
            val indispensables = extremes.filterNotNull().toSet()
            val retenus = ArrayList<DoubleArray>(LIMITE_POINTS)
            retenus.addAll(indispensables)
            for (p in points) {
                if (retenus.size == LIMITE_POINTS) break
                if (p !in indispensables) retenus.add(p)
            }
            return Resultat(retenus, total)
        }
    }
}
