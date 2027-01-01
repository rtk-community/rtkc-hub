package fr.rtkc.rover

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.database.sqlite.SQLiteException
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
 * Relevé et carte (`docs/rover/releve.md`). Carte IGN ou OSM,
 * position RTK avec sa qualité, Lambert-93 et altitude NGF ; couches de points, lignes et
 * surfaces avec attributs, enregistrées dans un GeoPackage ; mesure d'un point moyenné selon des
 * règles dites (un refus est expliqué) ; implantation d'un point.
 *
 * Tout le calcul (géodésie, moyenne, contrôle, GeoPackage, guidage) est fait par le cœur natif
 * (`Releve.call`) ; cet écran lit la position du service une fois par seconde.
 */
class ReleveActivity : Activity() {
    private enum class Mode { IDLE, POINT, SOMMETS, IMPLANTATION }

    private lateinit var prefs: Prefs
    private lateinit var map: TileMap
    private lateinit var status: TextView
    private lateinit var coords: TextView
    private lateinit var layerSpin: Spinner
    private lateinit var nouvelleCouche: Button
    private lateinit var info: TextView
    private lateinit var actions: LinearLayout
    private lateinit var fondBtn: Button
    private val reglagesCarte by lazy { getSharedPreferences("carte_releve", MODE_PRIVATE) }
    private fun cleMasques() = "masques_${prefs.projetActif}"
    private var versionFond = 0
    private val ui = Handler(Looper.getMainLooper())

    private var layers: List<JSONObject> = emptyList()
    private data class ObjetAffiche(val couche: JSONObject, val objet: JSONObject)
    private val objetsCarte = mutableMapOf<TileMap.Objet, ObjetAffiche>()
    private var mode = Mode.IDLE
    /** Époques du point ou du sommet en cours de mesure. */
    private var epochs = JSONArray()
    private lateinit var conditions: Conditions
    private var pointRepris = false
    private var cadence: Cadence? = null
    private var measuring = false
    private var lastUpdated = -1L
    /** Sommets validés de la ligne ou de la surface en cours (époques, et position moyenne). */
    private var vertices = TraceEnCours()
    private var lastPreview: JSONObject? = null
    /** Cible d'implantation (`cible` de l'opération `implanter`) et sa position pour la carte. */
    private var target: JSONObject? = null
    private var targetLabel = ""
    private var pendingExport: Pair<String, Any>? = null
    private val photos = PhotosReleve(this)
    private var saisieAttributs: SaisieAttributs? = null
    private var lireAttributs: (() -> Map<String, Any?>)? = null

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
        actionBar?.hide()
        if (prefs.projetActif != Projets.INITIAL && !Releve.projectFile(this).isFile) {
            toast("Projet indisponible. Retour au projet initial.")
            prefs.projetActif = Projets.INITIAL
        }
        setContentView(buildUi())
        if (map.horsLigne) chargerFond()
        try {
            val r = Releve.op("projet_ouvrir", "chemin" to Releve.projectFile(this).path)
            setLayers(r.optJSONArray("couches"))
        } catch (e: Releve.Erreur) {
            toast("projet : ${e.message}")
        }
        val retenu = lastNonConfigurationInstance as? SaisieAttributs
        val couche = layers.firstOrNull { it.optString("nom") == retenu?.couche }
        if (retenu != null && couche != null && retenu.projet == Releve.projectFile(this)) {
            layerSpin.setSelection(layers.indexOf(couche))
            conditions = retenu.parametres
            mode = if (couche.optString("geometrie") == "point") Mode.POINT else Mode.SOMMETS
            renderActions()
            attributesDialog(couche, retenu, restaure = true)
        } else if (savedInstanceState?.getBoolean("attributs_ouverts") == true) {
            toast("Formulaire interrompu. Les attributs et les photos non enregistrés ont été perdus.")
        }
    }

    override fun onRetainNonConfigurationInstance(): Any? =
        saisieAttributs?.also {
            it.valeurs = lireAttributs?.invoke() ?: it.valeurs
            it.actualiser = null
        }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putBoolean("attributs_ouverts", saisieAttributs != null)
    }

    override fun onResume() {
        super.onResume()
        ui.post(tick)
    }

    override fun onPause() {
        ui.removeCallbacks(tick)
        if (cadence != null && measuring) pauseAuto("Écran quitté")
        if (mode == Mode.POINT && epochs.length() > 0) sauvegarder()
        super.onPause()
    }

    // ------------------------------------------------------------------ écran

    override fun onDestroy() {
        libererFond()
        super.onDestroy()
    }

    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    private val disposition by lazy {
        val c = resources.configuration
        DispositionTerrain(c.screenWidthDp, c.screenHeightDp, c.fontScale)
    }

    private fun defilable(contenu: View, maximum: Int? = null) = object : ScrollView(this) {
        init { addView(contenu) }
        override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
            val limite = if (maximum == null) heightMeasureSpec else MeasureSpec.makeMeasureSpec(
                minOf(dp(maximum), MeasureSpec.getSize(heightMeasureSpec)), MeasureSpec.AT_MOST,
            )
            super.onMeasure(widthMeasureSpec, limite)
        }
    }

    private fun button(label: String, onClick: () -> Unit) = Button(this).apply {
        minWidth = dp(48)
        minimumWidth = dp(48)
        minHeight = dp(48)
        minimumHeight = dp(48)
        setPadding(dp(8), dp(6), dp(8), dp(6))
        setTextColor(android.content.res.ColorStateList(
            arrayOf(intArrayOf(-android.R.attr.state_enabled), intArrayOf()),
            intArrayOf(Color.rgb(85, 100, 96), Color.rgb(19, 65, 54)),
        ))
        backgroundTintList = android.content.res.ColorStateList.valueOf(Color.rgb(231, 242, 238))
        text = label
        isAllCaps = false
        setOnClickListener { onClick() }
    }

    private fun choisirProjet() {
        if (mode != Mode.IDLE) return toast("Terminez ou annulez le relevé en cours.")
        val actuel = Releve.projectFile(this)
        val noms = Projets.disponibles(Projets.racine(actuel))
        val actions = listOf("Nouveau projet…", "Nouveau avec les couches de ce projet…")
        AlertDialog.Builder(this)
            .setTitle("Projets · ${prefs.projetActif}")
            .setItems((actions + noms).toTypedArray()) { _, i ->
                if (i < actions.size) {
                    nouveauProjet(i == 1)
                } else {
                    val nom = noms[i - actions.size]
                    if (nom == prefs.projetActif) return@setItems
                    val f = Projets.fichier(Projets.racine(actuel), nom)
                    if (!f.isFile) return@setItems toast("Projet indisponible.")
                    try {
                        Projets.ouvrir(f)
                        prefs.projetActif = nom
                        recreate()
                    } catch (e: Releve.Erreur) { toast(e.message ?: "Ouverture impossible") }
                }
            }
            .setNegativeButton("Retour", null)
            .show()
    }

    private fun nouveauProjet(avecModele: Boolean) {
        val nom = EditText(this).apply { hint = "Nom du projet"; isSingleLine = true }
        val boite = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(8))
            addView(nom)
        }
        val choix = if (!avecModele) emptyList() else layers.map { l ->
            CheckBox(this).apply {
                text = l.getString("nom")
                isChecked = true
                boite.addView(this)
            }
        }
        val dialogue = AlertDialog.Builder(this)
            .setTitle(if (avecModele) "Copier les couches sans les objets" else "Projet vide")
            .setView(ScrollView(this).apply { addView(boite) })
            .setPositiveButton("Créer", null)
            .setNegativeButton("Annuler", null)
            .show()
        dialogue.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
            val modeles = choix.mapIndexedNotNull { i, case -> layers[i].takeIf { case.isChecked } }
            try {
                val projet = Projets.creer(Releve.projectFile(this), nom.text.toString(), modeles)
                prefs.projetActif = projet.nameWithoutExtension
                dialogue.dismiss()
                recreate()
            } catch (e: Exception) {
                nom.error = e.message ?: "Création impossible"
            }
        }
    }

    private fun buildUi(): View {
        status = TextView(this).apply {
            textSize = 15f
            maxWidth = dp(disposition.largeurEtat)
            elevation = dp(3).toFloat()
            minimumHeight = dp(48)
            isFocusable = true
            setOnClickListener {
                if (cadence != null && measuring && mode == Mode.SOMMETS) pauseAuto("Diagnostic")
                AssistantTerrain(this@ReleveActivity).ouvrir()
            }
            setTypeface(typeface, Typeface.BOLD)
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
            setPadding(dp(8), dp(6), dp(8), dp(6))
        }
        coords = TextView(this).apply {
            textSize = 13f
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
            setPadding(dp(8), 0, dp(8), dp(6))
        }
        val head = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(button("Projet · ${prefs.projetActif} ▾") { choisirProjet() }.apply {
                contentDescription = "Changer de projet. Projet actif ${prefs.projetActif}"
                maxLines = 1
                ellipsize = android.text.TextUtils.TruncateAt.END
            })
            addView(coords)
        }
        map = TileMap(this).apply {
            horsLigne = prefs.releveFond == MbTiles.SOURCE
            val choix = if (horsLigne) reglagesCarte.getString("fond_en_ligne", null) else prefs.releveFond
            base = TileMap.Source.fonds.firstOrNull { it.name.equals(choix, true) } ?: TileMap.Source.PLAN
            cadastre = prefs.releveCadastre
            val choisis = reglagesCarte.getStringSet("reseaux", emptySet()).orEmpty()
            reseaux = ReseauCarte.entries.filterTo(mutableSetOf()) { it.name in choisis }
            couchesMasquees = reglagesCarte.getStringSet(cleMasques(), emptySet()).orEmpty()
            onLongPress = { la, lo -> askStakeoutAt(la, lo) }
            onSelection = { afficherSelectionCarte(it) }
        }
        fondBtn = button(if (map.horsLigne) "Fond hors ligne" else map.base.label) { choisirFond() }
        val tools = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(button("Suivre") { map.follow() }.apply { contentDescription = "Recentrer et suivre le rover" })
            if (disposition.outilsCompacts) {
                addView(button("Carte…") {
                    AlertDialog.Builder(this@ReleveActivity)
                        .setTitle("Affichage de la carte")
                        .setItems(arrayOf("Fond · ${fondBtn.text}", "Couches visibles…")) { _, i ->
                            if (i == 1) choisirCouches()
                            else if (fondBtn.isEnabled) fondBtn.performClick()
                            else toast("Chargement en cours")
                        }.show()
                })
            } else {
                addView(fondBtn)
                addView(button("Couches") { choisirCouches() })
            }
        }
        val mapBox = FrameLayout(this).apply {
            addView(map)
            addView(defilable(status, maxOf(60, disposition.hauteur / 5)), FrameLayout.LayoutParams(
                -2, -2, Gravity.START or Gravity.TOP,
            ).apply { setMargins(dp(6), dp(6), dp(6), dp(6)) })
            addView(defilable(tools), FrameLayout.LayoutParams(
                dp(disposition.largeurOutils), ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP or Gravity.END,
            ).apply { setMargins(dp(4), dp(4), dp(4), dp(4)) })
        }
        layerSpin = Spinner(this)
        layerSpin.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
            override fun onItemSelected(p: AdapterView<*>?, v: View?, pos: Int, id: Long) {
                layers.getOrNull(pos)?.let { prefs.releveCouche = it.optString("nom") }
                if (mode == Mode.IDLE) renderActions()
            }

            override fun onNothingSelected(p: AdapterView<*>?) {}
        }
        nouvelleCouche = button("+") { createLayerDialog() }.apply {
            contentDescription = "Créer une couche"
            textSize = 21f
        }
        layerSpin.minimumHeight = dp(48)
        val layerRow = LinearLayout(this).apply {
            gravity = Gravity.CENTER_VERTICAL
            layerSpin.contentDescription = "Couche active"
            if (!disposition.empiler) addView(layerSpin, LinearLayout.LayoutParams(0, -2, 1f))
            addView(button("Objets") { consulterCouche() }.apply {
                contentDescription = "Consulter les objets de la couche active"
            }, LinearLayout.LayoutParams(if (disposition.empiler) 0 else -2, -2, if (disposition.empiler) 1f else 0f))
            addView(nouvelleCouche)
            addView(button("⋯") { moreMenu() }.apply { contentDescription = "Autres actions du relevé" })
        }
        info = TextView(this).apply {
            textSize = 15f
            setTextColor(Color.rgb(30, 55, 50))
            setPadding(dp(4), dp(6), dp(4), dp(8))
        }
        actions = LinearLayout(this).apply {
            orientation = if (disposition.empiler) LinearLayout.VERTICAL else LinearLayout.HORIZONTAL
        }
        val panel = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(8), dp(4), dp(8), dp(6))
            setBackgroundColor(Color.WHITE)
            if (disposition.empiler) addView(layerSpin)
            addView(layerRow)
            addView(info)
            addView(actions)
        }
        val screen = LinearLayout(this).apply {
            setBackgroundColor(Color.WHITE)
            if (disposition.lateral) {
                orientation = LinearLayout.HORIZONTAL
                addView(mapBox, LinearLayout.LayoutParams(0, -1, 1f))
                val outils = LinearLayout(this@ReleveActivity).apply {
                    orientation = LinearLayout.VERTICAL
                    addView(head)
                    addView(panel)
                }
                addView(defilable(outils), LinearLayout.LayoutParams(dp(disposition.panneau), -1))
            } else {
                orientation = LinearLayout.VERTICAL
                addView(defilable(head, disposition.enteteMax))
                addView(mapBox, LinearLayout.LayoutParams(-1, 0, 1f))
                addView(defilable(panel, disposition.commandesMax))
            }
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
        val sources = TileMap.Source.fonds
        val options = sources.map { if (!map.horsLigne && map.base == it) "${it.label} ✓" else it.label }.toMutableList()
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

    private fun choisirCouches() {
        val horsLigne = map.horsLigne
        val reseaux = if (horsLigne) emptyList() else ReseauCarte.entries
        val couches = layers.map {
            val nom = it.getString("nom")
            val titre = if (it.isNull("titre")) nom else it.optString("titre", nom)
            nom to titre.ifBlank { nom }
        }
        val externes = if (horsLigne) emptyList() else listOf("Cadastre") + reseaux.map { it.label }
        val noms = externes + couches.map { it.second }
        if (noms.isEmpty()) return toast("Aucune couche de relevé dans ce projet.")
        val visibles = BooleanArray(noms.size)
        if (!horsLigne) {
            visibles[0] = map.cadastre
            reseaux.forEachIndexed { index, reseau -> visibles[index + 1] = reseau in map.reseaux }
        }
        couches.forEachIndexed { index, couche -> visibles[externes.size + index] = couche.first !in map.couchesMasquees }
        val cle = cleMasques()
        AlertDialog.Builder(this)
            .setTitle(if (horsLigne) "Couches visibles hors ligne" else "Couches visibles")
            .setMultiChoiceItems(noms.toTypedArray(), visibles) { _, i, visible -> visibles[i] = visible }
            .setNegativeButton("Annuler", null)
            .setPositiveButton("Appliquer") { _, _ ->
                if (cle != cleMasques()) return@setPositiveButton
                val edition = reglagesCarte.edit()
                if (!horsLigne) {
                    map.cadastre = visibles[0]
                    prefs.releveCadastre = map.cadastre
                    map.reseaux = reseaux.filterIndexed { i, _ -> visibles[i + 1] }.toSet()
                    edition.putStringSet("reseaux", map.reseaux.mapTo(HashSet()) { it.name })
                }
                map.couchesMasquees = couches.mapIndexedNotNull { i, couche ->
                    couche.first.takeUnless { visibles[externes.size + i] }
                }.toSet()
                edition.putStringSet(cle, map.couchesMasquees).apply()
            }
            .show()
    }

    private fun utiliserFondEnLigne(source: TileMap.Source) {
        libererFond()
        map.base = source
        map.horsLigne = false
        prefs.releveFond = source.name
        reglagesCarte.edit().putString("fond_en_ligne", source.name).apply()
        fondBtn.text = source.label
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
                MbTiles.ouvrir(fichier)
            }
            ui.post {
                if (isDestroyed || isFinishing || version != versionFond) {
                    resultat.getOrNull()?.let { fond -> MbTiles.fichiers.execute { fond.close() } }
                    return@post
                }
                fondBtn.isEnabled = true
                resultat.onSuccess { fond ->
                    libererFond()
                    reglagesCarte.edit().putString("fond_en_ligne", map.base.name).apply()
                    prefs.releveFond = MbTiles.SOURCE
                    map.horsLigne = true
                    map.montrerFondLocal(fond)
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
        !ok -> Color.rgb(70, 86, 90)
        q == "fixed" -> Color.rgb(31, 111, 92)
        q == "float" -> Color.rgb(134, 80, 0)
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
        objetsCarte.clear()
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
                val ref = TileMap.Objet(l.getString("nom"), o.getLong("fid"))
                objetsCarte[ref] = ObjetAffiche(l, o)
                shapes += TileMap.Shape(ref, o.optString("geometrie"), pts, label, palette[i % palette.size])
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
            !s.running -> "Rover arrêté"
            !ok && stale && fix != null -> "Position périmée"
            !ok -> "Pas de position"
            else -> Quality.label(q) + sigmaText(fix)
        }
        status.append("\nOSNMA · " + StatutGalileo.texte(s.status.takeIf { s.running }) + "  ›")
        status.contentDescription = "${status.text}. Ouvrir le diagnostic GNSS et Hub"
        val fr = p?.optJSONObject("fr")
        coords.text = if (ok) Releve.frLine(fr) else s.link
        status.background = GradientDrawable().apply { cornerRadius = dp(12).toFloat(); setColor(color(q, ok)) }
        coords.setBackgroundColor(color(q, ok))
        if (ok) {
            val acc = if (!fix.isNull("sigma_lat_m") && !fix.isNull("sigma_lon_m")) {
                hypot(fix.getDouble("sigma_lat_m"), fix.getDouble("sigma_lon_m"))
            } else {
                0.0
            }
            map.setPosition(fix.getDouble("lat"), fix.getDouble("lon"), acc, color(q, true))
        } else {
            map.setPosition(null, null, 0.0, Color.GRAY)
        }
        when (mode) {
            Mode.POINT, Mode.SOMMETS -> if (measuring) {
                val auto = cadence
                if (auto == null) collect(fix, ok, p)
                else if (ok) {
                    if (auto.premiere && vertices.size == 0) conditions = conditions.copy(base = base(p))
                    if (conditions.memeBase(base(p))) collectAuto(auto, fix)
                    else pauseAuto("Base différente")
                }
                else pauseAuto("Position indisponible")
            }
            Mode.IMPLANTATION -> guide(fix, ok)
            Mode.IDLE -> {}
        }
    }

    private fun sigmaText(fix: JSONObject): String {
        if (fix.isNull("sigma_lat_m") || fix.isNull("sigma_lon_m")) return ""
        val h = hypot(fix.getDouble("sigma_lat_m"), fix.getDouble("sigma_lon_m")) * 100
        return "  ·  ± ${Releve.fmt(h, 1)} cm"
    }

    private fun choisirCadence() {
        val distance = RadioButton(this).apply { text = "Distance en mètres"; id = View.generateViewId() }
        val temps = RadioButton(this).apply { text = "Intervalle en secondes"; id = View.generateViewId() }
        val valeur = EditText(this).apply {
            inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
            setText("5")
        }
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(8))
            addView(RadioGroup(this@ReleveActivity).apply {
                addView(distance)
                addView(temps)
                check(distance.id)
            })
            addView(valeur)
            addView(TextView(this@ReleveActivity).apply {
                text = "Chaque sommet doit respecter les règles du relevé. " +
                    "À chaque seuil, restez sur place le temps des époques requises. Un refus met le tracé en pause."
            })
        }
        AlertDialog.Builder(this).setTitle("Sommets automatiques")
            .setView(ScrollView(this).apply { addView(box) })
            .setNegativeButton("Retour", null)
            .setPositiveButton("Démarrer") { _, _ ->
                val v = Releve.saisiePositive(valeur.text.toString())
                val min = if (distance.isChecked) 0.01 else 1.0
                if (v == null || !v.isFinite() || v < min) return@setPositiveButton toast("Minimum 0,01 m ou 1 s")
                val regles = if (mode == Mode.IDLE) Releve.rules(prefs) else conditions.regles
                cadence = Cadence(distance.isChecked, v, regles)
                startMeasure(Mode.SOMMETS)
                if (!measuring) cadence = null
            }.show()
    }

    private fun pauseAuto(raison: String) {
        measuring = false
        cadence?.reprendre()
        info.text = "$raison · pause · ${vertices.size} sommet(s)"
        renderActions()
    }

    private fun collectAuto(auto: Cadence, fix: JSONObject) {
        try {
            val s = auto.traiter(fix, vertices.dernierePosition(), { ep ->
                Releve.op("moyenne", "epoques" to ep, "regles" to conditions.regles,
                    "hauteur_instrument" to conditions.hauteur).getJSONObject("moyenne")
            }) { depart, m ->
                val resultat = FloatArray(1)
                android.location.Location.distanceBetween(depart[0], depart[1], m.getDouble("lat"), m.getDouble("lon"), resultat)
                resultat[0].toDouble()
            }
            if (s != null) {
                vertices.ajouter(s.mesures, s.moyenne)
                sauvegarder()
                map.setDraft(vertices.positions(), currentLayer()?.getString("geometrie") ?: "ligne")
            }
            val unite = if (auto.distance) "m" else "s"
            info.text = "Auto · ${Releve.fmt(auto.seuil, 2)} $unite · ${vertices.size} sommet(s)"
        } catch (e: Exception) {
            pauseAuto(e.message ?: "Mesure impossible")
        }
    }

    private fun collect(fix: JSONObject?, ok: Boolean, p: JSONObject?) {
        if (pointRepris) return // Ne pas mélanger deux occupations du même point.
        if (ok && fix != null) {
            val u = fix.optLong("updated_ms", -1)
            if (u != lastUpdated) {
                if (!verifierBase(p)) {
                    info.text = "Base différente · acquisition suspendue. Terminez ou annulez le relevé."
                    return
                }
                lastUpdated = u
                Releve.epoch(fix)?.let {
                    epochs.put(it)
                    if (mode == Mode.POINT && (epochs.length() == 1 || epochs.length() % 5 == 0)) sauvegarder()
                }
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
                "moyenne", "epoques" to epochs, "hauteur_instrument" to conditions.hauteur,
                "regles" to conditions.regles,
            )
            val m = r.getJSONObject("moyenne")
            lastPreview = m
            val which = if (mode == Mode.SOMMETS) "Sommet ${vertices.size + 1}" else "Point"
            info.text = Releve.texteMesure(which, m, alerts)
        } catch (e: Releve.Erreur) {
            lastPreview = null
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
        // Les époques et les sommets appartiennent à la couche choisie au départ.
        val libre = mode != Mode.POINT && mode != Mode.SOMMETS
        layerSpin.isEnabled = libre
        layerSpin.contentDescription = currentLayer()?.let {
            "Couche active · " + (it.optString("titre").takeUnless { titre -> it.isNull("titre") || titre.isBlank() } ?: it.optString("nom"))
        } ?: "Aucune couche"
        nouvelleCouche.isEnabled = libre
        actions.removeAllViews()
        info.textSize = 15f
        val l = currentLayer()
        fun add(b: Button) {
            if (actions.childCount == 0) {
                b.setTextColor(Color.WHITE)
                b.backgroundTintList = android.content.res.ColorStateList.valueOf(Color.rgb(31, 111, 92))
                b.setTypeface(Typeface.DEFAULT, Typeface.BOLD)
            }
            val params = if (disposition.empiler) LinearLayout.LayoutParams(-1, -2)
                else LinearLayout.LayoutParams(0, -2, 1f)
            actions.addView(b, params)
        }
        when (mode) {
            Mode.IDLE -> {
                if (l == null) {
                    info.text = "Créez une couche avec « + » pour relever des points, des lignes ou des surfaces. " +
                        "Appui long sur la carte : implanter un point."
                } else {
                    info.text = "Règles : ${Releve.rulesText(prefs)} ; hauteur d'instrument ${Releve.fmt(prefs.instrumentHeight, 3)} m"
                    val f = fichierBrouillon(l)
                    if (f.isFile || java.io.File(f.path + ".bak").isFile) {
                        val date = SimpleDateFormat("dd/MM HH:mm", Locale.FRANCE).format(Date(f.lastModified()))
                        info.text = "Relevé en attente · $date"
                        add(button("Reprendre") { reprendre(l) })
                        add(button("Effacer") { effacer(l) })
                        return
                    }
                    when (l.optString("geometrie")) {
                        "point" -> add(button("Mesurer un point") { startMeasure(Mode.POINT) })
                        else -> {
                            add(button("À la canne") { vertices.clear(); startMeasure(Mode.SOMMETS) })
                            add(button("Auto…") { choisirCadence() })
                        }
                    }
                }
                add(button("Implanter") { stakeoutMenu() })
            }
            Mode.POINT -> {
                add(button("Enregistrer") { savePoint() })
                add(button("Annuler") { stopAll() })
            }
            Mode.SOMMETS -> {
                if (cadence != null && measuring) {
                    add(button("Pause") { pauseAuto("Mesure interrompue") })
                    return
                }
                when {
                    measuring -> add(button("+ Sommet") { validateVertex() }.apply {
                        contentDescription = "Valider le sommet ${vertices.size + 1}"
                    })
                    cadence != null -> add(button("Reprendre auto") { startMeasure(Mode.SOMMETS) })
                    else -> add(button("Mesurer") { startMeasure(Mode.SOMMETS) }.apply {
                        contentDescription = "Mesurer le sommet ${vertices.size + 1}"
                    })
                }
                if (l != null && vertices.complet(l.getString("geometrie"))) {
                    add(button("Terminer") { finishShape() })
                }
                if (vertices.size > 0) {
                    actions.addView(button("−") { retirerSommet(vertices.size - 1) }.apply {
                        setPadding(0, 0, 0, 0)
                        contentDescription = "Retirer le dernier sommet"
                    }, LinearLayout.LayoutParams(dp(48), ViewGroup.LayoutParams.WRAP_CONTENT))
                }
                add(button("Tracé…") { annulerTrace() })
            }
            Mode.IMPLANTATION -> add(button("Arrêter l'implantation") { stopAll() })
        }
    }

    private fun fichierBrouillon(l: JSONObject) =
        Brouillon.fichier(filesDir, Releve.projectFile(this), l.getString("nom"))

    private fun supprimerBrouillon(l: JSONObject) {
        android.util.AtomicFile(fichierBrouillon(l)).delete()
    }

    private fun effacer(l: JSONObject) {
        AlertDialog.Builder(this)
            .setTitle("Abandonner ce relevé en attente ?")
            .setPositiveButton("Effacer") { _, _ -> supprimerBrouillon(l); renderActions() }
            .setNegativeButton("Retour", null)
            .show()
    }

    private fun sauvegarder() {
        val l = currentLayer() ?: return
        val mesures = if (mode == Mode.POINT) JSONArray().put(epochs) else vertices.mesures()
        if (mesures.length() == 0) return supprimerBrouillon(l)
        try {
            Brouillon(conditions, mesures).ecrire(fichierBrouillon(l), l)
        } catch (e: Exception) {
            toast("Brouillon non sauvegardé : ${e.message}")
        }
    }

    private fun reprendre(l: JSONObject, confirmer: Boolean = false) {
        try {
            val f = android.util.AtomicFile(fichierBrouillon(l))
            val b = Brouillon.lire(f.readFully().toString(Charsets.UTF_8), l)
            if (!confirmer && b.coucheModifiee(l)) {
                AlertDialog.Builder(this).setTitle("Couche modifiée depuis la sauvegarde")
                    .setMessage("Le relevé a peut-être déjà été enregistré. Vérifiez la couche avant de reprendre.")
                    .setNegativeButton("Retour", null)
                    .setPositiveButton("Reprendre malgré tout") { _, _ -> reprendre(l, true) }.show()
                return
            }
            val point = l.getString("geometrie") == "point"
            val trace = TraceEnCours()
            // Vérifier toute la géométrie avant de remplacer l’état de l’écran.
            for (i in 0 until b.mesures.length()) {
                val ep = b.mesures.getJSONArray(i)
                val m = Releve.op("moyenne", "epoques" to ep, "regles" to b.conditions.regles,
                    "hauteur_instrument" to b.conditions.hauteur).getJSONObject("moyenne")
                trace.ajouter(ep, m)
            }
            conditions = b.conditions
            mode = if (point) Mode.POINT else Mode.SOMMETS
            pointRepris = point
            measuring = false
            epochs = if (point) b.mesures.getJSONArray(0) else JSONArray()
            vertices = if (point) TraceEnCours() else trace
            val pts = trace.positions()
            map.centerOn(pts.last()[0], pts.last()[1])
            map.setDraft(pts, l.getString("geometrie"))
            info.text = (if (point) "Point en attente · ${epochs.length()} époque(s)" else "${vertices.size} sommet(s) validé(s)") +
                " · réglages du relevé · hauteur ${Releve.fmt(conditions.hauteur, 3)} m"
            renderActions()
        } catch (e: Exception) {
            toast("Reprise impossible : ${e.message}")
        }
    }

    private fun annulerTrace() {
        val actions = mutableListOf<Pair<String, () -> Unit>>()
        if (measuring) actions += "Annuler la mesure en cours" to {
            preparerSommetSuivant()
            renderActions()
        }
        if (vertices.size > 1) actions += "Choisir un sommet à retirer…" to ::choisirSommetARetirer
        if (!measuring && cadence != null) actions += "Passer à la canne" to {
            cadence = null
            preparerSommetSuivant()
            renderActions()
        }
        if (!measuring && cadence == null) actions += "Configurer les sommets automatiques…" to ::choisirCadence
        actions += "Abandonner le tracé…" to {
            AlertDialog.Builder(this)
                .setTitle("Abandonner tout le tracé ?")
                .setNegativeButton("Garder", null)
                .setPositiveButton("Abandonner") { _, _ -> stopAll() }
                .show()
        }
        AlertDialog.Builder(this)
            .setTitle("Tracé en cours")
            .setItems(actions.map { it.first }.toTypedArray()) { _, i -> actions[i].second() }
            .setNegativeButton("Retour", null)
            .show()
    }

    private fun choisirSommetARetirer() {
        val libelles = vertices.positions().mapIndexed { i, p ->
            "Sommet ${i + 1} · ${Releve.fmt(p[0], 6)}° · ${Releve.fmt(p[1], 6)}°"
        }
        AlertDialog.Builder(this)
            .setTitle("Retirer quel sommet ?")
            .setItems(libelles.toTypedArray()) { _, i -> retirerSommet(i) }
            .setNegativeButton("Retour", null)
            .show()
    }

    private fun retirerSommet(index: Int) {
        if (!vertices.retirer(index)) return
        preparerSommetSuivant()
        sauvegarder()
        map.setDraft(vertices.positions(), currentLayer()?.optString("geometrie") ?: "ligne")
        renderActions()
    }

    private fun preparerSommetSuivant() {
        measuring = false
        epochs = JSONArray()
        lastPreview = null
        cadence?.reprendre()
        info.text = "${vertices.size} sommet(s) validé(s) · Placez-vous au sommet suivant."
    }

    private fun startMeasure(m: Mode) {
        if (!RoverService.snapshot.running) {
            toast("démarrer d'abord le rover (écran principal)")
            return
        }
        if (mode == Mode.IDLE || m == Mode.POINT) {
            conditions = Conditions(prefs.instrumentHeight.coerceAtLeast(0.0), Releve.rules(prefs), base())
        }
        pointRepris = false
        mode = m
        epochs = JSONArray()
        // Une nouvelle occupation commence avec une époque qui suit l'appui sur Mesurer.
        lastUpdated = if (m == Mode.SOMMETS)
            RoverService.snapshot.position?.optJSONObject("fix")?.optLong("updated_ms", -1L) ?: -1L
        else -1L
        lastPreview = null
        measuring = true
        info.text = "Mesure en cours…"
        renderActions()
    }

    private fun stopAll() {
        cadence = null
        if (mode == Mode.POINT || mode == Mode.SOMMETS) currentLayer()?.let(::supprimerBrouillon)
        pointRepris = false
        mode = Mode.IDLE
        measuring = false
        vertices.clear()
        target = null
        map.setTarget(null)
        map.setDraft(emptyList(), "ligne")
        renderActions()
    }

    private fun verifierBase(position: JSONObject?): Boolean {
        val source = base(position)
        if (epochs.length() == 0 && vertices.size == 0) conditions = conditions.copy(base = source)
        return conditions.memeBase(source)
    }

    private fun base(position: JSONObject? = RoverService.snapshot.position): JSONObject {
        val c = position?.optJSONObject("corrections")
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
        sauvegarder()
        val snapshot = JSONArray(epochs.toString())
        ouvrirAttributs(l, JSONArray().put(snapshot))
    }

    private fun validateVertex() {
        if (!measuring || cadence != null) return
        val s = RoverService.snapshot
        val p = s.position
        if (!s.running || p?.optBoolean("stale", true) != false || p.optJSONObject("fix")?.optBoolean("valid") != true) {
            return toast("Attendez une position récente pour valider le sommet.")
        }
        if (!conditions.memeBase(base(p))) {
            return toast("Base différente. Revenez à la base du tracé ou terminez le relevé.")
        }
        if (epochs.length() == 0) {
            toast("aucune époque pour ce sommet")
            return
        }
        val m = lastPreview ?: return toast("attendre une mesure valide")
        val refus = m.optJSONArray("refus")
        // Figer la mesure pendant que le choix de garder un sommet refusé est affiché.
        measuring = false
        val keep = {
            vertices.ajouter(epochs, m)
            sauvegarder()
            map.setDraft(vertices.positions(), currentLayer()?.optString("geometrie") ?: "ligne")
            preparerSommetSuivant()
            renderActions()
        }
        if (refus != null && refus.length() > 0) {
            AlertDialog.Builder(this)
                .setTitle("Sommet refusé par les règles")
                .setMessage((0 until refus.length()).joinToString("\n") { refus.getString(it) } +
                    "\n\nContinuer la mesure, ou garder ce sommet tel quel ? (l'objet sera alors refusé à l'enregistrement, sauf choix contraire)")
                .setPositiveButton("Continuer la mesure") { _, _ -> measuring = true }
                .setOnCancelListener { measuring = true }
                .setNegativeButton("Garder") { _, _ -> keep() }
                .show()
        } else {
            keep()
        }
    }

    private fun finishShape() {
        val l = currentLayer() ?: return
        val mesures = vertices.mesuresFinales(l.getString("geometrie"))
            ?: return toast("Validez d'abord les sommets nécessaires.")
        preparerSommetSuivant()
        renderActions()
        ouvrirAttributs(l, mesures)
    }

    private fun ouvrirAttributs(l: JSONObject, sommets: JSONArray) {
        attributesDialog(l, SaisieAttributs(Releve.projectFile(this), l.getString("nom"), sommets, conditions))
    }

    private fun addObject(l: JSONObject, saisie: SaisieAttributs, attrs: JSONObject, accept: Boolean, restaure: Boolean) {
        try {
            val r = Releve.op(
                "objet_ajouter", "couche" to l.optString("nom"), "sommets" to saisie.sommets,
                "hauteur_instrument" to saisie.parametres.hauteur, "regles" to saisie.parametres.regles,
                "attributs" to attrs, "base" to saisie.parametres.base, "accepter_refus" to accept,
            )
            toast("enregistré (n° ${r.optLong("fid")})")
            stopAll()
            refreshLayers()
        } catch (e: Releve.Erreur) {
            // Le moteur peut échouer lors de la copie de la photo après le commit SQLite.
            val fid = runCatching { photos.fidPhotoEnregistree(saisie.projet, saisie.couche, attrs) }.getOrNull()
            if (fid != null) {
                toast("Objet n° $fid enregistré avec ses photos dans le GeoPackage. Copie externe indisponible.")
                stopAll()
                refreshLayers()
                return
            }
            val msg = e.message ?: ""
            if (Releve.proposerEnregistrementForce(msg, accept)) {
                AlertDialog.Builder(this)
                    .setTitle("Point refusé")
                    .setMessage("$msg\n\nL'enregistrer quand même ? Sa qualité restera écrite avec lui.")
                    .setPositiveButton("Reprendre la mesure") { _, _ ->
                        if (restaure) attributesDialog(l, saisie, true)
                        else if (mode == Mode.POINT) startMeasure(Mode.POINT) else renderActions()
                    }
                    .setNegativeButton("Enregistrer quand même") { _, _ -> addObject(l, saisie, attrs, true, restaure) }
                    .show()
            } else {
                AlertDialog.Builder(this).setTitle("Enregistrement impossible").setMessage(msg)
                    .setPositiveButton("OK") { _, _ ->
                        if (Releve.fields(l).isNotEmpty()) attributesDialog(l, saisie, restaure)
                        else if (mode == Mode.POINT) measuring = true
                    }.show()
            }
        }
    }

    // ------------------------------------------------------------------ attributs

    private fun attributesDialog(l: JSONObject, saisie: SaisieAttributs, restaure: Boolean = false) {
        val fields = Releve.fields(l)
        if (fields.isEmpty()) {
            addObject(l, saisie, JSONObject(), false, restaure)
            return
        }
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(8))
        }
        saisieAttributs = saisie
        val readers = ArrayList<Pair<String, () -> Any?>>()
        val actualiserPhotos = mutableListOf<() -> Unit>()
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
                    sp.setSelection(items.indexOf(saisie.valeurs[name]).coerceAtLeast(0))
                    box.addView(sp)
                    readers += name to { if (sp.selectedItemPosition > 0) items[sp.selectedItemPosition] else null }
                }
                "case" -> {
                    val cb = CheckBox(this).apply { text = "oui"; isChecked = saisie.valeurs[name] == true }
                    box.addView(cb)
                    readers += name to { cb.isChecked }
                }
                "photo" -> actualiserPhotos += photos.champ(box, label, name, saisie)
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
                    if (name in saisie.valeurs) ed.setText(saisie.valeurs[name] as? String)
                    box.addView(ed)
                    readers += name to { ed.text.toString() }
                }
            }
        }
        fun annuler() {
            if (restaure) stopAll() else if (mode == Mode.POINT) measuring = true
        }
        lireAttributs = { readers.associate { (nom, lire) -> nom to lire() } }
        val dialogue = AlertDialog.Builder(this)
            .setTitle("Attributs")
            .setView(ScrollView(this).apply { addView(box) })
            .setPositiveButton("Enregistrer", null)
            .setNegativeButton(if (restaure) "Abandonner la saisie" else "Annuler") { _, _ -> annuler() }
            .create()
        dialogue.setOnCancelListener { annuler() }
        dialogue.setOnDismissListener {
            if (saisieAttributs === saisie && !isChangingConfigurations) {
                saisie.actualiser = null
                saisie.demande = null
                saisieAttributs = null
                lireAttributs = null
            }
        }
        dialogue.show()
        saisie.actualiser = {
            actualiserPhotos.forEach { it() }
            dialogue.getButton(AlertDialog.BUTTON_POSITIVE).isEnabled = saisie.demande == null
            dialogue.getButton(AlertDialog.BUTTON_NEGATIVE).isEnabled = saisie.demande == null
            dialogue.setCancelable(saisie.demande == null && !restaure)
            saisie.erreur?.let { toast(it); saisie.erreur = null }
        }
        saisie.actualiser?.invoke()
        dialogue.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
            val manque = fields.firstOrNull {
                it.optString("type") == "photo" && it.optBoolean("obligatoire") && !saisie.photos.containsKey(it.getString("nom"))
            }
            if (manque != null) {
                toast("Photo obligatoire pour « ${manque.optString("titre", manque.getString("nom"))} »")
            } else {
                saisie.valeurs = lireAttributs?.invoke().orEmpty()
                val o = JSONObject()
                saisie.valeurs.forEach { (k, v) ->
                    val valeur = if (v is String) v.trim().ifEmpty { null } else v
                    if (valeur != null) o.put(k, valeur)
                }
                saisie.photos.forEach { (k, octets) -> o.put(k, PhotoReleve.attribut(octets)) }
                saisie.actualiser = null
                saisieAttributs = null
                lireAttributs = null
                dialogue.dismiss()
                addObject(l, saisie, o, false, restaure)
            }
        }
    }

    // ------------------------------------------------------------------ couches

    private fun createLayerDialog() {
        val modeles = ModeleCouche.entries
        val titres = listOf("Couche personnalisée") + modeles.map {
            "${it.titre} · ${Releve.geometryLabel(it.geometrie)}"
        }
        AlertDialog.Builder(this)
            .setTitle("Nouvelle couche")
            .setItems(titres.toTypedArray()) { _, i -> configurerCouche(modeles.getOrNull(i - 1)) }
            .setNegativeButton("Retour", null)
            .show()
    }

    private fun configurerCouche(modele: ModeleCouche?) {
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(8))
        }
        val title = EditText(this).apply {
            hint = "Titre de la couche"
            setText(modele?.titre.orEmpty())
        }
        val geom = RadioGroup(this).apply { orientation = LinearLayout.HORIZONTAL }
        val kinds = listOf("point" to "Points", "ligne" to "Lignes", "surface" to "Surfaces")
        for ((i, k) in kinds.withIndex()) {
            geom.addView(RadioButton(this).apply { id = 1000 + i; text = k.second })
        }
        geom.check(1000 + kinds.indexOfFirst { it.first == modele?.geometrie }.coerceAtLeast(0))
        box.addView(title)
        box.addView(geom)
        box.addView(TextView(this).apply { text = "Champs"; setPadding(0, dp(10), 0, 0); setTypeface(typeface, Typeface.BOLD) })
        val types = listOf("texte", "nombre", "entier", "liste", "case", "date", "photo")
        val rows = ArrayList<FieldRow>()
        val list = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        box.addView(list)
        fun addRow(nom: String = "") {
            val r = FieldRow(EditText(this).apply { hint = "nom du champ"; setText(nom) }, Spinner(this), EditText(this).apply {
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
        if (modele == null) addRow() else modele.champs.forEach(::addRow)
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

    private fun consulterCouche() {
        val couche = currentLayer() ?: return toast("aucune couche")
        val nom = couche.getString("nom")
        val titre = if (couche.isNull("titre")) nom else couche.getString("titre")
        choisirObjet(couche, "Objets · $titre") { afficherFiche(couche, it.objet) }
    }

    private fun choisirObjet(couche: JSONObject, titre: String, choisir: (RechercheObjets.Ligne) -> Unit) {
        val nom = couche.getString("nom")
        // Réutiliser les objets déjà chargés pour la carte, sans relire toutes les géométries.
        val objets = objetsCarte.asSequence().filter { it.key.couche == nom }.map { it.value.objet }.toList()
        if (objets.size < couche.optInt("objets")) return toast("Lecture des objets de la couche impossible")
        ListeObjets.ouvrir(this, titre, couche, objets, choisir)
    }

    private fun afficherSelectionCarte(selection: List<TileMap.Objet>) {
        if (mode != Mode.IDLE) return
        val objets = selection.mapNotNull(objetsCarte::get)
        if (objets.size == 1) {
            val (couche, objet) = objets.first()
            afficherFiche(couche, objet)
        } else if (objets.isNotEmpty()) {
            val titres = objets.map { (couche, objet) ->
                val titre = if (couche.isNull("titre")) couche.getString("nom") else couche.getString("titre")
                "$titre · ${FicheObjet.titre(couche, objet)}"
            }.toTypedArray()
            AlertDialog.Builder(this)
                .setTitle("Choisir un objet")
                .setItems(titres) { _, i ->
                    val (couche, objet) = objets[i]
                    afficherFiche(couche, objet)
                }
                .show()
        }
    }

    private fun afficherFiche(couche: JSONObject, objet: JSONObject) {
        val fiche = AlertDialog.Builder(this)
            .setTitle(FicheObjet.titre(couche, objet))
            .setMessage(FicheObjet.texte(couche, objet))
            .setNegativeButton("Fermer", null)
        FicheObjet.position(objet)?.let { (lat, lon) ->
            val action = if (objet.optString("geometrie") == "point") "Voir le point" else "Voir le premier sommet"
            fiche.setPositiveButton(action) { _, _ -> map.centerOn(lat, lon) }
        }
        if (mode == Mode.IDLE && Releve.fields(couche).any { it.optString("type") in EditionAttributs.types }) {
            fiche.setNeutralButton("Modifier") { _, _ -> modifierAttributs(couche, objet) }
        }
        fiche.show()
    }

    private fun modifierAttributs(couche: JSONObject, objet: JSONObject) {
        val propr = objet.getJSONObject("proprietes")
        val nom = couche.getString("nom")
        val fid = objet.getLong("fid")
        val fichier = Releve.projectFile(this)
        val box = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), dp(8))
        }
        val erreur = TextView(this).apply {
            setTextColor(Color.rgb(160, 30, 30))
            accessibilityLiveRegion = View.ACCESSIBILITY_LIVE_REGION_POLITE
            visibility = View.GONE
        }
        box.addView(erreur)
        val lecteurs = mutableListOf<Pair<String, () -> String?>>()
        for (champ in Releve.fields(couche)) {
            val type = champ.optString("type")
            if (type !in EditionAttributs.types) continue
            val cle = champ.getString("nom")
            val titre = if (champ.isNull("titre")) cle else champ.getString("titre")
            val initiale = EditionAttributs.initiale(champ, propr)
            val libelle = TextView(this).apply {
                text = titre + if (champ.optBoolean("obligatoire")) " *" else ""
                id = View.generateViewId()
                setPadding(0, dp(8), 0, 0)
            }
            box.addView(libelle)
            if (type == "liste" || type == "case") {
                val valeurs = if (type == "case") listOf("oui", "non") else EditionAttributs.valeursListe(champ)
                val choix = listOf(null) + (valeurs + listOfNotNull(initiale)).distinct()
                val selecteur = Spinner(this).apply {
                    id = View.generateViewId()
                    adapter = ArrayAdapter(this@ReleveActivity, android.R.layout.simple_spinner_dropdown_item, choix.map { it ?: "—" })
                    setSelection(choix.indexOf(initiale))
                }
                libelle.labelFor = selecteur.id
                box.addView(selecteur)
                lecteurs += cle to { choix.getOrNull(selecteur.selectedItemPosition) }
            } else {
                val zone = EditText(this).apply {
                    id = View.generateViewId()
                    inputType = when (type) {
                        "nombre" -> InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_SIGNED or InputType.TYPE_NUMBER_FLAG_DECIMAL
                        "entier" -> InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_SIGNED
                        "date" -> InputType.TYPE_CLASS_DATETIME or InputType.TYPE_DATETIME_VARIATION_DATE
                        else -> InputType.TYPE_CLASS_TEXT
                    }
                    if (type == "date") hint = "AAAA-MM-JJ"
                    setText(initiale)
                }
                libelle.labelFor = zone.id
                box.addView(zone)
                lecteurs += cle to { zone.text.toString().ifEmpty { null } }
            }
        }
        val defilement = ScrollView(this).apply { addView(box) }
        fun signaler(message: String) {
            erreur.text = message
            erreur.visibility = View.VISIBLE
            defilement.post { defilement.smoothScrollTo(0, 0) }
        }
        val dialogue = AlertDialog.Builder(this)
            .setTitle(FicheObjet.titre(couche, objet))
            .setView(defilement)
            .setPositiveButton("Enregistrer", null)
            .setNegativeButton("Annuler", null)
            .show()
        dialogue.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
            try {
                check(fichier == Releve.projectFile(this)) { "Le projet actif a changé" }
                val changements = EditionAttributs.changements(couche, propr, lecteurs.associate { (cle, lire) -> cle to lire() })
                EditionAttributs.enregistrer(fichier, nom, fid, changements)
                if (changements.isNotEmpty()) {
                    refreshShapes()
                    toast("Attributs enregistrés")
                }
                dialogue.dismiss()
            } catch (e: IllegalArgumentException) {
                signaler(e.message ?: "Valeur invalide")
            } catch (e: IllegalStateException) {
                signaler(e.message ?: "Objet indisponible")
            } catch (_: SQLiteException) {
                signaler("Écriture impossible dans le projet")
            }
        }
    }

    private fun moreMenu() {
        val items = arrayOf(
            "Exporter la couche…", "Copier le projet (GeoPackage)",
            "Règles de mesure et hauteur d'instrument", "Corrections NTRIP…",
            "Parcelles · surfaces et découpes",
            "3D · niveaux et pentes des points", "3D · ouvrir un nuage LiDAR ou XYZ…",
            "Assistant terrain · diagnostic et Hub",
        )
        AlertDialog.Builder(this)
            .setItems(items) { _, i ->
                when (i) {
                    0 -> choisirExport()
                    1 -> exportProject()
                    2 -> rulesDialog()
                    3 -> controleNtrip()
                    4 -> if (mode == Mode.IDLE) startActivity(Intent(this, ParcellesActivity::class.java))
                        else toast("Terminez la mesure en cours.")
                    5 -> if (mode == Mode.IDLE) VueRelief.ouvrir(this, objetsCarte.values.map { it.objet })
                        else toast("Terminez la mesure en cours.")
                    6 -> if (mode == Mode.IDLE) choisirNuage() else toast("Terminez la mesure en cours.")
                    7 -> status.performClick()
                }
            }
            .show()
    }

    private fun controleNtrip() {
        ControleNtrip(this, prefs, { mode == Mode.IDLE }, ::toast).afficher()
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
            .setNeutralButton("Photos de la couche") { _, _ -> consulterPhotos() }
            .show()
    }

    private fun consulterPhotos() {
        val l = currentLayer() ?: return toast("aucune couche")
        val titres = Releve.fields(l).filter { it.optString("type") == "photo" }.associate {
            val nom = it.getString("nom")
            nom to (if (it.isNull("titre")) nom else it.optString("titre", nom))
        }
        val projet = Releve.projectFile(this)
        val nom = l.getString("nom")
        photos.consulter(projet, nom, titres) {
            Releve.projectFile(this) == projet && currentLayer()?.optString("nom") == nom
        }
    }

    private fun exportLayer(format: String) {
        val l = currentLayer() ?: return toast("aucune couche")
        try {
            if (photos.exportTropVolumineux(Releve.projectFile(this), l.getString("nom"))) {
                return toast("Les photos de cette couche dépassent 12 Mio. Utilisez « Copier le projet (GeoPackage) ».")
            }
            val r = Releve.op("exporter", "couche" to l.optString("nom"), "format" to format)
            pendingExport = r.getString("nom") to r.getString("texte")
            createDocument(r.getString("nom"), Releve.mimeExport(format))
        } catch (e: Releve.Erreur) {
            toast(e.message ?: "")
        } catch (_: android.database.sqlite.SQLiteException) {
            toast("Impossible de vérifier les photos de la couche")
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
        if (photos.resultat(requestCode, resultCode, data, saisieAttributs)) return
        @Suppress("DEPRECATION")
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == IMPORT_NUAGE && resultCode == RESULT_OK) {
            data?.data?.let { ouvrirNuage(it) }
            return
        }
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

    private fun choisirNuage() {
        AlertDialog.Builder(this).setTitle("Nuage externe en mètres")
            .setMessage("LAS 1.2 à 1.4 non compressé ou texte XYZ à trois colonnes séparées par des espaces. " +
                "Vérifiez les unités du fichier. Aucun recalage avec les points GNSS. " +
                "Un échantillon de 3 000 points au maximum sera affiché.")
            .setPositiveButton("Choisir") { _, _ ->
                try {
                    startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), IMPORT_NUAGE)
                } catch (_: android.content.ActivityNotFoundException) {
                    toast("Aucun sélecteur de fichier")
                }
            }.setNegativeButton("Annuler", null).show()
    }

    private fun ouvrirNuage(uri: Uri) {
        val progres = AlertDialog.Builder(this).setMessage("Lecture du nuage…")
            .setNegativeButton("Annuler", null).show()
        val lecture = kotlin.concurrent.thread(name = "lecture-nuage") {
            val resultat = runCatching {
                requireNotNull(contentResolver.openInputStream(uri)).buffered().use(LectureNuage::lire)
            }
            runOnUiThread {
                if (isDestroyed || isFinishing || !progres.isShowing) return@runOnUiThread
                progres.dismiss()
                resultat.onSuccess { nuage ->
                    VueRelief.nuage(this, nuage.points, "XYZ en m · ${nuage.total} points source")
                }.onFailure { erreur ->
                    toast(if (erreur is IllegalArgumentException) erreur.message ?: "Format inconnu"
                        else "Lecture du fichier impossible.")
                }
            }
        }
        progres.setOnDismissListener { lecture.interrupt() }
    }

    private fun rulesDialog() {
        if (mode == Mode.POINT || mode == Mode.SOMMETS) {
            return toast("Terminez ou annulez la saisie avant de modifier les règles et la hauteur.")
        }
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
        choisirObjet(l, "Point à implanter") { choix ->
            val p = choix.objet.getJSONObject("proprietes")
            val est = p.optDouble("e_l93")
            val nord = p.optDouble("n_l93")
            if (!est.isFinite() || !nord.isFinite()) return@choisirObjet toast("Coordonnées Lambert-93 indisponibles")
            val c = JSONObject().put("e", est).put("n", nord)
            if (!p.isNull("altitude_m")) c.put("alt", p.getDouble("altitude_m"))
            startStakeout(c, choix.titre)
        }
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
        private const val IMPORT_NUAGE = 46
    }
}
