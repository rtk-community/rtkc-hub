package fr.rtkc.rover

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Rect
import android.graphics.RectF
import android.text.Layout
import android.text.StaticLayout
import android.text.TextPaint
import android.util.LruCache
import android.view.GestureDetector
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import android.view.View
import java.io.File
import java.net.HttpURLConnection
import java.net.URL
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Executors
import kotlin.math.PI
import kotlin.math.atan
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.ln
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.sinh
import kotlin.math.tan

/**
 * Carte à tuiles, sans bibliothèque : fonds de la Géoplateforme de l'IGN (plan, photographies
 * aériennes, cadastre en surimpression) et OpenStreetMap, en Web Mercator. Tuiles gardées en
 * mémoire et sur le disque (cache de l'application) : une zone vue reste visible hors ligne.
 * Position avec sa précision, objets relevés, sommets en cours, cible d'implantation.
 *
 * Gestes : glisser, pincer, toucher deux fois (zoom), appui long (point choisi, [onLongPress]).
 * Glisser arrête le suivi de la position ; [follow] le reprend.
 */
class TileMap(ctx: Context) : View(ctx) {
    /** Fond de carte : adresse d'une tuile, zoom maximal servi, mention obligatoire. */
    enum class Source(val label: String, val maxZoom: Int, val credit: String, private val url: String) {
        PLAN(
            "Plan IGN", 19, "© IGN Géoplateforme",
            "https://data.geopf.fr/wmts?SERVICE=WMTS&REQUEST=GetTile&VERSION=1.0.0&TILEMATRIXSET=PM" +
                "&LAYER=GEOGRAPHICALGRIDSYSTEMS.PLANIGNV2&STYLE=normal&FORMAT=image/png&TILEMATRIX={z}&TILECOL={x}&TILEROW={y}",
        ),
        ORTHO(
            "Ortho IGN actuelle", 20, "© IGN Géoplateforme",
            "https://data.geopf.fr/wmts?SERVICE=WMTS&REQUEST=GetTile&VERSION=1.0.0&TILEMATRIXSET=PM" +
                "&LAYER=ORTHOIMAGERY.ORTHOPHOTOS&STYLE=normal&FORMAT=image/jpeg&TILEMATRIX={z}&TILECOL={x}&TILEROW={y}",
        ),
        ORTHO_1950(
            "Ortho IGN 1950–1965", 18, "© IGN Géoplateforme",
            "https://data.geopf.fr/wmts?SERVICE=WMTS&REQUEST=GetTile&VERSION=1.0.0&TILEMATRIXSET=PM_0_18" +
                "&LAYER=ORTHOIMAGERY.ORTHOPHOTOS.1950-1965&STYLE=normal&FORMAT=image/png&TILEMATRIX={z}&TILECOL={x}&TILEROW={y}",
        ),
        ORTHO_1965(
            "Ortho IGN 1965–1980", 18, "© IGN Géoplateforme",
            "https://data.geopf.fr/wmts?SERVICE=WMTS&REQUEST=GetTile&VERSION=1.0.0&TILEMATRIXSET=PM_3_18" +
                "&LAYER=ORTHOIMAGERY.ORTHOPHOTOS.1965-1980&STYLE=BDORTHOHISTORIQUE&FORMAT=image/png&TILEMATRIX={z}&TILECOL={x}&TILEROW={y}",
        ),
        OSM("OpenStreetMap", 19, "© contributeurs OpenStreetMap", "https://tile.openstreetmap.org/{z}/{x}/{y}.png"),
        CADASTRE(
            "Cadastre", 20, "Cadastre PCI © DGFiP · IGN",
            "https://data.geopf.fr/wmts?SERVICE=WMTS&REQUEST=GetTile&VERSION=1.0.0&TILEMATRIXSET=PM" +
                "&LAYER=CADASTRALPARCELS.PARCELLAIRE_EXPRESS&STYLE=PCI%20vecteur&FORMAT=image/png&TILEMATRIX={z}&TILECOL={x}&TILEROW={y}",
        );

        companion object {
            val fonds = entries.filter { it != CADASTRE }
        }

        fun tile(z: Int, x: Int, y: Int) = url.replace("{z}", z.toString()).replace("{x}", x.toString()).replace("{y}", y.toString())
    }

    /** Objet à dessiner : point, ligne ou surface, coordonnées (lat, lon). */
    data class Objet(val couche: String, val fid: Long)
    data class Shape(
        val objet: Objet,
        val kind: String,
        val pts: List<DoubleArray>,
        val label: String,
        val color: Int,
    )

    var base: Source = Source.PLAN
        set(v) { field = v; invalidate() }
    var cadastre = false
        set(v) { field = v; invalidate() }
    var reseaux: Set<ReseauCarte> = emptySet()
        set(v) {
            if (v == field) return
            field = v.toSet()
            changerDemandeReseaux(null)
            invalidate()
        }
    var couchesMasquees: Set<String> = emptySet()
        set(v) {
            if (v == field) return
            field = v.toSet()
            actualiserFormesVisibles()
        }
    @Volatile internal var horsLigne = false
        set(v) {
            if (v == field) return
            field = v
            if (v) {
                changerDemandeReseaux(null)
                annulerConnexions()
            }
            invalidate()
        }
    internal var fondLocal: MbTiles? = null
        private set
    var onLongPress: ((Double, Double) -> Unit)? = null
    var onSelection: ((List<Objet>) -> Unit)? = null

    private var lat = 46.6
    private var lon = 2.4
    private var zoom = 6.0
    private var following = true
    private var pos: DoubleArray? = null
    private var accuracy = 0.0
    private var posColor = Color.GRAY
    private var shapes: List<Shape> = emptyList()
    private var formesVisibles: List<Shape> = emptyList()
    private var draft: List<DoubleArray> = emptyList()
    private var draftKind = "ligne"
    private var target: DoubleArray? = null

    private val density = resources.displayMetrics.density
    /** Taille d'une tuile à l'écran au zoom entier : lisible sur les écrans denses. */
    private val tileBase = 256f * max(1f, density / 2f)
    private val mem = object : LruCache<String, Bitmap>(24 * 1024 * 1024) {
        override fun sizeOf(key: String, value: Bitmap) = value.allocationByteCount
    }
    private val absentes = LruCache<String, Boolean>(512)
    private val pending = ConcurrentHashMap<String, Long>()
    private val failed = LruCache<String, Long>(512)
    private var pool = Executors.newFixedThreadPool(4)
    private var fluxReseaux = Executors.newSingleThreadExecutor()
    private val connexions = ConcurrentHashMap.newKeySet<HttpURLConnection>()
    @Volatile private var attachee = false

    private data class DemandeReseaux(val tuiles: ReseauxCarte.Tuiles, val couches: Set<ReseauCarte>)
    @Volatile private var demandeReseaux: DemandeReseaux? = null
    private val cacheReseaux = LruCache<ReseauxCarte.Tuiles, Map<ReseauCarte, ReseauxCarte.Traits>>(6)
    private var echecsReseaux: Set<ReseauCarte> = emptySet()
    private var chargementReseaux = false
    private val actualiserReseaux = Runnable { chargerReseaux() }
    private val cacheDir = File(ctx.cacheDir, "tuiles")
    private val userAgent = "RtkcRover/0.1 (Android; https://github.com/rtk-community/rtkc-hub)"

    private val tilePaint = Paint(Paint.FILTER_BITMAP_FLAG)
    private val line = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = 3 * density }
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { textSize = 12 * density; color = Color.BLACK }
    private val halo = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = 12 * density; color = Color.WHITE; style = Paint.Style.STROKE; strokeWidth = 3 * density
    }

    // ------------------------------------------------------------------ état

    internal fun montrerFondLocal(fond: MbTiles?) {
        fondLocal = fond
        if (fond != null) {
            following = false
            lat = fond.vue.lat
            lon = fond.vue.lon
            zoom = fond.vue.zoom
        }
        invalidate()
    }

    fun setPosition(la: Double?, lo: Double?, acc: Double, color: Int) {
        pos = if (la == null || lo == null) null else doubleArrayOf(la, lo)
        accuracy = acc
        posColor = color
        if (following && pos != null) {
            lat = la!!
            lon = lo!!
            if (zoom < 16) zoom = 18.0
        }
        invalidate()
    }

    fun follow() {
        following = true
        pos?.let { lat = it[0]; lon = it[1]; if (zoom < 16) zoom = 18.0 }
        invalidate()
    }

    fun setShapes(s: List<Shape>) {
        shapes = s
        actualiserFormesVisibles()
    }

    private fun actualiserFormesVisibles() {
        formesVisibles = shapes.filterNot { it.objet.couche in couchesMasquees }
        invalidate()
    }

    fun setDraft(pts: List<DoubleArray>, kind: String) {
        draft = pts
        draftKind = kind
        invalidate()
    }

    fun setTarget(t: DoubleArray?) {
        target = t
        invalidate()
    }

    fun centerOn(la: Double, lo: Double) {
        following = false
        lat = la
        lon = lo
        if (zoom < 17) zoom = 19.0
        invalidate()
    }

    // ------------------------------------------------------------------ projection Web Mercator

    private fun zi() = floor(zoom).toInt().coerceIn(0, 22)
    private fun tilePx() = tileBase * 2.0.pow(zoom - zi()).toFloat()

    /** Position en tuiles au zoom entier `z`. */
    private fun worldX(lo: Double, z: Int) = (lo + 180.0) / 360.0 * (1 shl z)
    private fun worldY(la: Double, z: Int): Double {
        val r = Math.toRadians(la.coerceIn(-85.0, 85.0))
        return (1.0 - ln(tan(r) + 1.0 / cos(r)) / PI) / 2.0 * (1 shl z)
    }

    private fun toScreen(la: Double, lo: Double): FloatArray {
        val z = zi()
        val t = tilePx()
        return floatArrayOf(
            (width / 2f + (worldX(lo, z) - worldX(lon, z)) * t).toFloat(),
            (height / 2f + (worldY(la, z) - worldY(lat, z)) * t).toFloat(),
        )
    }

    private fun fromScreen(x: Float, y: Float): DoubleArray {
        val z = zi()
        val t = tilePx()
        val wx = worldX(lon, z) + (x - width / 2f) / t
        val wy = worldY(lat, z) + (y - height / 2f) / t
        val n = (1 shl z).toDouble()
        val lo = wx / n * 360.0 - 180.0
        val la = Math.toDegrees(atan(sinh(PI * (1 - 2 * wy / n))))
        return doubleArrayOf(la, lo)
    }

    /** Mètres par pixel de l'écran à la latitude du centre. */
    private fun metersPerPx(): Double = cos(Math.toRadians(lat)) * 40_075_016.686 / ((1 shl zi()) * tilePx())

    // ------------------------------------------------------------------ tuiles

    private fun key(s: Source, z: Int, x: Int, y: Int) = "${s.name}/$z/$x/$y"

    private fun tile(s: Source, z: Int, x: Int, y: Int): Bitmap? {
        val k = key(s, z, x, y)
        mem.get(k)?.let { return it }
        val f = File(cacheDir, "$k.img")
        val now = System.currentTimeMillis()
        if (!attachee || pending.size >= 64 || (failed.get(k) ?: 0L) > now - 30_000L ||
            pending.putIfAbsent(k, now) != null
        ) return null
        pool.execute {
            try {
                if (horsLigne) return@execute
                val bmp = if (f.exists()) {
                    BitmapFactory.decodeFile(f.path)
                } else {
                    lireEnLigne(s.tile(z, x, y)) { c ->
                        val bytes = c.inputStream.use(ReseauxCarte::octets)
                        BitmapFactory.decodeByteArray(bytes, 0, bytes.size)?.also {
                            val dossier = requireNotNull(f.parentFile)
                            dossier.mkdirs()
                            val provisoire = File.createTempFile("tuile-", ".tmp", dossier)
                            try {
                                provisoire.writeBytes(bytes)
                                // Une seconde carte peut lire cette tuile pendant sa mise en cache.
                                provisoire.renameTo(f)
                            } finally {
                                provisoire.delete()
                            }
                        }
                    }
                }
                if (bmp != null) mem.put(k, bmp) else if (!horsLigne) failed.put(k, System.currentTimeMillis())
            } catch (_: Exception) {
                if (!horsLigne) failed.put(k, System.currentTimeMillis())
            } finally {
                pending.remove(k)
                postInvalidate()
            }
        }
        return null
    }

    private fun <T> lireEnLigne(
        adresse: String,
        actif: () -> Boolean = { true },
        lire: (HttpURLConnection) -> T,
    ): T? {
        if (horsLigne || !attachee || !actif()) return null
        val connexion = URL(adresse).openConnection() as HttpURLConnection
        connexions.add(connexion)
        try {
            if (horsLigne || !attachee || !actif()) return null
            connexion.connectTimeout = 8_000
            connexion.readTimeout = 12_000
            connexion.instanceFollowRedirects = false
            connexion.setRequestProperty("User-Agent", userAgent)
            val code = connexion.responseCode
            check(code == 200) { "HTTP $code" }
            return lire(connexion)
        } finally {
            connexions.remove(connexion)
            connexion.disconnect()
        }
    }

    private fun annulerConnexions() {
        connexions.toList().forEach { connexion -> runCatching { connexion.disconnect() } }
    }

    private fun cleLocale(fond: MbTiles, z: Int, x: Int, y: Int) = "local/${fond.cle}/$z/$x/$y"

    private fun tuileLocale(fond: MbTiles, z: Int, x: Int, y: Int): Bitmap? {
        val k = cleLocale(fond, z, x, y)
        mem.get(k)?.let { return it }
        if (!attachee || absentes.get(k) == true || pending.size >= 64 || pending.putIfAbsent(k, 0) != null) return null
        pool.execute {
            try {
                val bmp = fond.bitmap(z, x, y)
                if (bmp == null) absentes.put(k, true) else mem.put(k, bmp)
            } catch (_: Exception) {
                absentes.put(k, true)
            } finally {
                pending.remove(k)
                postInvalidate()
            }
        }
        return null
    }

    private fun drawTiles(c: Canvas, s: Source) = drawTiles(
        c, s.maxZoom, { z, x, y -> tile(s, z, x, y) },
        if (s == Source.CADASTRE) null else { z, x, y -> mem.get(key(s, z, x, y)) },
    )

    private fun drawTiles(
        c: Canvas,
        maxZoom: Int,
        tileAt: (Int, Int, Int) -> Bitmap?,
        parentAt: ((Int, Int, Int) -> Bitmap?)?,
    ) {
        val z = zi()
        val zs = min(z, maxZoom)
        val t = tilePx()
        // Au-delà du zoom servi, la tuile du zoom maximal est agrandie.
        val k = 1 shl (z - zs)
        val ts = t * k
        val cx = worldX(lon, zs)
        val cy = worldY(lat, zs)
        val x0 = floor(cx - width / 2f / ts).toInt()
        val x1 = floor(cx + width / 2f / ts).toInt()
        val y0 = floor(cy - height / 2f / ts).toInt()
        val y1 = floor(cy + height / 2f / ts).toInt()
        val n = 1 shl zs
        val dst = RectF()
        for (ty in y0..y1) {
            if (ty < 0 || ty >= n) continue
            for (tx in x0..x1) {
                val wx = ((tx % n) + n) % n
                val left = (width / 2f + (tx - cx) * ts).toFloat()
                val top = (height / 2f + (ty - cy) * ts).toFloat()
                dst.set(left, top, left + ts, top + ts)
                val b = tileAt(zs, wx, ty)
                if (b != null) {
                    c.drawBitmap(b, null as Rect?, dst, tilePaint)
                } else if (zs > 0) {
                    // La tuile parente agrandie peut patienter dans le cache mémoire.
                    val p = parentAt?.invoke(zs - 1, wx / 2, ty / 2)
                    if (p != null) {
                        val w = p.width / 2
                        val h = p.height / 2
                        val src = Rect((wx % 2) * w, (ty % 2) * h, (wx % 2) * w + w, (ty % 2) * h + h)
                        c.drawBitmap(p, src, dst, tilePaint)
                    }
                }
            }
        }
    }

    // ------------------------------------------------------------------ superpositions BD TOPO

    private fun demandeCourante(): DemandeReseaux? {
        if (horsLigne || !attachee || reseaux.isEmpty() || zi() < ReseauxCarte.ZOOM_MIN) return null
        val z = min(zi(), ReseauxCarte.ZOOM_EMPRISE_MAX)
        val t = tilePx() * (1 shl (zi() - z))
        val x = worldX(lon, z)
        val y = worldY(lat, z)
        val tuiles = ReseauxCarte.tuiles(
            z, floor(x - width / 2f / t).toInt(), floor(y - height / 2f / t).toInt(),
            kotlin.math.ceil(x + width / 2f / t).toInt(), kotlin.math.ceil(y + height / 2f / t).toInt(),
        ) ?: return null
        return DemandeReseaux(tuiles, reseaux)
    }

    private fun changerDemandeReseaux(demande: DemandeReseaux?) {
        if (demande == demandeReseaux) return
        demandeReseaux = demande
        echecsReseaux = emptySet()
        removeCallbacks(actualiserReseaux)
        if (demande != null) postDelayed(actualiserReseaux, 450)
    }

    private fun chargerReseaux() {
        val demande = demandeReseaux ?: return
        if (horsLigne || !attachee || chargementReseaux) return
        val existants = cacheReseaux.get(demande.tuiles).orEmpty()
        val manquants = demande.couches - existants.keys
        if (manquants.isEmpty()) return
        chargementReseaux = true
        val flux = fluxReseaux
        flux.execute {
            val recus = mutableMapOf<ReseauCarte, ReseauxCarte.Traits>()
            val echecs = mutableSetOf<ReseauCarte>()
            for (reseau in manquants) {
                try {
                    lireEnLigne(demande.tuiles.url(reseau), actif = { demandeReseaux == demande }) { c ->
                        c.inputStream.use(ReseauxCarte::lire)
                    }?.let { recus[reseau] = it }
                } catch (_: Exception) {
                    echecs += reseau
                }
            }
            post {
                if (!attachee || flux != fluxReseaux) return@post
                chargementReseaux = false
                if (horsLigne) return@post
                if (recus.isNotEmpty()) cacheReseaux.put(demande.tuiles, existants + recus)
                if (demandeReseaux == demande) echecsReseaux = echecs
                if (demandeReseaux != null && (demandeReseaux != demande || manquants.any { it !in recus && it !in echecs })) {
                    removeCallbacks(actualiserReseaux)
                    postDelayed(actualiserReseaux, 450)
                }
                invalidate()
            }
        }
    }

    private fun dessinerReseaux(c: Canvas): String? {
        val demande = demandeCourante()
        changerDemandeReseaux(demande)
        if (horsLigne || reseaux.isEmpty()) return null
        if (demande == null) return "Zoomez pour afficher les réseaux"
        val recus = cacheReseaux.get(demande.tuiles).orEmpty()
        val z = zi()
        val t = tilePx()
        val ox = width / 2.0 - worldX(lon, z) * t
        val oy = height / 2.0 - worldY(lat, z) * t
        val trait = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeCap = Paint.Cap.ROUND
            strokeJoin = Paint.Join.ROUND
        }
        for (reseau in demande.couches) {
            val traces = recus[reseau] ?: continue
            val couleur = when (reseau) {
                ReseauCarte.EAU -> Color.rgb(0, 100, 190)
                ReseauCarte.ELECTRICITE -> Color.rgb(180, 90, 25)
            }
            val path = Path()
            for (points in traces.lignes) {
                for ((i, point) in points.withIndex()) {
                    val x = (ox + worldX(point[1], z) * t).toFloat()
                    val y = (oy + worldY(point[0], z) * t).toFloat()
                    if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
                }
            }
            if (reseau == ReseauCarte.ELECTRICITE) {
                trait.pathEffect = android.graphics.DashPathEffect(floatArrayOf(6 * density, 4 * density), 0f)
            }
            trait.color = Color.WHITE
            trait.strokeWidth = 4 * density
            c.drawPath(path, trait)
            trait.color = couleur
            trait.strokeWidth = 2 * density
            c.drawPath(path, trait)
            trait.pathEffect = null
        }
        return when {
            echecsReseaux.isNotEmpty() -> "Réseau indisponible sur cette zone"
            demande.couches.any { recus[it]?.tronque == true } -> "Réseaux partiels · zoomez davantage"
            demande.couches.any { it !in recus } -> "Chargement des réseaux…"
            else -> null
        }
    }

    private val creditPaint = TextPaint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.rgb(23, 31, 33)
        textSize = android.util.TypedValue.applyDimension(android.util.TypedValue.COMPLEX_UNIT_SP, 11f, resources.displayMetrics)
    }
    private var texteCredit = ""
    private var dispositionCredit: StaticLayout? = null

    private fun dessinerCredit(c: Canvas, credit: String): Float {
        val largeur = (width - 16 * density).toInt().coerceAtLeast(1)
        if (credit != texteCredit || dispositionCredit?.width != largeur) {
            texteCredit = credit
            dispositionCredit = StaticLayout.Builder.obtain(credit, 0, credit.length, creditPaint, largeur)
                .setAlignment(Layout.Alignment.ALIGN_OPPOSITE)
                .setIncludePad(false)
                .build()
        }
        val disposition = checkNotNull(dispositionCredit)
        val haut = height - disposition.height - 4 * density
        fill.color = Color.argb(230, 255, 255, 255)
        c.drawRect(0f, haut - 4 * density, width.toFloat(), height.toFloat(), fill)
        c.save()
        c.translate(8 * density, haut)
        disposition.draw(c)
        c.restore()
        return disposition.height + 8 * density
    }

    // ------------------------------------------------------------------ dessin

    override fun onDraw(c: Canvas) {
        c.drawColor(Color.rgb(236, 234, 228))
        val local = fondLocal
        if (horsLigne) {
            if (local != null && zi() >= local.minZoom) drawTiles(
                c, local.maxZoom, { z, x, y -> tuileLocale(local, z, x, y) },
                { z, x, y -> mem.get(cleLocale(local, z, x, y)) },
            )
        } else {
            drawTiles(c, base)
            if (cadastre) drawTiles(c, Source.CADASTRE)
        }
        val etatReseaux = dessinerReseaux(c)
        for (s in formesVisibles) drawShape(c, s.kind, s.pts, s.color, s.label)
        if (draft.isNotEmpty()) drawShape(c, draftKind, draft, Color.rgb(230, 120, 0), "")
        val p = pos
        val t = target
        if (p != null && t != null) {
            val a = toScreen(p[0], p[1])
            val b = toScreen(t[0], t[1])
            line.color = Color.rgb(20, 20, 20)
            line.pathEffect = android.graphics.DashPathEffect(floatArrayOf(10 * density, 6 * density), 0f)
            c.drawLine(a[0], a[1], b[0], b[1], line)
            line.pathEffect = null
        }
        if (t != null) {
            val b = toScreen(t[0], t[1])
            line.color = Color.rgb(200, 0, 0)
            c.drawLine(b[0] - 12 * density, b[1], b[0] + 12 * density, b[1], line)
            c.drawLine(b[0], b[1] - 12 * density, b[0], b[1] + 12 * density, line)
        }
        if (p != null) {
            val a = toScreen(p[0], p[1])
            val r = (accuracy / metersPerPx()).toFloat()
            if (r > 4 * density) {
                fill.color = Color.argb(50, Color.red(posColor), Color.green(posColor), Color.blue(posColor))
                c.drawCircle(a[0], a[1], r, fill)
            }
            fill.color = Color.WHITE
            c.drawCircle(a[0], a[1], 9 * density, fill)
            fill.color = posColor
            c.drawCircle(a[0], a[1], 7 * density, fill)
        }
        val credit = if (horsLigne) when {
            local == null -> "Fond local indisponible"
            zi() < local.minZoom -> "Zoomer pour afficher le fond hors ligne"
            else -> local.attribution
        } else buildString {
            append(base.credit)
            if (cadastre) append(" · ").append(Source.CADASTRE.credit)
            if (reseaux.isNotEmpty()) append(" · BD TOPO® © IGN")
            if (etatReseaux != null) append("\n").append(etatReseaux)
        }
        drawScale(c, dessinerCredit(c, credit))
    }

    private fun drawShape(c: Canvas, kind: String, pts: List<DoubleArray>, color: Int, label: String) {
        if (pts.isEmpty()) return
        val sp = pts.map { toScreen(it[0], it[1]) }
        line.color = color
        if (kind == "point" || sp.size == 1) {
            for (q in sp) {
                fill.color = Color.WHITE
                c.drawCircle(q[0], q[1], 6 * density, fill)
                fill.color = color
                c.drawCircle(q[0], q[1], 4.5f * density, fill)
            }
        } else {
            val path = Path()
            path.moveTo(sp[0][0], sp[0][1])
            for (q in sp.drop(1)) path.lineTo(q[0], q[1])
            if (kind == "surface") {
                path.close()
                fill.color = Color.argb(60, Color.red(color), Color.green(color), Color.blue(color))
                c.drawPath(path, fill)
            }
            c.drawPath(path, line)
            for (q in sp) {
                fill.color = color
                c.drawCircle(q[0], q[1], 3 * density, fill)
            }
        }
        if (label.isNotEmpty()) {
            val q = sp[0]
            c.drawText(label, q[0] + 8 * density, q[1] - 6 * density, halo)
            c.drawText(label, q[0] + 8 * density, q[1] - 6 * density, text)
        }
    }

    private fun drawScale(c: Canvas, piedCarte: Float) {
        val mpp = metersPerPx()
        val target = 100 * density * mpp
        val nice = doubleArrayOf(0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0, 50000.0)
        val m = nice.lastOrNull { it <= target } ?: nice[0]
        val w = (m / mpp).toFloat()
        val x = 10 * density
        val y = height - piedCarte - 10 * density
        if (y < 20 * density) return
        line.color = Color.BLACK
        c.drawLine(x, y, x + w, y, line)
        c.drawLine(x, y - 5 * density, x, y + 5 * density, line)
        c.drawLine(x + w, y - 5 * density, x + w, y + 5 * density, line)
        val label = if (m >= 1000) "${(m / 1000).toInt()} km" else if (m >= 1) "${m.toInt()} m" else "${(m * 100).toInt()} cm"
        c.drawText(label, x, y - 8 * density, halo)
        c.drawText(label, x, y - 8 * density, text)
    }

    // ------------------------------------------------------------------ gestes

    private val scaler = ScaleGestureDetector(ctx, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
        override fun onScale(d: ScaleGestureDetector): Boolean {
            zoomAround(d.focusX, d.focusY, ln(d.scaleFactor.toDouble()) / ln(2.0))
            return true
        }
    })

    private val gestures = GestureDetector(ctx, object : GestureDetector.SimpleOnGestureListener() {
        override fun onDown(e: MotionEvent) = true

        override fun onScroll(e1: MotionEvent?, e2: MotionEvent, dx: Float, dy: Float): Boolean {
            following = false
            val ll = fromScreen(width / 2f + dx, height / 2f + dy)
            lat = ll[0]
            lon = ll[1]
            invalidate()
            return true
        }

        override fun onSingleTapConfirmed(e: MotionEvent): Boolean {
            val selection = onSelection ?: return false
            val point = SelectionCarte.Pixel(e.x.toDouble(), e.y.toDouble())
            val touchees = SelectionCarte.proches(formesVisibles, 16.0 * density) { shape ->
                val sommets = shape.pts.map { (la, lo) ->
                    val (x, y) = toScreen(la, lo)
                    SelectionCarte.Pixel(x.toDouble(), y.toDouble())
                }
                SelectionCarte.distance(point, shape.kind, sommets)
            }
            if (touchees.isEmpty()) return false
            performClick()
            selection(touchees.map { it.objet })
            return true
        }

        override fun onDoubleTap(e: MotionEvent): Boolean {
            zoomAround(e.x, e.y, 1.0)
            return true
        }

        override fun onLongPress(e: MotionEvent) {
            val ll = fromScreen(e.x, e.y)
            onLongPress?.invoke(ll[0], ll[1])
        }
    })

    private fun zoomAround(fx: Float, fy: Float, dz: Double) {
        val before = fromScreen(fx, fy)
        zoom = (zoom + dz).coerceIn(if (horsLigne) 0.0 else 3.0, 22.0)
        // Le point sous les doigts reste sous les doigts.
        val after = fromScreen(fx, fy)
        lat += before[0] - after[0]
        lon += before[1] - after[1]
        if (fx != width / 2f || fy != height / 2f) following = false
        invalidate()
    }

    override fun performClick(): Boolean {
        super.performClick()
        return true
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(e: MotionEvent): Boolean {
        scaler.onTouchEvent(e)
        if (!scaler.isInProgress) gestures.onTouchEvent(e)
        return true
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        if (pool.isShutdown) pool = Executors.newFixedThreadPool(4)
        if (fluxReseaux.isShutdown) fluxReseaux = Executors.newSingleThreadExecutor()
        attachee = true
    }

    override fun onDetachedFromWindow() {
        attachee = false
        changerDemandeReseaux(null)
        annulerConnexions()
        chargementReseaux = false
        pool.shutdownNow()
        fluxReseaux.shutdownNow()
        pending.clear()
        super.onDetachedFromWindow()
    }

    /** Zoom affiché (entier), pour l'état de l'écran. */
    fun zoomLevel() = zi()
}
