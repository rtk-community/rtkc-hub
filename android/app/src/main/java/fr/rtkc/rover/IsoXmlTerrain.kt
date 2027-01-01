// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import java.io.ByteArrayOutputStream
import java.io.InputStream
import java.io.StringReader
import java.nio.ByteBuffer
import java.util.Locale
import java.util.UUID
import javax.xml.parsers.SAXParserFactory
import kotlin.math.roundToLong
import org.xml.sax.Attributes
import org.xml.sax.InputSource
import org.xml.sax.helpers.DefaultHandler

/** ISOXML 4, contours simples de parcelles uniquement. Aucune opération agricole embarquée. */
internal object IsoXmlTerrain {
    private const val TAILLE_MAX = 4 * 1024 * 1024
    private const val SOMMETS_MAX = 4000
    private const val PARCELLES_MAX = 500

    fun ecrire(liste: List<ParcelleTerrain>, inverse: (PointPlan) -> Pair<Double, Double>): String {
        require(liste.size in 1..PARCELLES_MAX) { "Choisissez entre 1 et 500 parcelles." }
        val xml = StringBuilder("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n")
        xml.append("<ISO11783_TaskData VersionMajor=\"4\" VersionMinor=\"3\" ")
            .append("ManagementSoftwareManufacturer=\"RTK Community\" ManagementSoftwareVersion=\"1\" DataTransferOrigin=\"1\">\n")
        liste.forEachIndexed { index, p ->
            require(p.nature == "Parcelle") { "L’export ISOXML est réservé aux parcelles." }
            require(p.nom.isNotBlank() && p.nom.length <= 32 && p.nom.none { it < ' ' }) {
                "Pour ISOXML, indiquez un nom de parcelle de 1 à 32 caractères."
            }
            require(p.points.size <= SOMMETS_MAX) { "Contour trop détaillé pour cet échange." }
            val aire = p.aireM2.roundToLong()
            require(aire in 1L..4294967294L) { "Surface hors plage pour ce profil ISOXML." }
            val nom = p.nom.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;").replace("\"", "&quot;")
            xml.append("  <PFD A=\"PFD${index + 1}\" C=\"$nom\" D=\"$aire\">\n    <PLN A=\"1\"><LSG A=\"1\">\n")
            for (pt in p.points + p.points.first()) {
                val (lat, lon) = inverse(pt)
                require(lat in -90.0..90.0 && lon in -180.0..180.0)
                xml.append(String.format(Locale.ROOT, "      <PNT A=\"2\" C=\"%.9f\" D=\"%.9f\"/>\n", lat, lon))
            }
            xml.append("    </LSG></PLN>\n  </PFD>\n")
            require(xml.length <= TAILLE_MAX) { "Lot ISOXML trop grand. Exportez moins de parcelles." }
        }
        xml.append("</ISO11783_TaskData>\n")
        return xml.toString().also { require(it.toByteArray().size <= TAILLE_MAX) { "Lot ISOXML trop grand." } }
    }

    /** Fichier autonome, positions en ligne. Refus des trous et contours multiples sans import partiel. */
    fun lire(entree: InputStream, projeter: (Double, Double) -> PointPlan): List<ParcelleTerrain> {
        val tampon = ByteArray(8192)
        val octets = ByteArrayOutputStream()
        while (true) {
            val n = entree.read(tampon)
            if (n < 0) break
            require(octets.size() + n <= TAILLE_MAX) { "TASKDATA.XML dépasse 4 Mio." }
            octets.write(tampon, 0, n)
        }
        val texte = Charsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(octets.toByteArray())).toString().removePrefix("\uFEFF")
        require("<!DOCTYPE" !in texte && "<!ENTITY" !in texte) { "XML autonome sans DTD requis." }
        val champs = mutableListOf<ParcelleTerrain>()
        val identifiants = mutableSetOf<String>()
        val chemin = mutableListOf<String>()
        val contour = mutableListOf<PointPlan>()
        var nom = ""
        var limite = false
        var anneau = false
        val lecteur = object : DefaultHandler() {
            override fun resolveEntity(publicId: String?, systemId: String?) = error("Référence externe interdite.")

            override fun startElement(uri: String, local: String, balise: String, a: Attributes) {
                val parent = chemin.lastOrNull()
                require(chemin.size < 32)
                chemin.add(balise)
                when {
                    parent == null -> require(balise == "ISO11783_TaskData" && a.getValue("VersionMajor") == "4") {
                        "Fichier TASKDATA.XML version 4 attendu."
                    }
                    balise == "XFR" -> error("Fichiers ISOXML externes non pris en charge.")
                    balise == "PFD" -> {
                        require(parent == "ISO11783_TaskData" && champs.size < PARCELLES_MAX)
                        val id = a.getValue("A").orEmpty()
                        require(id.isNotBlank() && identifiants.add(id)) { "Identifiant de parcelle absent ou en double." }
                        nom = a.getValue("C").orEmpty().trim()
                        require(nom.length in 1..32) { "Nom de parcelle absent ou trop long." }
                        contour.clear()
                        limite = false
                        anneau = false
                    }
                    balise == "PLN" && parent == "PFD" -> {
                        require(!limite && a.getValue("A") == "1") { "Un seul polygone de limite par parcelle est accepté." }
                        limite = true
                    }
                    balise == "LSG" && chemin.size == 4 && parent == "PLN" && chemin[1] == "PFD" -> {
                        require(!anneau && a.getValue("A") == "1") { "Contour intérieur ou multiple non pris en charge." }
                        anneau = true
                    }
                    chemin.size == 5 && chemin[1] == "PFD" && chemin[2] == "PLN" && parent == "LSG" -> {
                        require(balise == "PNT" && contour.size <= SOMMETS_MAX) { "Sommets externes ou trop nombreux." }
                        val lat = a.getValue("C")?.toDoubleOrNull() ?: error("Latitude manquante.")
                        val lon = a.getValue("D")?.toDoubleOrNull() ?: error("Longitude manquante.")
                        require(lat in -90.0..90.0 && lon in -180.0..180.0)
                        contour += projeter(lat, lon)
                    }
                }
            }

            override fun endElement(uri: String, local: String, balise: String) {
                if (balise == "PFD") {
                    require(limite && anneau && contour.size >= 4 && contour.first() == contour.last()) {
                        "Contour de parcelle fermé avec points intégrés attendu."
                    }
                    champs += ParcelleTerrain(UUID.randomUUID().toString(), nom, "Parcelle",
                        DecoupeParcelle.normaliser(contour))
                }
                chemin.removeAt(chemin.lastIndex)
            }
        }
        val parser = SAXParserFactory.newInstance().newSAXParser()
        parser.parse(InputSource(StringReader(texte)), lecteur)
        require(champs.isNotEmpty()) { "Aucune limite de parcelle trouvée." }
        return champs
    }
}
