package fr.rtkc.rover

import android.content.Context
import android.os.Build
import java.io.File
import java.io.PrintWriter
import java.io.StringWriter
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Journal des arrêts inattendus : la trace d'une exception non rattrapée est gardée dans le
 * stockage privé de l'application, puis montrée (et partageable) au lancement suivant. Sans
 * cela, un plantage sur le téléphone d'un utilisateur ne laisse rien à corriger. Aucun mot de
 * passe n'y passe : les messages d'erreur de l'application n'en contiennent pas.
 */
object Crash {
    private const val FILE = "dernier-arret.txt"

    private class Recorder(
        private val dir: File,
        private val next: Thread.UncaughtExceptionHandler?,
    ) : Thread.UncaughtExceptionHandler {
        override fun uncaughtException(t: Thread, e: Throwable) {
            try {
                val sw = StringWriter()
                e.printStackTrace(PrintWriter(sw))
                val at = SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.FRANCE).format(Date())
                File(dir, FILE).writeText(
                    "Rover de RTK Community — arrêt du $at\n" +
                        "Téléphone : ${Build.MANUFACTURER} ${Build.MODEL}, Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})\n" +
                        "Fil : ${t.name}\n\n$sw",
                )
            } catch (_: Throwable) {
            }
            next?.uncaughtException(t, e)
        }
    }

    /** À appeler au démarrage de l'activité et du service (sans effet la seconde fois). */
    fun install(ctx: Context) {
        val current = Thread.getDefaultUncaughtExceptionHandler()
        if (current is Recorder) return
        Thread.setDefaultUncaughtExceptionHandler(Recorder(ctx.applicationContext.filesDir, current))
    }

    /** Trace du dernier arrêt inattendu, rendue une seule fois. */
    fun take(ctx: Context): String? {
        val f = File(ctx.filesDir, FILE)
        if (!f.exists()) return null
        return try {
            f.readText()
        } catch (_: Exception) {
            null
        } finally {
            f.delete()
        }
    }
}
