package fr.rtkc.rover

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import org.json.JSONObject
import java.io.IOException
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Service de premier plan : tient la liaison avec le récepteur (reprise automatique), le cœur du
 * rover (corrections NTRIP, NMEA redistribué) et la position fictive, écran éteint compris.
 */
class RoverService : Service() {
    /** État vu par l'interface (lu chaque seconde). */
    data class Snapshot(
        val running: Boolean = false,
        val link: String = "arrêtée",
        val mock: String = "",
        val status: JSONObject? = null,
        val position: JSONObject? = null,
        val log: List<String> = emptyList(),
        val casterActif: Caster? = null,
    )

    companion object {
        const val ACTION_START = "fr.rtkc.rover.START"
        const val ACTION_STOP = "fr.rtkc.rover.STOP"
        const val ACTION_RECONNECT = "fr.rtkc.rover.RECONNECT"
        private const val CHANNEL = "rover"
        private const val NOTIF_ID = 1

        @Volatile var snapshot = Snapshot()
            private set
        private val logLines = ArrayDeque<String>()
        /** Session enregistrée pour le diagnostic (récepteur, état, journal), pendant la marche. */
        @Volatile private var sessionLog: SessionLog? = null

        @Synchronized fun log(msg: String) {
            val t = SimpleDateFormat("HH:mm:ss", Locale.FRANCE).format(Date())
            logLines.addFirst("$t  $msg")
            while (logLines.size > 40) logLines.removeLast()
            snapshot = snapshot.copy(log = logLines.toList())
            sessionLog?.note(msg)
        }

        @Synchronized private fun update(f: (Snapshot) -> Snapshot) {
            snapshot = f(snapshot)
        }

        fun send(ctx: Context, action: String) {
            val i = Intent(ctx, RoverService::class.java).setAction(action)
            if (action == ACTION_START && Build.VERSION.SDK_INT >= 26) ctx.startForegroundService(i) else ctx.startService(i)
        }
    }

    @Volatile private var core = 0L
    @Volatile private var running = false
    @Volatile private var link: ReceiverLink? = null
    private var reader: Thread? = null
    private var writer: Thread? = null
    private var ticker: Thread? = null
    private var mock: MockLocation? = null
    /** Le processeur reste éveillé écran éteint : lecture du récepteur et corrections continues. */
    private var wake: PowerManager.WakeLock? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        Crash.install(this)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_START -> startAll()
            ACTION_STOP -> stopAll()
            ACTION_RECONNECT -> {
                log("tout reconnecter")
                if (running) {
                    link?.close()
                    reader?.interrupt()
                } else {
                    startAll()
                }
            }
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        stopAll()
        super.onDestroy()
    }

    private fun notification(text: String): Notification {
        val nm = getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
        if (Build.VERSION.SDK_INT >= 26 && nm.getNotificationChannel(CHANNEL) == null) {
            nm.createNotificationChannel(NotificationChannel(CHANNEL, "Rover", NotificationManager.IMPORTANCE_LOW))
        }
        val open = PendingIntent.getActivity(
            this, 0, Intent(this, MainActivity::class.java),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
        )
        val b = if (Build.VERSION.SDK_INT >= 26) Notification.Builder(this, CHANNEL) else @Suppress("DEPRECATION") Notification.Builder(this)
        return b.setContentTitle("Rover de RTK Community")
            .setContentText(text)
            .setSmallIcon(android.R.drawable.ic_menu_mylocation)
            .setOngoing(true)
            .setContentIntent(open)
            .build()
    }

    @Synchronized private fun startAll() {
        val n = notification("démarrage…")
        if (Build.VERSION.SDK_INT >= 29) {
            startForeground(NOTIF_ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE)
        } else {
            startForeground(NOTIF_ID, n)
        }
        if (running) return
        sessionLog = SessionLog.start(this)
        val prefs = Prefs(this)
        val caster = prefs.casterSelectionne()
        val (config, secrets) = prefs.coreConfig(filesDir, caster)
        val h = try {
            Core.nativeStart(config, filesDir.absolutePath)
        } catch (e: Throwable) {
            // Bibliothèque du cœur absente ou illisible sur ce téléphone : message, pas d'arrêt.
            log("cœur du rover indisponible : ${e.message ?: e.javaClass.simpleName}")
            0L
        } finally {
            // Le cœur a lu les mots de passe au démarrage : les fichiers n'ont plus à exister.
            for (f in secrets) f.delete()
        }
        if (h == 0L) {
            val why = try { Core.nativeLastError() } catch (_: Throwable) { null }
            if (why != null) log("démarrage refusé : $why")
            sessionLog?.close()
            sessionLog = null
            stopForegroundCompat()
            stopSelf()
            return
        }
        core = h
        running = true
        wake = (getSystemService(Context.POWER_SERVICE) as PowerManager)
            .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "RtkcRover:liaison")
            .also { it.acquire() }
        update { it.copy(running = true, link = "ouverture…", casterActif = caster) }
        log("rover démarré")
        if (prefs.mock) {
            val m = MockLocation(this)
            val err = m.start()
            mock = if (err == null) m else null
            update { it.copy(mock = err ?: "active") }
            if (err != null) log("position fictive : $err")
        } else {
            update { it.copy(mock = "") }
        }
        reader = Thread({ linkLoop(prefs) }, "rover-liaison").also { it.start() }
        writer = Thread({ writerLoop() }, "rover-corrections").also { it.start() }
        ticker = Thread({ tickLoop(prefs) }, "rover-etat").also { it.start() }
    }

    /** Ouvre la liaison, passe ses octets au cœur ; reprise bornée à 30 s après une coupure. */
    private fun linkLoop(prefs: Prefs) {
        var attempt = 0
        val buf = ByteArray(4096)
        while (running) {
            var l: ReceiverLink? = null
            try {
                l = Links.open(this, prefs)
                link = l
                if (!Core.nativeAttach(core)) throw IOException(Core.nativeLastError() ?: "cœur indisponible")
                attempt = 0
                update { it.copy(link = "reliée : ${l.label}") }
                log("récepteur relié : ${l.label}")
                while (running) {
                    val n = l.read(buf)
                    if (n < 0) throw IOException("liaison fermée")
                    if (n > 0) {
                        Core.nativeFeed(core, buf, n)
                        sessionLog?.receiver(buf, n)
                    }
                }
            } catch (e: Exception) {
                if (!running) break
                update { it.copy(link = "perdue : ${e.message}") }
                log("récepteur : ${e.message}")
            } finally {
                link = null
                l?.close()
                if (core != 0L) Core.nativeDetach(core)
            }
            val wait = minOf(30, 2 + 2 * attempt++)
            update { it.copy(link = it.link + " ; reprise dans $wait s") }
            try {
                Thread.sleep(wait * 1000L)
            } catch (_: InterruptedException) {
                attempt = 0
            }
        }
    }

    /** Corrections du cœur vers le récepteur. */
    private fun writerLoop() {
        while (running) {
            val h = core
            if (h == 0L) break
            val b = Core.nativeDrain(h, 250) ?: continue
            val l = link ?: continue
            try {
                l.write(b)
            } catch (e: Exception) {
                // Toute erreur d'écriture ferme la liaison (reprise par le fil de lecture), sans
                // jamais arrêter l'application.
                log("écriture vers le récepteur : ${e.message ?: e.javaClass.simpleName}")
                l.close()
            }
        }
    }

    /** Chaque seconde : état, position fictive, notification. */
    private fun tickLoop(prefs: Prefs) {
        var lastText = ""
        val hi = prefs.instrumentHeight
        var reported = false
        while (running) {
            val h = core
            if (h == 0L) break
            try {
                val status = Core.nativeStatus(h)?.let { runCatching { JSONObject(it) }.getOrNull() }
                val position = Core.nativePosition(h)?.let { runCatching { JSONObject(it) }.getOrNull() }
                if (position != null) mock?.publish(position, hi)
                update { it.copy(status = status, position = position) }
                sessionLog?.tick(snapshot.link, position)
                val text = summary(position)
                if (text != lastText) {
                    lastText = text
                    (getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager).notify(NOTIF_ID, notification(text))
                }
            } catch (e: Exception) {
                if (!reported) log("état : ${e.message ?: e.javaClass.simpleName}")
                reported = true
            }
            try {
                Thread.sleep(1000)
            } catch (_: InterruptedException) {
                break
            }
        }
    }

    private fun summary(p: JSONObject?): String {
        val fix = p?.optJSONObject("fix") ?: return snapshot.link
        val q = if (p.optBoolean("stale", true)) "Pas de position" else Quality.label(fix.optString("quality"))
        val c = p.optJSONObject("corrections")
        return "$q · ${fix.optInt("satellites_used")} sat · corrections ${c?.optString("state") ?: "—"}"
    }

    @Synchronized private fun stopAll() {
        if (running) {
            running = false
            link?.close()
            for (t in listOf(reader, writer, ticker)) {
                t?.interrupt()
                try { t?.join(3000) } catch (_: InterruptedException) { }
            }
            reader = null
            writer = null
            ticker = null
            mock?.stop()
            mock = null
            wake?.let { if (it.isHeld) it.release() }
            wake = null
            val h = core
            core = 0L
            if (h != 0L) Core.nativeStop(h)
            log("rover arrêté")
            sessionLog?.close()
            sessionLog = null
        }
        update { it.copy(running = false, link = "arrêtée", status = null, position = null, mock = "", casterActif = null) }
        stopForegroundCompat()
        stopSelf()
    }

    private fun stopForegroundCompat() {
        if (Build.VERSION.SDK_INT >= 24) stopForeground(STOP_FOREGROUND_REMOVE) else @Suppress("DEPRECATION") stopForeground(true)
    }
}

/** Qualité de la solution en clair (valeurs de `rover-core`). */
object Quality {
    fun label(q: String): String = when (q) {
        "fixed" -> "RTK fixe"
        "float" -> "RTK flottant"
        "dgnss" -> "différentielle"
        "autonomous" -> "autonome"
        "dead_reckoning" -> "estimée"
        "none", "" -> "pas de position"
        else -> q
    }
}
