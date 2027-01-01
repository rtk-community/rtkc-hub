// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.graphics.Color
import android.os.Build
import android.os.Bundle
import android.text.InputFilter
import android.util.AtomicFile
import android.view.View
import android.view.WindowInsets
import android.widget.*
import java.io.File
import java.util.UUID
import kotlin.concurrent.thread
import org.json.JSONObject

/** Surfaces de travail distinctes des observations et des sommets mesurés du GeoPackage. */
class ParcellesActivity : Activity() {
    private class Travail(val projet: File) {
        var toutes = emptyList<ParcelleTerrain>()
        var selection: String? = null
        var dessin = false
        var division = false
        val points = mutableListOf<PointPlan>()
        var apercu = emptyList<ParcelleTerrain>()
        var cibleA = ""
        var cibleB = ""
        var export: File? = null
        var preparation = false
    }
    private lateinit var etat: Travail
    private lateinit var fichier: AtomicFile
    private lateinit var carte: TileMap
    private lateinit var panneau: LinearLayout
    private val courantes get() = RegistreParcelles.actives(etat.toutes)
    private val choisie get() = courantes.firstOrNull { it.id == etat.selection }
    private val projections = mutableMapOf<String, List<DoubleArray>>()
    private val natures = listOf("Parcelle", "Îlot", "Mare", "Bassin", "Surface cadastrale indicative", "Autre surface")
    private val observations = mutableListOf<Pair<String, JSONObject>>()
    private fun dp(i: Int) = (resources.displayMetrics.density * i).toInt()
    private fun message(texte: String) = Toast.makeText(this, texte, Toast.LENGTH_LONG).show()
    private fun tenter(action: () -> Unit) {
        try { action() } catch (e: Exception) { message(e.message ?: "Opération impossible") }
    }
    private fun boite() = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(dp(10), dp(6), dp(10), dp(6))
    }
    private fun texte(t: String, vue: LinearLayout = panneau) {
        vue.addView(TextView(this).apply { text = t; textSize = 16f; setPadding(dp(4), dp(4), dp(4), dp(6)) })
    }
    private fun bouton(t: String, principal: Boolean = false, action: () -> Unit) {
        panneau.addView(Button(this).apply {
            text = t
            isAllCaps = false
            minimumHeight = dp(48)
            if (principal) {
                backgroundTintList = android.content.res.ColorStateList.valueOf(Color.rgb(31, 111, 92))
                setTextColor(Color.WHITE)
            }
            setOnClickListener { tenter(action) }
        })
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val prefs = Prefs(this)
        val projet = Releve.projectFile(this)
        title = "Parcelles · ${prefs.projetActif}"
        val garde = lastNonConfigurationInstance as? Travail
        etat = garde?.takeIf { it.projet == projet } ?: Travail(projet)
        fichier = AtomicFile(File(filesDir, "parcelles-${projet.nameWithoutExtension}.json"))
        try {
            require(projet.isFile) { "Projet absent." }
            if (etat !== garde) {
                val f = fichier.baseFile
                if (f.exists() || File(f.path + ".bak").exists()) {
                    etat.toutes = ExportParcelles.lire(String(fichier.readFully(), Charsets.UTF_8))
                }
                etat.selection = courantes.firstOrNull()?.id
            }
            val couches = Projets.ouvrir(projet)
            for (i in 0 until couches.length()) {
                val couche = couches.getJSONObject(i)
                if (couche.getString("geometrie") !in listOf("point", "surface")) continue
                val nom = couche.getString("nom")
                val objets = Releve.op("objets", "couche" to nom).getJSONArray("objets")
                for (j in 0 until objets.length()) {
                    val o = objets.getJSONObject(j)
                    observations += "$nom · ${FicheObjet.titre(couche, o)}" to o
                }
            }
        } catch (e: Exception) {
            message("Lecture impossible. Les surfaces sont conservées. ${e.message.orEmpty()}")
            finish()
            return
        }
        carte = TileMap(this).apply {
            horsLigne = prefs.releveFond == MbTiles.SOURCE
            base = TileMap.Source.entries.firstOrNull { it.name == prefs.releveFond && it != TileMap.Source.CADASTRE }
                ?: TileMap.Source.PLAN
            cadastre = prefs.releveCadastre
            val choix = getSharedPreferences("carte_releve", MODE_PRIVATE).getStringSet("reseaux", emptySet()).orEmpty()
            reseaux = ReseauCarte.entries.filterTo(mutableSetOf()) { it.name in choix }
            onLongPress = { lat, lon -> tenter { ajouter(GeometrieTerrain.projeter(lat, lon)) } }
            onSelection = { refs ->
                if (!etat.dessin && refs.isNotEmpty()) {
                    val ids = refs.map { it.couche }.toSet()
                    choisir(courantes.filter { it.id in ids })
                }
            }
        }
        panneau = boite()
        val r = resources.configuration
        val d = DispositionTerrain(r.screenWidthDp, r.screenHeightDp, r.fontScale)
        val defile = object : ScrollView(this) {
            override fun onMeasure(w: Int, h: Int) {
                super.onMeasure(w, if (d.lateral) h else MeasureSpec.makeMeasureSpec(
                    minOf(MeasureSpec.getSize(h), dp(d.commandesMax)), MeasureSpec.AT_MOST))
            }
        }.apply { addView(panneau) }
        val ecran = LinearLayout(this).apply {
            orientation = if (d.lateral) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
            addView(carte, if (d.lateral) LinearLayout.LayoutParams(0, -1, 1f) else LinearLayout.LayoutParams(-1, 0, 1f))
            addView(defile, if (d.lateral) LinearLayout.LayoutParams(dp(d.panneau), -1) else LinearLayout.LayoutParams(-1, -2))
        }
        if (Build.VERSION.SDK_INT >= 35) ecran.setOnApplyWindowInsetsListener { v, insets ->
            val b = insets.getInsets(WindowInsets.Type.systemBars())
            v.setPadding(b.left, b.top, b.right, b.bottom)
            insets
        }
        setContentView(ecran)
        if (carte.horsLigne) MbTiles.fichiers.execute {
            val fond = runCatching { MbTiles.ouvrir(File(filesDir, "fond.mbtiles")) }.getOrNull()
            runOnUiThread {
                if (isDestroyed || isFinishing) fond?.close()
                else if (fond != null) { carte.montrerFondLocal(fond); centrer() }
                else message("Fond local absent. La carte reste hors ligne.")
            }
        }
        tenter { afficher(); centrer() }
    }

    override fun onRetainNonConfigurationInstance(): Any = etat
    override fun onDestroy() {
        if (::carte.isInitialized) carte.fondLocal?.let { fond -> MbTiles.fichiers.execute { fond.close() } }
        super.onDestroy()
    }

    private fun centrer() {
        val pt = etat.points.lastOrNull() ?: choisie?.points?.firstOrNull()
        if (pt != null) GeometrieTerrain.inverse(pt).let { carte.centerOn(it.first, it.second) }
        else {
            val s = RoverService.snapshot
            val fix = s.position?.optJSONObject("fix")
            if (s.running && s.position?.opt("stale") == false && fix?.opt("valid") == true)
                carte.centerOn(fix.getDouble("lat"), fix.getDouble("lon"))
        }
    }

    private fun mesures(p: ParcelleTerrain) =
        "${Releve.fmt(p.aireHa, 5)} ha · ${Releve.fmt(p.aireM2, 2)} m² · contour ${Releve.fmt(p.perimetreM, 2)} m"

    private fun afficher() {
        val p = choisie
        val apercu = etat.apercu
        val visibles = courantes.filterNot { apercu.isNotEmpty() && it == p } + apercu
        projections.keys.retainAll(visibles.map { it.id }.toSet())
        carte.setShapes(visibles.map { parcelle ->
            val couleur = when {
                parcelle == apercu.firstOrNull() -> Color.rgb(0, 110, 82)
                parcelle == apercu.lastOrNull() -> Color.rgb(133, 53, 153)
                parcelle == p -> Color.rgb(196, 74, 0)
                parcelle.nature in listOf("Mare", "Bassin") -> Color.rgb(0, 96, 182)
                else -> Color.rgb(31, 111, 92)
            }
            TileMap.Shape(TileMap.Objet(parcelle.id, 0), "surface",
                projections.getOrPut(parcelle.id) { GeometrieTerrain.carte(parcelle.points) }, parcelle.nom, couleur)
        })
        carte.setDraft(if (apercu.isEmpty()) GeometrieTerrain.carte(etat.points) else emptyList(),
            if (etat.division) "ligne" else "surface")
        panneau.removeAllViews()
        (panneau.parent as? ScrollView)?.scrollTo(0, 0)
        when {
            apercu.isNotEmpty() -> {
                texte("Aperçu · ${apercu.joinToString("\n") { it.nom + " · " + mesures(it) }}")
                bouton("Confirmer la découpe", true) { sauver(etat.toutes + apercu, apercu.first().id) }
                bouton("Modifier la coupe") { etat.apercu = emptyList(); afficher() }
                bouton("Annuler") { arreter() }
            }
            etat.dessin -> {
                val n = etat.points.size
                texte(if (etat.division) "Axe · $n/2 points. A à gauche du sens 1 → 2."
                    else "$n sommets · appui long sur la carte ou point du projet")
                if (etat.division && n == 2) bouton("Choisir les surfaces A et B", true) { decouper(requireNotNull(p)) }
                else {
                    if (n >= 3) bouton("Décrire et enregistrer", true) { decrire(etat.points) }
                    bouton("＋ Point relevé") { importer("point") }
                    bouton("＋ Coordonnées Lambert-93") { coordonnees() }
                }
                if (n > 0) bouton("− Dernier point") { etat.points.removeAt(n - 1); afficher() }
                bouton("Annuler le tracé") { arreter() }
            }
            else -> {
                if (p != null) {
                    texte("${p.nom} · ${p.nature}\n${mesures(p)}")
                    bouton("Découper par deux points ou hectares", true) { commencer(true) }
                    bouton("Modifier la fiche") { decrire(p.points, p) }
                    if (p.origine.isNotBlank()) bouton("Annuler cette découpe…") {
                        val retour = RegistreParcelles.annuler(etat.toutes, p)
                        AlertDialog.Builder(this).setMessage("Retirer les deux lots et restaurer leur contour d’origine ?")
                            .setPositiveButton("Restaurer") { _, _ -> tenter { sauver(retour, p.origine) } }
                            .setNegativeButton("Garder", null).show()
                    }
                    bouton("Choisir une surface (${courantes.size})") { choisir(courantes) }
                    bouton("Exporter…") { exporter(p) }
                    if (p.origine.isBlank()) bouton("Retirer de l’atelier…") {
                        AlertDialog.Builder(this).setMessage("Retirer « ${p.nom} » de l’atelier ? Les relevés du projet sont conservés.")
                            .setPositiveButton("Retirer") { _, _ ->
                                val reste = etat.toutes.filterNot { it.id == p.id }
                                tenter { sauver(reste, RegistreParcelles.actives(reste).firstOrNull()?.id) }
                            }.setNegativeButton("Garder", null).show()
                    }
                }
                bouton("Reprendre une surface relevée", p == null) { importer("surface") }
                bouton("Créer par points") { commencer(false) }
                bouton("Importer un TASKDATA.XML…") {
                    startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), 84)
                }
                texte("Lambert-93 · surfaces projetées indicatives. Les contours de travail sont conservés séparément du GeoPackage.")
            }
        }
    }

    private fun choisir(liste: List<ParcelleTerrain>) {
        fun selectionner(p: ParcelleTerrain) {
            etat.selection = p.id
            afficher()
            centrer()
        }
        if (liste.size == 1) return selectionner(liste.first())
        if (liste.isNotEmpty()) AlertDialog.Builder(this).setTitle("Choisir")
            .setItems(liste.map { it.nom + " · " + it.nature }.toTypedArray()) { _, i -> tenter { selectionner(liste[i]) } }.show()
    }

    private fun commencer(coupe: Boolean) {
        etat.dessin = true
        etat.division = coupe
        afficher()
    }

    private fun arreter() {
        etat.dessin = false
        etat.division = false
        etat.apercu = emptyList()
        etat.points.clear()
        etat.cibleA = ""
        etat.cibleB = ""
        afficher()
    }

    private fun ajouter(pt: PointPlan) {
        require(etat.dessin) { "Choisissez d’abord Créer ou Découper." }
        require(!etat.division || etat.points.size < 2) { "Retirez un point pour déplacer l’axe." }
        require(etat.points.lastOrNull() != pt) { "Point déjà ajouté." }
        GeometrieTerrain.inverse(pt)
        etat.points += pt
        afficher()
    }

    private fun importer(type: String) {
        val choix = observations.filter { it.second.optString("geometrie") == type }
        require(choix.isNotEmpty()) { "Aucun objet de ce type. Réalisez d’abord un relevé à la canne." }
        AlertDialog.Builder(this).setTitle("Mesures du projet")
            .setItems(choix.map { it.first }.toTypedArray()) { _, i ->
                tenter {
                    val pts = GeometrieTerrain.points(choix[i].second)
                    if (type == "point") { ajouter(pts.single()); centrer() }
                    else decrire(pts, proposition = choix[i].first)
                }
            }.show()
    }

    private fun champ(vue: LinearLayout, etiquette: String, valeur: String = "") = EditText(this).apply {
        hint = etiquette
        contentDescription = etiquette
        setSingleLine()
        filters = arrayOf(InputFilter.LengthFilter(120))
        setText(valeur)
    }.also { vue.addView(it) }

    private fun formulaire(titre: String, vue: LinearLayout, action: () -> Unit) {
        val dialogue = AlertDialog.Builder(this).setTitle(titre)
            .setView(ScrollView(this).apply { addView(vue) })
            .setPositiveButton("Valider", null).setNegativeButton("Annuler", null).show()
        dialogue.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener {
            tenter { action(); dialogue.dismiss() }
        }
    }

    private fun coordonnees() {
        val vue = boite()
        val e = champ(vue, "Est (m)")
        val n = champ(vue, "Nord (m)")
        formulaire("Lambert-93", vue) {
            fun valeur(v: EditText) = v.text.toString().trim().replace(',', '.').toDoubleOrNull()
                ?.takeIf(Double::isFinite) ?: error("Coordonnée incorrecte")
            ajouter(PointPlan(valeur(e), valeur(n)))
            centrer()
        }
    }

    private fun decrire(pts: List<PointPlan>, source: ParcelleTerrain? = null, proposition: String = "") {
        val contour = DecoupeParcelle.normaliser(pts)
        val vue = boite()
        texte("Surface projetée · ${Releve.fmt(DecoupeParcelle.aire(contour) / 10000, 5)} ha", vue)
        val nom = champ(vue, "Nom ou numéro de parcelle", source?.nom ?: proposition)
        val nature = Spinner(this).apply {
            adapter = ArrayAdapter(this@ParcellesActivity, android.R.layout.simple_spinner_dropdown_item, natures)
            setSelection(natures.indexOf(source?.nature).coerceAtLeast(0))
        }
        vue.addView(nature)
        val ilot = champ(vue, "N° d’îlot (facultatif)", source?.ilot.orEmpty())
        val culture = champ(vue, "Code culture (facultatif)", source?.culture.orEmpty())
        formulaire("Fiche de surface", vue) {
            val libelle = nom.text.toString().trim()
            require(libelle.isNotBlank()) { "Nom requis." }
            val p = ParcelleTerrain(source?.id ?: UUID.randomUUID().toString(), libelle,
                natures[nature.selectedItemPosition], contour, source?.origine.orEmpty(),
                ilot.text.toString().trim(), culture.text.toString().trim())
            sauver(etat.toutes.filterNot { it.id == p.id } + p, p.id)
        }
    }

    private fun decouper(p: ParcelleTerrain) {
        val vue = boite()
        texte("Total · ${Releve.fmt(p.aireHa, 6)} ha. Laissez les deux champs vides pour couper sur l’axe. Une cible déplace la coupe parallèlement. La surface restante est calculée.", vue)
        val a = champ(vue, "A à gauche · ha", etat.cibleA)
        val b = champ(vue, "B à droite · ha", etat.cibleB)
        formulaire("Répartition en hectares", vue) {
            etat.cibleA = a.text.toString()
            etat.cibleB = b.text.toString()
            etat.apercu = RegistreParcelles.diviser(p, etat.points, etat.cibleA, etat.cibleB)
            afficher()
        }
    }

    private fun sauver(liste: List<ParcelleTerrain>, selection: String?) {
        val contenu = ExportParcelles.stocker(liste).toByteArray(Charsets.UTF_8)
        val sortie = fichier.startWrite()
        try {
            sortie.write(contenu)
            fichier.finishWrite(sortie)
        } catch (e: Exception) {
            fichier.failWrite(sortie)
            throw e
        }
        etat.toutes = liste
        etat.selection = selection
        arreter()
        centrer()
    }

    private fun exporter(p: ParcelleTerrain) {
        val options = arrayOf("GeoJSON", "KML", "XML géographique GML · non validé pour Télépac",
            "ISOXML 4.3 · contours de parcelles uniquement")
        AlertDialog.Builder(this).setTitle("Surfaces à exporter")
            .setItems(arrayOf(p.nom, "Toutes les surfaces actives", "Parcelles actives seules")) { _, selection ->
                val liste = when (selection) {
                    0 -> listOf(p)
                    1 -> courantes
                    else -> courantes.filter { it.nature == "Parcelle" }
                }
                if (liste.isEmpty()) return@setItems message("Aucune parcelle active.")
                AlertDialog.Builder(this).setTitle("Format · ${liste.size} surface(s)")
                    .setItems(options) format@{ _, i ->
                        val ext = listOf("geojson", "kml", "xml", "XML")[i]
                        val mime = listOf("application/geo+json", "application/vnd.google-earth.kml+xml", "application/xml", "application/xml")[i]
                        if (etat.preparation || etat.export != null) {
                            message("Un export est déjà en cours.")
                            return@format
                        }
                        etat.preparation = true
                        thread {
                            val resultat = runCatching {
                                val texte = when (i) {
                                    0 -> ExportParcelles.geojson(liste, GeometrieTerrain::inverse)
                                    1 -> ExportParcelles.kml(liste, GeometrieTerrain::inverse)
                                    2 -> ExportParcelles.gml(liste)
                                    else -> IsoXmlTerrain.ecrire(liste, GeometrieTerrain::inverse)
                                }
                                File.createTempFile("parcelles-", ".$ext", cacheDir).apply { writeText(texte) }
                            }
                            runOnUiThread {
                                etat.preparation = false
                                if (isDestroyed || isFinishing) { resultat.getOrNull()?.delete(); return@runOnUiThread }
                                val f = resultat.getOrNull() ?: return@runOnUiThread message(
                                    (resultat.exceptionOrNull() as? IllegalArgumentException)?.message ?: "Export impossible")
                                etat.export = f
                                try {
                                    startActivityForResult(Intent(Intent.ACTION_CREATE_DOCUMENT).apply {
                                        addCategory(Intent.CATEGORY_OPENABLE)
                                        type = mime
                                        putExtra(Intent.EXTRA_TITLE, if (i == 3) "TASKDATA.XML" else "surfaces.$ext")
                                    }, 83)
                                } catch (_: Exception) { f.delete(); etat.export = null; message("Aucun sélecteur de fichier") }
                            }
                        }
                    }.show()
            }.show()
    }

    private fun importerIsoXml(uri: android.net.Uri) {
        val progression = AlertDialog.Builder(this).setMessage("Lecture des contours…").setCancelable(false).show()
        thread {
            val resultat = runCatching {
                requireNotNull(contentResolver.openInputStream(uri)).use {
                    IsoXmlTerrain.lire(it, GeometrieTerrain::projeter)
                }
            }
            runOnUiThread {
                if (isDestroyed || isFinishing) return@runOnUiThread
                progression.dismiss()
                val parcelles = resultat.getOrNull() ?: return@runOnUiThread message(
                    when (val erreur = resultat.exceptionOrNull()) {
                        is IllegalArgumentException, is IllegalStateException -> erreur.message ?: "Parcelle incorrecte"
                        else -> "Lecture impossible. Fichier ISOXML 4 autonome en UTF-8 attendu."
                    })
                val exemples = parcelles.take(5).joinToString("\n") { "${it.nom} · ${Releve.fmt(it.aireHa, 5)} ha" }
                AlertDialog.Builder(this).setTitle("Ajouter ${parcelles.size} parcelle(s) ?")
                    .setMessage("$exemples\n\nSeuls les noms et contours sont importés. Les surfaces sont recalculées en Lambert-93. Les travaux et consignes sont ignorés. Un nouvel import crée des copies.")
                    .setNegativeButton("Annuler", null)
                    .setPositiveButton("Ajouter") { _, _ ->
                        tenter { sauver(etat.toutes + parcelles, parcelles.first().id) }
                    }.show()
            }
        }
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == 84 && resultCode == RESULT_OK) {
            data?.data?.let(::importerIsoXml)
            return
        }
        if (requestCode != 83) return
        val source = etat.export ?: return message("Export interrompu.")
        etat.export = null
        val destination = data?.data
        if (resultCode != RESULT_OK || destination == null) { source.delete(); return }
        thread {
            val succes = runCatching {
                requireNotNull(contentResolver.openOutputStream(destination, "wt")).use { out ->
                    source.inputStream().use { it.copyTo(out) }
                }
            }.isSuccess
            source.delete()
            runOnUiThread { if (!isDestroyed) message(if (succes) "Export enregistré" else "Échec de l’écriture") }
        }
    }
}
