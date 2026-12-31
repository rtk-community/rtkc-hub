package fr.rtkc.rover

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.text.InputType
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.ScrollView
import android.widget.Spinner
import android.widget.TextView
import android.widget.Toast
import org.json.JSONArray
import org.json.JSONObject
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlin.math.hypot

/**
 * Relevé et carte (« façon SW Maps », libre ; plan : `docs/rover/releve.md`). Carte IGN ou OSM,
 * position RTK avec sa qualité, Lambert-93 et altitude NGF ; couches de points, lignes et
 * surfaces avec attributs, enregistrées dans un GeoPackage ; mesure d'un point moyenné selon des
 * règles dites (un refus est expliqué) ; implantation d'un point.
 *
 * Tout le calcul (géodésie, moyenne, contrôle, GeoPackage, guidage) est fait par le cœur Rust
 * (`Releve.call`) ; cet écran lit la position du service une fois par seconde.
 */
class ReleveActivity : Activity() {
    private enum class Mode { IDLE, POINT, SOMMETS, IMPLANTATION }

    private lateinit var prefs: Prefs
    private lateinit var map: TileMap
    private lateinit var status: TextView
    private lateinit var coords: TextView
    private lateinit var layerSpin: Spinner
    private lateinit var info: TextView
    private lateinit var actions: LinearLayout
    private lateinit var fondBtn: Button
    private lateinit var cadBtn: Button
    private var versionFond = 0
    private val ui = Handler(Looper.getMainLooper())

    private var layers: List<JSONObject> = emptyList()
    private var mode = Mode.IDLE
    /** Époques du point ou du sommet en cours de mesure. */
    private val epochs = JSONArray()
    private var measuring = false
    private var lastUpdated = -1L
    /** Sommets validés de la ligne ou de la surface en cours (époques, et position moyenne). */
    private val vertices = ArrayList<JSONArray>()
    private val vertexPts = ArrayList<DoubleArray>()
    private var lastPreview: JSONObject? = null
    /** Cible d'implantation (`cible` de l'opération `implanter`) et sa position pour la carte. */
    private var target: JSONObject? = null
    private var targetLabel = ""
    private var pendingExport: Pair<String, Any>? = null

    private val tick = object : Runnable {
        override fun run() {
            try {
                update()
            } catch (e: Exception) {
                info.text = "erreur : ${e.message}"
            }
            ui.postDelayed(this, 1000)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Crash.install(this)
        prefs = Prefs(this)
        title = "Relevé et carte"
        setContentView(buildUi())
        if (map.horsLigne) chargerFond()
        try {
            val r = Releve.op("projet_ouvrir", "chemin" to Releve.projectFile(this).path)
            setLayers(r.optJSONArray("couches"))
        } catch (e: Releve.Erreur) {
            toast("projet : ${e.message}")
        }
    }

    override fun onResume() {
        super.onResume()
        ui.post(tick)
    }

    override fun onPause() {
        ui.removeCallbacks(tick)
        super.onPause()
    }

    // ------------------------------------------------------------------ écran

    override fun onDestroy() {
        libererFond()
        super.onDestroy()
    }

    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    private fun button(label: String, onClick: () -> Unit) = Button(this).apply {
        text = label
        isAllCaps = false
        setOnClickListener { onClick() }
    }

    private fun buildUi(): View {
        status = TextView(this).apply {
            textSize = 18f
            setTypeface(typeface, Typeface.BOLD)
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
            setPadding(dp(8), dp(6), dp(8), dp(2))
        }
        coords = TextView(this).apply {
            textSize = 13f
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
            setPadding(dp(8), 0, dp(8), dp(6))
        }
        val head = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(status)
            addView(coords)
        }
        map = TileMap(this).apply {
            base = TileMap.Source.entries.firstOrNull { it.name.equals(prefs.releveFond, true) && it != TileMap.Source.CADASTRE }
                ?: TileMap.Source.PLAN
            horsLigne = prefs.releveFond == MbTiles.SOURCE
            cadastre = prefs.releveCadastre
            onLongPress = { la, lo -> askStakeoutAt(la, lo) }
        }
        fondBtn = button(if (map.horsLigne) "Fond hors ligne" else map.base.label) { choisirFond() }
        cadBtn = button(if (map.cadastre) "Cadastre ✓" else "Cadastre") {}
        cadBtn.isEnabled = !map.horsLigne
        cadBtn.setOnClickListener {
            map.cadastre = !map.cadastre
            prefs.releveCadastre = map.cadastre
            cadBtn.text = if (map.cadastre) "Cadastre ✓" else "Cadastre"
        }
        val tools = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(button("◎ Suivre") { map.follow() })
            addView(fondBtn)
            addView(cadBtn)
        }
        val mapBox = FrameLayout(this).apply {
            addView(map)
            addView(
                tools,
                FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP or Gravity.END),
            )
        }
        layerSpin = Spinner(this)
        layerSpin.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(p: AdapterView<*>?, v: View?, pos: Int, id: Long) {
                layers.getOrNull(pos)?.let { prefs.releveCouche = it.optString("nom") }
                if (mode == Mode.IDLE) renderActions()
            }

            override fun onNothingSelected(p: AdapterView<*>?) {}
        }
        val layerRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            addView(TextView(this@ReleveActivity).apply { text = "Couche " })
            addView(layerSpin, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            addView(button("Nouvelle") { createLayerDialog() })
            addView(button("⋯") { moreMenu() })
        }
        info = TextView(this).apply {
            textSize = 15f
            setPadding(0, dp(4), 0, dp(4))
        }
        actions = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        val panel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(10), dp(6), dp(10), dp(8))
            setBackgroundColor(Color.WHITE)
            addView(layerRow)
            addView(info)
            addView(actions)
        }
        val screen = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(head)
            addView(mapBox, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
            addView(panel)
        }
        if (Build.VERSION.SDK_INT >= 35) {
            screen.setOnApplyWindowInsetsListener { v, insets ->
                val b = insets.getInsets(WindowInsets.Type.systemBars())
                v.setPadding(0, b.top, 0, b.bottom)
                insets
            }
        }
        renderActions()
        return screen
    }

    private fun fichierFond() = java.io.File(filesDir, "fond.mbtiles")

    private fun choisirFond() {
        val sources = listOf(TileMap.Source.PLAN, TileMap.Source.ORTHO, TileMap.Source.OSM)
        val options = sources.map { it.label }.toMutableList()
        val actions = sources.map<TileMap.Source, () -> Unit> { source -> { utiliserFondEnLigne(source) } }.toMutableList()
        val local = map.fondLocal
        if (fichierFond().isFile) {
            options += local?.nom ?: "Fond hors ligne enregistré"
            actions += { if (local == null) chargerFond() else map.montrerFondLocal(local) }
        }
        options += "Importer un fond MBTiles…"
        actions += { importerFond() }
        if (fichierFond().isFile) {
            options += "Retirer la copie locale"
            actions += {
                AlertDialog.Builder(this)
                    .setMessage("Retirer le fond hors ligne de l’application ? Le fichier choisi restera à sa place.")
                    .setPositiveButton("Retirer") { _, _ -> retirerFond() }
                    .setNegativeButton("Annuler", null)
                    .show()
            }
        }
        AlertDialog.Builder(this)
            .setTitle("Fond de carte")
            .setItems(options.toTypedArray()) { _, i -> actions[i]() }
            .show()
    }

    private fun utiliserFondEnLigne(source: TileMap.Source) {
        libererFond()
        map.base = source
        map.horsLigne = false
        prefs.releveFond = source.name
        fondBtn.text = source.label
        cadBtn.isEnabled = true
    }

    private fun libererFond() {
        val ancien = map.fondLocal ?: return
        map.montrerFondLocal(null)
        MbTiles.fichiers.execute { ancien.close() }
    }

    private fun importerFond() {
        val i = Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*")
        try {
            @Suppress("DEPRECATION")
            startActivityForResult(i, IMPORT_MBTILES)
        } catch (_: Exception) {
            toast("sélecteur de fichiers indisponible")
        }
    }

    private fun chargerFond(uri: Uri? = null) {
        val fichier = fichierFond()
        val resolver = applicationContext.contentResolver
        val version = ++versionFond
        fondBtn.isEnabled = false
        fondBtn.text = "Chargement…"
        MbTiles.fichiers.execute {
            val resultat = runCatching {
                if (uri != null) {
                    val input = resolver.openInputStream(uri) ?: error("fichier illisible")
                    input.use { MbTiles.importer(it, fichier) }
                }
                MbTiles.ouvrir(fichier).also { prefs.releveFond = MbTiles.SOURCE }
            }
            ui.post {
                if (isDestroyed || isFinishing || version != versionFond) {
                    resultat.getOrNull()?.let { fond -> MbTiles.fichiers.execute { fond.close() } }
                    return@post
                }
                fondBtn.isEnabled = true
                resultat.onSuccess { fond ->
                    libererFond()
                    map.horsLigne = true
                    map.montrerFondLocal(fond)
                    cadBtn.isEnabled = false
                }.onFailure { toast("fond MBTiles indisponible. ${it.message.orEmpty()}") }
                fondBtn.text = if (map.horsLigne) "Fond hors ligne" else map.base.label
            }
        }
    }

    private fun retirerFond() {
        val fichier = fichierFond()
        if (!fichier.delete() && fichier.exists()) return toast("impossible de retirer la copie locale")
        if (map.horsLigne) utiliserFondEnLigne(map.base)
    }

    private fun color(q: String, ok: Boolean): Int = when {
        !ok -> Color.rgb(110, 116, 113)
        q == "fixed" -> Color.rgb(30, 122, 60)
        q == "float" -> Color.rgb(176, 112, 0)
        q == "dgnss" || q == "autonomous" -> Color.rgb(40, 94, 155)
        else -> Color.rgb(163, 39, 31)
    }

    private fun currentLayer(): JSONObject? = layers.getOrNull(layerSpin.selectedItemPosition)

    private fun setLayers(a: JSONArray?) {
        layers = (0 until (a?.length() ?: 0)).map { a!!.getJSONObject(it) }
        val labels = layers.map { l ->
            val t = if (l.isNull("titre")) l.optString("nom") else l.optString("titre", l.optString("nom"))
            "$t (${Releve.geometryLabel(l.optString("geometrie"))}, ${l.optInt("objets")})"
        }
        layerSpin.adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, labels)
        val i = layers.indexOfFirst { it.optString("nom") == prefs.releveCouche }
        if (i >= 0) layerSpin.setSelection(i)
        refreshShapes()
        renderActions()
    }

    private fun refreshLayers() {
        try {
            setLayers(Releve.op("couches").optJSONArray("couches"))
        } catch (e: Releve.Erreur) {
            toast(e.message ?: "")
        }
    }

    /** Objets de toutes les couches sur la carte, une couleur par couche. */
    private fun refreshShapes() {
        val palette = intArrayOf(
            Color.rgb(200, 30, 120), Color.rgb(20, 110, 200), Color.rgb(120, 60, 200),
            Color.rgb(0, 140, 120), Color.rgb(200, 90, 20),
        )
        val shapes = ArrayList<TileMap.Shape>()
        for ((i, l) in layers.withIndex()) {
            val objs = try {
                Releve.op("objets", "couche" to l.optString("nom")).optJSONArray("objets") ?: JSONArray()
            } catch (_: Releve.Erreur) {
                continue
            }
            val firstText = Releve.fields(l).firstOrNull { it.optString("type") in listOf("texte", "liste") }?.optString("nom")
            for (j in 0 until objs.length()) {
                val o = objs.getJSONObject(j)
                val c = o.optJSONArray("coordonnees") ?: continue
                val pts = (0 until c.length()).map { k -> c.getJSONArray(k).let { doubleArrayOf(it.getDouble(1), it.getDouble(0)) } }
                val p = o.optJSONObject("proprietes")
                val label = firstText?.let { p?.optString(it) }?.takeIf { it.isNotEmpty() && it != "null" } ?: ""
                shapes += TileMap.Shape(o.optString("geometrie"), pts, label, palette[i % palette.size])
            }
        }
        map.setShapes(shapes)
    }

    // ------------------------------------------------------------------ boucle d'une seconde

    private fun update() {
        val s = RoverService.snapshot
        val p = s.position
        val fix = p?.optJSONObject("fix")
        val stale = p?.optBoolean("stale", true) != false
        val ok = s.running && fix != null && fix.optBoolean("valid") && !stale
        val q = fix?.optString("quality") ?: ""
        status.text = when {
            !s.running -> "Rover arrêté : le démarrer depuis l'écran principal"
            !ok -> "Pas de position"
            else -> Quality.label(q) + (fix?.let { sigmaText(it) } ?: "")
        }
        val fr = p?.optJSONObject("fr")
        coords.text = if (ok) Releve.frLine(fr) else s.link
        status.background = GradientDrawable().apply { setColor(color(q, ok)) }
        coords.setBackgroundColor(color(q, ok))
        if (ok && fix != null) {
            val acc = if (!fix.isNull("sigma_lat_m") && !fix.isNull("sigma_lon_m")) {
                hypot(fix.getDouble("sigma_lat_m"), fix.getDouble("sigma_lon_m"))
            } else {
                when (q) { "fixed" -> 0.02; "float" -> 0.3; else -> 3.0 }
            }
            map.setPosition(fix.getDouble("lat"), fix.getDouble("lon"), acc, color(q, true))
        } else {
            map.setPosition(null, null, 0.0, Color.GRAY)
        }
        when (mode) {
            Mode.POINT, Mode.SOMMETS -> if (measuring) collect(fix, ok, p)
            Mode.IMPLANTATION -> guide(fix, ok)
            Mode.IDLE -> {}
        }
    }

    private fun sigmaText(fix: JSONObject): String {
        if (fix.isNull("sigma_lat_m") || fix.isNull("sigma_lon_m")) return ""
        val h = hypot(fix.getDouble("sigma_lat_m"), fix.getDouble("sigma_lon_m")) * 100
        return "  ·  ± ${Releve.fmt(h, 1)} cm"
    }

    private fun collect(fix: JSONObject?, ok: Boolean, p: JSONObject?) {
        if (ok && fix != null) {
            val u = fix.optLong("updated_ms", -1)
            if (u != lastUpdated) {
                lastUpdated = u
                Releve.epoch(fix)?.let { epochs.put(it) }
            }
        }
        val alerts = p?.optJSONArray("hub_alerts")
        val alert = Releve.texteAlertes(alerts)
        if (epochs.length() == 0) {
            info.text = "Mesure : en attente d'une position$alert"
            return
        }
        try {
            val r = Releve.op(
                "moyenne", "epoques" to epochs, "hauteur_instrument" to prefs.instrumentHeight.coerceAtLeast(0.0),
                "regles" to Releve.rules(prefs),
            )
            val m = r.getJSONObject("moyenne")
            lastPreview = m
            val which = if (mode == Mode.SOMMETS) "Sommet ${vertices.size + 1}" else "Point"
            info.text = Releve.texteMesure(which, m, alerts)
        } catch (e: Releve.Erreur) {
            info.text = "mesure : ${e.message}"
        }
    }

    private fun guide(fix: JSONObject?, ok: Boolean) {
        val t = target ?: return
        if (!ok || fix == null) {
            info.text = "Implantation de $targetLabel : en attente d'une position"
            return
        }
        try {
            val pos = JSONObject().put("lat", fix.getDouble("lat")).put("lon", fix.getDouble("lon"))
            if (!fix.isNull("height_ellipsoidal_m")) {
                pos.put("h", Releve.hauteurAuSol(fix.getDouble("height_ellipsoidal_m"), prefs.instrumentHeight))
            }
            val proj = t.optString("projection").ifEmpty { "L93" }
            val cible = JSONObject().put("e", t.getDouble("e")).put("n", t.getDouble("n"))
            if (!t.isNull("alt")) cible.put("alt", t.getDouble("alt"))
            val r = Releve.op("implanter", "projection" to proj, "position" to pos, "cible" to cible)
            val g = r.getJSONObject("point")
            info.text = Releve.texteImplantation(
                targetLabel,
                g.getDouble("distance_m"),
                g.getDouble("gisement_deg"),
                g.getDouble("de_m"),
                g.getDouble("dn_m"),
                if (g.isNull("dalt_m")) null else g.getDouble("dalt_m"),
                fix.optString("quality"),
            )
            info.textSize = 18f
        } catch (e: Releve.Erreur) {
            info.text = "implantation : ${e.message}"
        }
    }

    // ------------------------------------------------------------------ actions

    private fun renderActions() {
        actions.removeAllViews()
        info.textSize = 15f
        val l = currentLayer()
        fun add(b: Button) = actions.addView(b, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        when (mode) {
            Mode.IDLE -> {
                if (l == null) {
                    info.text = "Créez une couche (« Nouvelle ») pour relever des points, des lignes ou des surfaces. " +
                        "Appui long sur la carte : implanter un point."
                } else {
                    info.text = "Règles : ${Releve.rulesText(prefs)} ; hauteur d'instrument ${Releve.fmt(prefs.instrumentHeight, 3)} m"
                    when (l.optString("geometrie")) {
                        "point" -> add(button("Mesurer un point") { startMeasure(Mode.POINT) })
                        else -> add(button("Commencer ${if (l.optString("geometrie") == "ligne") "la ligne" else "la surface"}") {
                            vertices.clear(); vertexPts.clear(); startMeasure(Mode.SOMMETS)
                        })
                    }
                }
                add(button("Implanter") { stakeoutMenu() })
            }
            Mode.POINT -> {
                add(button("Enregistrer") { savePoint() })
                add(button("Annuler") { stopAll() })
            }
            Mode.SOMMETS -> {
                if (measuring) {
                    add(button("Valider le sommet") { validateVertex() })
                } else {
                    add(button("Mesurer le sommet ${vertices.size + 1}") { startMeasure(Mode.SOMMETS) })
                }
                val min = if (l?.optString("geometrie") == "surface") 3 else 2
                if (vertices.size >= min && !measuring) add(button("Terminer") { finishShape() })
                add(button("Annuler") { stopAll() })
            }
            Mode.IMPLANTATION -> add(button("Arrêter l'implantation") { stopAll() })
        }
    }

    private fun startMeasure(m: Mode) {
        if (!RoverService.snapshot.running) {
            toast("démarrer d'abord le rover (écran principal)")
            return
        }
        mode = m
        while (epochs.length() > 0) epochs.remove(0)
        lastUpdated = -1L
        lastPreview = null
        measuring = true
        info.text = "Mesure en cours…"
        renderActions()
    }

    private fun stopAll() {
        mode = Mode.IDLE
        measuring = false
        vertices.clear()
        vertexPts.clear()
        target = null
        map.setTarget(null)
        map.setDraft(emptyList(), "ligne")
        renderActions()
    }

    private fun base(): JSONObject {
        val c = RoverService.snapshot.position?.optJSONObject("corrections")
        val b = JSONObject()
        if (c != null && !c.isNull("mountpoint")) b.put("point_de_montage", c.getString("mountpoint"))
        if (c != null && !c.isNull("base_station_id")) b.put("id", c.getInt("base_station_id"))
        return b
    }

    private fun savePoint() {
        val l = currentLayer() ?: return
        if (epochs.length() == 0) {
            toast("aucune époque mesurée")
            return
        }
        measuring = false
        val snapshot = JSONArray(epochs.toString())
        attributesDialog(l) { attrs -> addObject(l, JSONArray().put(snapshot), attrs, false) }
    }

    private fun validateVertex() {
        if (epochs.length() == 0) {
            toast("aucune époque pour ce sommet")
            return
        }
        val m = lastPreview
        val refus = m?.optJSONArray("refus")
        val keep = {
            vertices += JSONArray(epochs.toString())
            if (m != null) vertexPts += doubleArrayOf(m.getDouble("lat"), m.getDouble("lon"))
            map.setDraft(vertexPts.toList(), currentLayer()?.optString("geometrie") ?: "ligne")
            measuring = false
            info.text = "${vertices.size} sommet(s) validé(s)"
            renderActions()
        }
        if (refus != null && refus.length() > 0) {
            AlertDialog.Builder(this)
                .setTitle("Sommet refusé par les règles")
                .setMessage((0 until refus.length()).joinToString("\n") { refus.getString(it) } +
                    "\n\nContinuer la mesure, ou garder ce sommet tel quel ? (l'objet sera alors refusé à l'enregistrement, sauf choix contraire)")
                .setPositiveButton("Continuer la mesure", null)
                .setNegativeButton("Garder") { _, _ -> keep() }
                .show()
        } else {
            keep()
        }
    }

    private fun finishShape() {
        val l = currentLayer() ?: return
        val all = JSONArray()
        for (v in vertices) all.put(v)
        attributesDialog(l) { attrs -> addObject(l, all, attrs, false) }
    }

    private fun addObject(l: JSONObject, sommets: JSONArray, attrs: JSONObject, accept: Boolean) {
        try {
            val r = Releve.op(
                "objet_ajouter", "couche" to l.optString("nom"), "sommets" to sommets,
                "hauteur_instrument" to prefs.instrumentHeight.coerceAtLeast(0.0), "regles" to Releve.rules(prefs),
                "attributs" to attrs, "base" to base(), "accepter_refus" to accept,
            )
            toast("enregistré (n° ${r.optLong("fid")})")
            stopAll()
            refreshLayers()
        } catch (e: Releve.Erreur) {
            val msg = e.message ?: ""
            if (Releve.proposerEnregistrementForce(msg, accept)) {
                AlertDialog.Builder(this)
                    .setTitle("Point refusé")
                    .setMessage("$msg\n\nL'enregistrer quand même ? Sa qualité restera écrite avec lui.")
                    .setPositiveButton("Reprendre la mesure") { _, _ ->
                        if (mode == Mode.POINT) startMeasure(Mode.POINT) else renderActions()
                    }
                    .setNegativeButton("Enregistrer quand même") { _, _ -> addObject(l, sommets, attrs, true) }
                    .show()
            } else {
                AlertDialog.Builder(this).setTitle("Enregistrement impossible").setMessage(msg)
                    .setPositiveButton("OK", null).show()
                if (mode == Mode.POINT) measuring = true
            }
        }
    }

    // ------------------------------------------------------------------ attributs

    private fun attributesDialog(l: JSONObject, onOk: (JSONObject) -> Unit) {
        val fields = Releve.fields(l)
        if (fields.isEmpty()) {
            onOk(JSONObject())
            return
        }
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(8))
        }
        val readers = ArrayList<Pair<String, () -> Any?>>()
        for (f in fields) {
            val name = f.optString("nom")
            val label = (if (f.isNull("titre")) name else f.optString("titre", name)) + if (f.optBoolean("obligatoire")) " *" else ""
            box.addView(TextView(this).apply { text = label; setPadding(0, dp(8), 0, 0) })
            when (f.optString("type")) {
                "liste" -> {
                    val vals = f.optJSONArray("valeurs") ?: JSONArray()
                    val items = listOf("—") + (0 until vals.length()).map { vals.getString(it) }
                    val sp = Spinner(this)
                    sp.adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, items)
                    box.addView(sp)
                    readers += name to { if (sp.selectedItemPosition > 0) items[sp.selectedItemPosition] else null }
                }
                "case" -> {
                    val cb = CheckBox(this).apply { text = "oui" }
                    box.addView(cb)
                    readers += name to { cb.isChecked }
                }
                "photo" -> box.addView(TextView(this).apply { text = "(photos : lot suivant)"; setTextColor(Color.GRAY) })
                else -> {
                    val ed = EditText(this)
                    when (f.optString("type")) {
                        "nombre" -> ed.inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL or InputType.TYPE_NUMBER_FLAG_SIGNED
                        "entier" -> ed.inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_SIGNED
                        "date" -> {
                            ed.inputType = InputType.TYPE_CLASS_DATETIME or InputType.TYPE_DATETIME_VARIATION_DATE
                            ed.setText(SimpleDateFormat("yyyy-MM-dd", Locale.ROOT).format(Date()))
                        }
                    }
                    box.addView(ed)
                    readers += name to { ed.text.toString().trim().ifEmpty { null } }
                }
            }
        }
        AlertDialog.Builder(this)
            .setTitle("Attributs")
            .setView(ScrollView(this).apply { addView(box) })
            .setPositiveButton("Enregistrer") { _, _ ->
                val o = JSONObject()
                for ((k, read) in readers) read()?.let { o.put(k, it) }
                onOk(o)
            }
            .setNegativeButton("Annuler") { _, _ -> if (mode == Mode.POINT) measuring = true }
            .show()
    }

    // ------------------------------------------------------------------ couches

    private fun createLayerDialog() {
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(8))
        }
        val title = EditText(this).apply { hint = "Titre (ex. Regards d'assainissement)" }
        val geom = RadioGroup(this).apply { orientation = LinearLayout.HORIZONTAL }
        val kinds = listOf("point" to "Points", "ligne" to "Lignes", "surface" to "Surfaces")
        for ((i, k) in kinds.withIndex()) {
            geom.addView(RadioButton(this).apply { id = 1000 + i; text = k.second })
        }
        geom.check(1000)
        box.addView(title)
        box.addView(geom)
        box.addView(TextView(this).apply { text = "Champs"; setPadding(0, dp(10), 0, 0); setTypeface(typeface, Typeface.BOLD) })
        val types = listOf("texte", "nombre", "entier", "liste", "case", "date")
        val rows = ArrayList<FieldRow>()
        val list = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        box.addView(list)
        fun addRow() {
            val r = FieldRow(EditText(this).apply { hint = "nom du champ" }, Spinner(this), EditText(this).apply {
                hint = "valeurs : bon, abîmé, absent"
                visibility = View.GONE
            }, CheckBox(this).apply { text = "obligatoire" })
            r.type.adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, types)
            r.type.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                override fun onItemSelected(p: AdapterView<*>?, v: View?, pos: Int, id: Long) {
                    r.values.visibility = if (types[pos] == "liste") View.VISIBLE else View.GONE
                }

                override fun onNothingSelected(p: AdapterView<*>?) {}
            }
            list.addView(LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                addView(r.name, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
                addView(r.type)
            })
            list.addView(r.values)
            list.addView(r.required)
            rows += r
        }
        addRow()
        box.addView(button("+ un champ") { addRow() })
        box.addView(TextView(this).apply {
            text = "Chaque objet garde aussi sa qualité (époques, écarts, âge des corrections), sa base, " +
                "le Lambert-93 et l'altitude NGF."
            textSize = 12f
            setTextColor(Color.GRAY)
        })
        AlertDialog.Builder(this)
            .setTitle("Nouvelle couche")
            .setView(ScrollView(this).apply { addView(box) })
            .setPositiveButton("Créer") { _, _ ->
                val t = title.text.toString().trim()
                val champs = JSONArray()
                for (r in rows) {
                    val n = Releve.slug(r.name.text.toString())
                    if (n.isEmpty()) continue
                    val f = JSONObject().put("nom", n).put("titre", r.name.text.toString().trim())
                        .put("type", types[r.type.selectedItemPosition]).put("obligatoire", r.required.isChecked)
                    if (types[r.type.selectedItemPosition] == "liste") {
                        val v = JSONArray()
                        r.values.text.toString().split(',').map { it.trim() }.filter { it.isNotEmpty() }.forEach { v.put(it) }
                        f.put("valeurs", v)
                    }
                    champs.put(f)
                }
                val couche = JSONObject()
                    .put("nom", Releve.slug(t).ifEmpty { "couche" })
                    .put("titre", t.ifEmpty { JSONObject.NULL })
                    .put("geometrie", kinds[geom.checkedRadioButtonId - 1000].first)
                    .put("champs", champs)
                try {
                    val r = Releve.op("couche_creer", "couche" to couche)
                    prefs.releveCouche = couche.getString("nom")
                    setLayers(r.optJSONArray("couches"))
                } catch (e: Releve.Erreur) {
                    AlertDialog.Builder(this).setTitle("Couche non créée").setMessage(e.message)
                        .setPositiveButton("OK", null).show()
                }
            }
            .setNegativeButton("Annuler", null)
            .show()
    }

    private class FieldRow(val name: EditText, val type: Spinner, val values: EditText, val required: CheckBox)

    // ------------------------------------------------------------------ autres actions

    private fun moreMenu() {
        val items = arrayOf("Exporter la couche…", "Copier le projet (GeoPackage)", "Règles de mesure et hauteur d'instrument")
        AlertDialog.Builder(this)
            .setItems(items) { _, i ->
                when (i) {
                    0 -> choisirExport()
                    1 -> exportProject()
                    2 -> rulesDialog()
                }
            }
            .show()
    }

    private fun choisirExport() {
        val couche = currentLayer() ?: return toast("aucune couche")
        val formats = Releve.formatsExport
        AlertDialog.Builder(this)
            .setTitle("Exporter « ${couche.getString("nom")} »")
            .setItems(formats.map { it.second }.toTypedArray()) { _, i ->
                val format = formats[i].first
                if (format == "kml" || format == "dxf") {
                    AlertDialog.Builder(this)
                        .setTitle("Géométrie uniquement")
                        .setMessage("Les attributs et photos restent dans le projet. " +
                            "Le fichier utilise l’altitude du premier sommet pour tout l’objet, ou zéro si elle manque.")
                        .setPositiveButton("Exporter") { _, _ -> exportLayer(format) }
                        .setNegativeButton("Annuler", null)
                        .show()
                } else {
                    exportLayer(format)
                }
            }
            .show()
    }

    private fun exportLayer(format: String) {
        val l = currentLayer() ?: return toast("aucune couche")
        try {
            val r = Releve.op("exporter", "couche" to l.optString("nom"), "format" to format)
            pendingExport = r.getString("nom") to r.getString("texte")
            createDocument(r.getString("nom"), Releve.mimeExport(format))
        } catch (e: Releve.Erreur) {
            toast(e.message ?: "")
        }
    }

    private fun exportProject() {
        val f = Releve.projectFile(this)
        pendingExport = f.name to f
        createDocument(Releve.nomGeoPackage(Date()), "application/geopackage+sqlite3")
    }

    private fun createDocument(name: String, mime: String) {
        val i = Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(mime)
            .putExtra(Intent.EXTRA_TITLE, name)
        try {
            @Suppress("DEPRECATION")
            startActivityForResult(i, EXPORT)
        } catch (e: Exception) {
            pendingExport = null
            toast("aucune application pour enregistrer le fichier")
        }
    }

    @Deprecated("API de plateforme sans AndroidX")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        @Suppress("DEPRECATION")
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == IMPORT_MBTILES && resultCode == RESULT_OK) {
            data?.data?.let { chargerFond(it) }
        }
        if (requestCode != EXPORT) return
        val what = pendingExport?.second ?: return
        pendingExport = null
        if (resultCode != RESULT_OK) return
        val uri: Uri = data?.data ?: return toast("destination indisponible")
        try {
            val stream = contentResolver.openOutputStream(uri) ?: return toast("écriture impossible")
            stream.use { out ->
                when (what) {
                    is String -> out.write(what.toByteArray())
                    is java.io.File -> what.inputStream().use { it.copyTo(out) }
                    else -> {}
                }
            }
            toast("exporté")
        } catch (e: Exception) {
            toast("export impossible : ${e.message}")
        }
    }

    private fun rulesDialog() {
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(8))
        }
        val fixe = CheckBox(this).apply { text = "RTK fixe seulement"; isChecked = prefs.releveFixe }
        fun num(label: String, v: String): EditText {
            box.addView(TextView(this).apply { text = label; setPadding(0, dp(8), 0, 0) })
            return EditText(this).apply {
                inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
                setText(v)
            }.also { box.addView(it) }
        }
        box.addView(fixe)
        val ep = num("Époques au moins", prefs.releveEpoques.toString())
        val disp = num("Dispersion horizontale maximale (cm, 0 : sans limite)", prefs.releveDispersionCm.toString())
        val age = num("Âge maximal des corrections (s, 0 : sans limite)", prefs.releveAgeMax.toString())
        val hi = num("Hauteur d'instrument (m, du sol au centre de phase de l'antenne)", prefs.instrumentHeight.toString())
        AlertDialog.Builder(this)
            .setTitle("Règles de mesure")
            .setView(ScrollView(this).apply { addView(box) })
            .setPositiveButton("OK") { _, _ ->
                prefs.releveFixe = fixe.isChecked
                Releve.epoquesSaisies(ep.text.toString())?.let { prefs.releveEpoques = it }
                Releve.saisiePositive(disp.text.toString())?.let { prefs.releveDispersionCm = it.toFloat() }
                Releve.saisiePositive(age.text.toString())?.let { prefs.releveAgeMax = it.toFloat() }
                Releve.saisiePositive(hi.text.toString())?.let { prefs.instrumentHeight = it }
                renderActions()
            }
            .setNegativeButton("Annuler", null)
            .show()
    }

    // ------------------------------------------------------------------ implantation

    private fun stakeoutMenu() {
        val l = currentLayer()
        val items = ArrayList<String>()
        items += "Saisir E et N (Lambert-93 ou CC)"
        if (l != null && l.optString("geometrie") == "point") items += "Un point de la couche « ${l.optString("nom")} »"
        AlertDialog.Builder(this)
            .setTitle("Implanter")
            .setItems(items.toTypedArray()) { _, i -> if (i == 0) enterTarget() else pickPoint(l!!) }
            .show()
    }

    private fun enterTarget() {
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(8))
        }
        fun field(h: String) = EditText(this).apply {
            hint = h
            inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL or InputType.TYPE_NUMBER_FLAG_SIGNED
        }.also { box.addView(it) }
        val e = field("E (m)")
        val n = field("N (m)")
        val z = field("Altitude NGF (m, facultative)")
        val proj = EditText(this).apply {
            hint = "Projection : L93, ou CC42 à CC50"
            setText("L93")
        }.also { box.addView(it) }
        AlertDialog.Builder(this)
            .setTitle("Point à implanter")
            .setView(box)
            .setPositiveButton("Implanter") { _, _ ->
                val ev = e.text.toString().replace(',', '.').replace(" ", "").toDoubleOrNull()
                val nv = n.text.toString().replace(',', '.').replace(" ", "").toDoubleOrNull()
                if (ev == null || nv == null) return@setPositiveButton toast("E et N attendus")
                val p = Releve.projectionSaisie(proj.text.toString())
                    ?: return@setPositiveButton toast("projection attendue : L93, ou CC42 à CC50")
                val c = JSONObject().put("e", ev).put("n", nv).put("projection", p)
                z.text.toString().replace(',', '.').toDoubleOrNull()?.let { c.put("alt", it) }
                startStakeout(c, "$p  E ${Releve.fmt(ev, 2)} N ${Releve.fmt(nv, 2)}")
            }
            .setNegativeButton("Annuler", null)
            .show()
    }

    private fun pickPoint(l: JSONObject) {
        val objs = try {
            Releve.op("objets", "couche" to l.optString("nom")).optJSONArray("objets") ?: JSONArray()
        } catch (e: Releve.Erreur) {
            return toast(e.message ?: "")
        }
        if (objs.length() == 0) return toast("aucun point dans cette couche")
        val first = Releve.fields(l).firstOrNull { it.optString("type") in listOf("texte", "liste") }?.optString("nom")
        val labels = (0 until objs.length()).map { i ->
            val o = objs.getJSONObject(i)
            val p = o.getJSONObject("proprietes")
            val name = first?.let { p.optString(it) }?.takeIf { it.isNotEmpty() && it != "null" } ?: "n° ${o.optLong("fid")}"
            name
        }
        AlertDialog.Builder(this)
            .setTitle("Point à implanter")
            .setItems(labels.toTypedArray()) { _, i ->
                val p = objs.getJSONObject(i).getJSONObject("proprietes")
                val c = JSONObject().put("e", p.getDouble("e_l93")).put("n", p.getDouble("n_l93"))
                if (!p.isNull("altitude_m")) c.put("alt", p.getDouble("altitude_m"))
                startStakeout(c, labels[i])
            }
            .show()
    }

    private fun askStakeoutAt(la: Double, lo: Double) {
        if (mode != Mode.IDLE && mode != Mode.IMPLANTATION) return
        val r = try {
            Releve.op("projeter", "lat" to la, "lon" to lo)
        } catch (e: Releve.Erreur) {
            return toast(e.message ?: "")
        }
        val e = r.getDouble("e")
        val n = r.getDouble("n")
        AlertDialog.Builder(this)
            .setTitle("Implanter ce point ?")
            .setMessage("Lambert-93 : E ${Releve.fmt(e, 2)}  N ${Releve.fmt(n, 2)}\n(point choisi sur la carte : sa précision est celle du fond)")
            .setPositiveButton("Implanter") { _, _ -> startStakeout(JSONObject().put("e", e).put("n", n), "point de la carte") }
            .setNegativeButton("Annuler", null)
            .show()
    }

    private fun startStakeout(cible: JSONObject, label: String) {
        target = cible
        targetLabel = label
        mode = Mode.IMPLANTATION
        measuring = false
        try {
            val proj = cible.optString("projection").ifEmpty { "L93" }
            val ll = Releve.op("inverse", "projection" to proj, "e" to cible.getDouble("e"), "n" to cible.getDouble("n"))
            map.setTarget(doubleArrayOf(ll.getDouble("lat"), ll.getDouble("lon")))
        } catch (_: Releve.Erreur) { }
        info.text = "Implantation de $label…"
        renderActions()
    }

    private fun toast(msg: String) = Toast.makeText(this, msg, Toast.LENGTH_LONG).show()

    companion object {
        private const val EXPORT = 51
        private const val IMPORT_MBTILES = 45
    }
}
