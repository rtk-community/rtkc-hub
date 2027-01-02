// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.ImageDecoder
import android.os.Build
import org.json.JSONObject
import java.io.ByteArrayOutputStream
import java.io.InputStream
import java.nio.ByteBuffer
import java.util.UUID
import kotlin.io.encoding.Base64

internal object PhotoReleve {
    const val LIMITE_SOURCE = 12 * 1024 * 1024
    const val LIMITE_PHOTO = 1024 * 1024
    const val LIMITE_OBJET = 4 * LIMITE_PHOTO
    private const val DIMENSION_MAX = 1600

    /** Préserve le parcours et l'association au champ gérés par le GeoPackage. */
    fun attribut(octets: ByteArray): JSONObject {
        require(octets.size in 1..LIMITE_PHOTO) { "Taille de photo invalide" }
        return JSONObject().put("nom", UUID.randomUUID().toString().replace("-", "") + ".jpg")
            .put("contenu_base64", Base64.encode(octets))
    }

    fun lire(source: InputStream, limite: Int = LIMITE_SOURCE): ByteArray {
        val sortie = ByteArrayOutputStream()
        val bloc = ByteArray(8192)
        while (true) {
            val n = source.read(bloc, 0, minOf(bloc.size, limite - sortie.size() + 1))
            if (n < 0) break
            require(n > 0) { "Lecture de la photo interrompue" }
            require(n <= limite - sortie.size()) { "La photo dépasse la taille maximale" }
            sortie.write(bloc, 0, n)
        }
        require(sortie.size() > 0) { "Le fichier est vide" }
        return sortie.toByteArray()
    }

    fun facteur(width: Int, height: Int): Int {
        require(width > 0 && height > 0) { "Image illisible" }
        var facteur = 1
        val max = maxOf(width, height)
        while ((max.toLong() + facteur - 1) / facteur > DIMENSION_MAX) facteur *= 2
        return facteur
    }

    /** Décode autour de la taille d'écran et tient compte de l'orientation à partir d'Android 9. */
    fun image(octets: ByteArray): Bitmap {
        if (Build.VERSION.SDK_INT >= 28) {
            return ImageDecoder.decodeBitmap(ImageDecoder.createSource(ByteBuffer.wrap(octets))) { d, info, _ ->
                d.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
                d.setTargetSampleSize(facteur(info.size.width, info.size.height))
            }
        }
        val options = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(octets, 0, octets.size, options)
        options.inSampleSize = facteur(options.outWidth, options.outHeight)
        options.inJustDecodeBounds = false
        return requireNotNull(BitmapFactory.decodeByteArray(octets, 0, octets.size, options)) { "Image illisible" }
    }

    /** Normalise la photo et retire les métadonnées du fichier source. */
    fun jpeg(image: Bitmap): ByteArray {
        val sortie = ByteArrayOutputStream()
        for (qualite in listOf(85, 65)) {
            sortie.reset()
            check(image.compress(Bitmap.CompressFormat.JPEG, qualite, sortie)) { "Image illisible" }
            if (sortie.size() in 1..LIMITE_PHOTO) return sortie.toByteArray()
        }
        throw IllegalArgumentException("La photo reste trop volumineuse après réduction")
    }
}
