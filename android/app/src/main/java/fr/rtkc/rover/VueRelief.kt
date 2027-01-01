// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import android.app.Activity
import android.app.AlertDialog
import android.app.Dialog
import android.content.Context
import android.content.res.Configuration
import android.util.TypedValue
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Typeface
import android.view.GestureDetector
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import android.view.View
import android.view.ViewGroup
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Spinner
import android.widget.TextView
import kotlin.math.min
import kotlin.math.roundToInt
import org.json.JSONObject

/** Nuage de points orthographique. Aucun triangle ni altitude interpolée. */
object VueRelief {
    fun ouvrir(ecran: Activity, objets: List<JSONObject>) =
        afficher(ecran, false) { ProjectionRelief.depuis(objets) }

    fun nuage(ecran: Activity, xyz: List<DoubleArray>, systeme: String) =
        afficher(ecran, true) { ProjectionRelief.depuisXYZ(xyz, systeme) }

    private fun afficher(ecran: Activity, importe: Boolean, charger: () -> ProjectionRelief.Releve3D) {
        if (ecran.isFinishing || ecran.isDestroyed) return
        val densite = ecran.resources.displayMetrics.density
        fun dp(n: Int) = (n * densite).roundToInt()
        fun bouton(label: String, description: String = label, action: () -> Unit) = Button(ecran).apply {
            text = label
            contentDescription = description
            isAllCaps = false
            minimumHeight = dp(48)
            setOnClickListener { action() }
        }
        val titre = if (importe) "Nuage XYZ importé" else "Relief des points mesurés"
        val dialogue = Dialog(ecran)
        dialogue.requestWindowFeature(android.view.Window.FEATURE_NO_TITLE)
        val graphe = Graphe(ecran, importe)
        val resume = TextView(ecran).apply { text = "Préparation des points…"; textSize = 14f }
        val mesures = TextView(ecran).apply { textSize = 14f }
        val systemes = Spinner(ecran).apply {
            contentDescription = "Choisir un système de coordonnées"
            minimumHeight = dp(48)
            visibility = View.GONE
        }
        val panneau = LinearLayout(ecran).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(8), dp(4), dp(8), dp(4))
            addView(resume)
            addView(systemes)
        }
        fun ligne(vararg boutons: Button) = LinearLayout(ecran).apply {
            orientation = LinearLayout.HORIZONTAL
            for (b in boutons) addView(b, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
        }
        fun actualiserMesures() {
            val a = graphe.a
            val b = graphe.b
            val prochain = if (graphe.prochain == 0) "A" else "B"
            val texte = mutableListOf<String>()
            fun nom(r: String, p: ProjectionRelief.Point): String {
                val libelle = p.nom.takeIf(String::isNotBlank)?.let { "${it.take(56)} · " }.orEmpty()
                return "$r · $libelle${Releve.fmt(p.position.altitude, 3)} m"
            }
            if (a != null) texte.add(nom("A", a))
            if (b != null) texte.add(nom("B", b))
            val ecart = if (a != null && b != null) ProjectionRelief.comparer(a, b) else null
            if (ecart != null) {
                val signe = if (ecart.denivele > 0) "+" else ""
                texte.add("Dénivelé B − A $signe${Releve.fmt(ecart.denivele, 3)} m · " +
                    "Distance ${Releve.fmt(ecart.distance, 3)} m")
                texte.add(ecart.pente?.let { "Pente ${Releve.fmt(it, 2)} %" }
                    ?: "Pente indéfinie · même position horizontale")
            }
            if (graphe.nuage != null) texte.add("Touchez un point pour placer $prochain.")
            mesures.text = texte.joinToString("\n")
        }
        fun choisir(repere: Int) {
            val nuage = graphe.nuage ?: return
            val choix = nuage.points.mapIndexed { i, p ->
                val nom = p.nom.take(42).takeIf { it.isNotBlank() }?.let { " · $it" }.orEmpty()
                "Point ${i + 1}$nom · ${Releve.fmt(p.position.altitude, 3)} m"
            }.toTypedArray()
            AlertDialog.Builder(ecran)
                .setTitle(if (repere == 0) "Choisir le point A" else "Choisir le point B")
                .setItems(choix) { _, i ->
                    if (graphe.nuage === nuage) graphe.choisir(repere, i)
                }
                .setNegativeButton("Retour", null)
                .show()
        }
        graphe.changement = ::actualiserMesures
        val commandes = bouton("Vue…", "Commandes de la vue") {
            val labels = arrayOf("Tourner à gauche", "Tourner à droite", "Incliner", "Redresser",
                "Agrandir", "Réduire", "Réinitialiser la vue", "Effacer A et B")
            AlertDialog.Builder(ecran).setTitle("Commandes de la vue")
                .setItems(labels) { _, i ->
                    when (i) {
                        0 -> graphe.tourner(-20.0)
                        1 -> graphe.tourner(20.0)
                        2 -> graphe.incliner(-12.0)
                        3 -> graphe.incliner(12.0)
                        4 -> graphe.zoomer(1.4)
                        5 -> graphe.zoomer(1 / 1.4)
                        6 -> graphe.reinitialiser()
                        7 -> graphe.effacer()
                    }
                }
                .setNegativeButton("Retour", null).show()
        }
        val choixA = bouton("Point A", "Choisir le point A") { choisir(0) }
        val choixB = bouton("Point B", "Choisir le point B") { choisir(1) }
        for (b in listOf(commandes, choixA, choixB)) b.isEnabled = false
        panneau.addView(ligne(choixA, choixB, commandes))
        panneau.addView(mesures)
        val configuration = ecran.resources.configuration
        val cote = configuration.orientation == Configuration.ORIENTATION_LANDSCAPE &&
            configuration.screenWidthDp >= 520
        val scroll = object : ScrollView(ecran) {
            override fun onMeasure(largeur: Int, hauteur: Int) {
                if (cote) super.onMeasure(largeur, hauteur)
                else {
                    val limite = dp((configuration.screenHeightDp / 2).coerceIn(80, 260))
                    val disponible = MeasureSpec.getSize(hauteur)
                    val maximum = if (MeasureSpec.getMode(hauteur) == MeasureSpec.UNSPECIFIED) limite
                        else min(limite, disponible)
                    super.onMeasure(largeur, MeasureSpec.makeMeasureSpec(maximum, MeasureSpec.AT_MOST))
                }
            }
        }.apply { addView(panneau) }
        val entete = LinearLayout(ecran).apply {
            gravity = android.view.Gravity.CENTER_VERTICAL
            addView(TextView(ecran).apply {
                text = titre
                textSize = 18f
                setTypeface(typeface, Typeface.BOLD)
                setPadding(dp(8), 0, dp(4), 0)
            }, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
            addView(bouton("Fermer") { dialogue.dismiss() })
        }
        val corps = LinearLayout(ecran).apply {
            orientation = if (cote) LinearLayout.HORIZONTAL else LinearLayout.VERTICAL
            if (cote) {
                addView(graphe, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f))
                addView(scroll, LinearLayout.LayoutParams(dp(260), ViewGroup.LayoutParams.MATCH_PARENT))
            } else {
                addView(graphe, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
                addView(scroll, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
            }
        }
        dialogue.setContentView(LinearLayout(ecran).apply {
            orientation = LinearLayout.VERTICAL
            addView(entete)
            addView(corps, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
        })
        dialogue.show()
        dialogue.window?.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
        Thread({
            val releve = runCatching(charger)
            ecran.runOnUiThread {
                if (ecran.isDestroyed || !dialogue.isShowing) return@runOnUiThread
                val donnees = releve.getOrNull()
                if (donnees == null || donnees.nuages.isEmpty()) {
                    resume.text = when {
                        donnees == null -> "Impossible de préparer le nuage de points."
                        importe -> "Ce nuage ne contient aucun triplet XYZ exploitable."
                        else -> "Aucun point mesuré avec altitude et systèmes de coordonnées connus."
                    }
                    return@runOnUiThread
                }
                fun montrer(index: Int) {
                    val nuage = donnees.nuages[index]
                    graphe.montrer(nuage)
                    val repere = nuage.systeme.repere
                    val altitude = nuage.systeme.altitude
                    val cadre = if (importe) repere else "Lambert-93 · $repere · $altitude"
                    val compte = if (nuage.points.size == nuage.total) "${nuage.total} point(s)"
                        else "${nuage.points.size} points affichés sur ${nuage.total}"
                    val ecartes = if (donnees.pointsEcartes > 0) " · ${donnees.pointsEcartes} point(s) écarté(s)" else ""
                    val min = Releve.fmt(nuage.etendue.basse, 3)
                    val max = Releve.fmt(nuage.etendue.haute, 3)
                    val z = if (importe) "Z" else "Altitudes"
                    resume.text = "$cadre\n$compte$ecartes · $z $min à $max m\nNuage de points sans modèle de sol"
                }
                montrer(0)
                for (b in listOf(commandes, choixA, choixB)) b.isEnabled = true
                if (donnees.nuages.size > 1) {
                    systemes.adapter = ArrayAdapter(ecran, android.R.layout.simple_spinner_dropdown_item,
                        donnees.nuages.map { "${it.systeme.altitude} · ${it.systeme.repere}" })
                    systemes.onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                        override fun onItemSelected(parent: AdapterView<*>?, vue: View?, position: Int, id: Long) =
                            montrer(position)

                        override fun onNothingSelected(parent: AdapterView<*>?) = Unit
                    }
                    systemes.visibility = View.VISIBLE
                }
            }
        }, "releve-relief").start()
    }

    private class Graphe(context: Context, private val importe: Boolean) : View(context) {
        private val densite = resources.displayMetrics.density
        private val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            textSize = TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, 13f, resources.displayMetrics)
            strokeWidth = densite
        }
        private val couleurs = IntArray(16) {
            Color.rgb(72 + 11 * it, 169 + 5 * it, 225 - 8 * it)
        }
        private val vide = ProjectionRelief.Position(0.0, 0.0, 0.0)
        private var azimut = 35.0
        private var elevation = 38.0
        private var zoom = 1.0
        private var multitactile = false
        private var pixels = FloatArray(0)
        private val indices = intArrayOf(-1, -1)

        var nuage: ProjectionRelief.Nuage? = null
            private set
        var prochain = 0
            private set
        val a get() = nuage?.points?.getOrNull(indices[0])
        val b get() = nuage?.points?.getOrNull(indices[1])
        var changement: () -> Unit = {}

        init {
            contentDescription = "Nuage 3D. Glissez pour orienter la vue et pincez pour zoomer."
        }

        fun montrer(nouveau: ProjectionRelief.Nuage) {
            if (nuage === nouveau) return
            nuage = nouveau
            pixels = FloatArray(2 * nouveau.points.size) { Float.NaN }
            effacer()
            reinitialiser()
        }

        fun choisir(repere: Int, indice: Int) {
            if (nuage?.points?.getOrNull(indice) == null) return
            indices[repere] = indice
            prochain = 1 - repere
            changement()
            invalidate()
        }

        fun effacer() {
            indices.fill(-1)
            prochain = 0
            changement()
            invalidate()
        }

        fun reinitialiser() {
            azimut = 35.0
            elevation = 38.0
            zoom = 1.0
            invalidate()
        }

        fun tourner(delta: Double) { azimut = (azimut + delta) % 360; invalidate() }
        fun incliner(delta: Double) { elevation = (elevation + delta).coerceIn(5.0, 90.0); invalidate() }
        fun zoomer(facteur: Double) {
            if (!facteur.isFinite() || facteur <= 0) return
            zoom = (zoom * facteur).coerceIn(0.25, 16.0)
            invalidate()
        }

        override fun onDraw(canvas: Canvas) {
            super.onDraw(canvas)
            canvas.drawColor(Color.rgb(17, 28, 38))
            val nuage = nuage ?: return
            if (width <= 0 || height <= 0) return
            val cadre = nuage.etendue
            val echelle = min(width, height) * 0.38 * zoom / cadre.rayon
            val camera = ProjectionRelief.Camera(azimut, elevation, cadre.centre)
            val variation = cadre.haute - cadre.basse
            for ((i, point) in nuage.points.withIndex()) {
                val coord = camera.projeter(point.position)
                val x = (width / 2.0 + coord.x * echelle).toFloat()
                val y = (height / 2.0 + coord.y * echelle).toFloat()
                pixels[2 * i] = x
                pixels[2 * i + 1] = y
                if (x < 0 || x >= width || y < 0 || y >= height) continue
                val fraction = if (variation > 0) (point.position.altitude - cadre.basse) / variation else 0.5
                paint.color = couleurs[(fraction * couleurs.lastIndex).roundToInt().coerceIn(couleurs.indices)]
                canvas.drawCircle(x, y, 3f * densite, paint)
            }
            for ((repere, i) in indices.withIndex()) {
                if (i < 0) continue
                val x = pixels[2 * i]
                val y = pixels[2 * i + 1]
                paint.color = if (repere == 0) Color.rgb(143, 239, 230) else Color.rgb(254, 211, 132)
                paint.style = Paint.Style.STROKE
                paint.strokeWidth = 2 * densite
                canvas.drawCircle(x, y, (8f + repere * 4f) * densite, paint)
                paint.style = Paint.Style.FILL
                canvas.drawText(if (repere == 0) "A" else "B", x + (11 + repere * 9) * densite, y, paint)
            }
            dessinerRepere(canvas, echelle)
        }

        private fun dessinerRepere(c: Canvas, echelle: Double) {
            val y = height - 19f * densite
            val largeur = min(94.0 * densite, width / 2.8)
            val metres = ProjectionRelief.longueurEchelle(largeur / echelle)
            val l = (metres * echelle).toFloat()
            val x = width - l - 14f * densite
            paint.color = Color.WHITE
            paint.strokeWidth = 1.5f * densite
            c.drawLine(x, y, x + l, y, paint)
            c.drawLine(x, y - 4f * densite, x, y + 4f * densite, paint)
            c.drawLine(x + l, y - 4f * densite, x + l, y + 4f * densite, paint)
            val saisie = when {
                metres >= 1000 -> "${Releve.fmt(metres / 1000, 0)} km"
                metres >= 1 -> "${Releve.fmt(metres, 0)} m"
                metres >= 0.01 -> "${Releve.fmt(metres * 100, 0)} cm"
                else -> "${Releve.fmt(metres * 1000, 1)} mm"
            }
            paint.textAlign = Paint.Align.RIGHT
            c.drawText(saisie, width - 14f * densite, y - 9f * densite, paint)
            paint.textAlign = Paint.Align.LEFT

            val petitsAxes = ProjectionRelief.Camera(azimut, elevation, vide)
            val a = 38f * densite
            val b = height - 38f * densite
            fun axe(position: ProjectionRelief.Position, couleur: Int, nom: String) {
                val v = petitsAxes.projeter(position)
                val dx = (v.x * 23 * densite).toFloat()
                val dy = (v.y * 23 * densite).toFloat()
                paint.color = couleur
                c.drawLine(a, b, a + dx, b + dy, paint)
                c.drawText(nom, a + dx + 2 * densite, b + dy, paint)
            }
            axe(vide.copy(est = 1.0), Color.rgb(253, 165, 126), if (importe) "X" else "E")
            axe(vide.copy(nord = 1.0), Color.rgb(133, 216, 173), if (importe) "Y" else "N")
            axe(vide.copy(altitude = 1.0), Color.rgb(179, 209, 250), "Z")
        }

        private val echelles = ScaleGestureDetector(context, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
            override fun onScale(detector: ScaleGestureDetector): Boolean {
                zoomer(detector.scaleFactor.toDouble())
                return true
            }
        }).apply { isQuickScaleEnabled = false }
        private val gestes = GestureDetector(context, object : GestureDetector.SimpleOnGestureListener() {
            override fun onDown(e: MotionEvent) = true

            override fun onScroll(e1: MotionEvent?, e2: MotionEvent, dx: Float, dy: Float): Boolean {
                if (!multitactile) {
                    tourner(-dx / densite * 0.6)
                    incliner(dy / densite * 0.45)
                }
                return true
            }

            override fun onSingleTapUp(e: MotionEvent): Boolean {
                if (multitactile) return false
                var proche = -1
                val seuil = 22f * densite
                var distance = seuil * seuil
                for (i in 0 until pixels.size / 2) {
                    val dx = e.x - pixels[2 * i]
                    val dy = e.y - pixels[2 * i + 1]
                    val d = dx * dx + dy * dy
                    if (d < distance) {
                        distance = d
                        proche = i
                    }
                }
                if (proche >= 0) choisir(prochain, proche)
                performClick()
                return true
            }
        })

        override fun onTouchEvent(event: MotionEvent): Boolean {
            if (event.actionMasked == MotionEvent.ACTION_DOWN) multitactile = false
            if (event.pointerCount > 1) multitactile = true
            echelles.onTouchEvent(event)
            gestes.onTouchEvent(event)
            return true
        }

        override fun performClick(): Boolean {
            super.performClick()
            return true
        }
    }
}
