package fr.rtkc.rover

import android.Manifest
import android.annotation.SuppressLint
import android.app.Activity
import android.app.AlertDialog
import android.app.PendingIntent
import android.bluetooth.BluetoothManager
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.text.Editable
import android.text.InputType
import android.text.TextWatcher
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Spinner
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast
import org.json.JSONObject
import java.util.UUID

/**
 * Réglages du récepteur, des corrections NTRIP, des sorties et des mesures.
 */
class MainActivity : Activity() {
    companion object {
        private const val ACTION_USB_PERMISSION = "fr.rtkc.rover.USB_PERMISSION"
        private val KINDS = listOf(
            "usb" to "USB (câble OTG)",
            "bt" to "Bluetooth",
            "ble" to "Bluetooth LE",
            "tcp" to "TCP/IP",
        )
        private val BAUDS = listOf(9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600)
        private val DURATIONS = listOf(0 to "1 époque", 5 to "5 s", 10 to "10 s", 30 to "30 s", 60 to "60 s", 180 to "3 min")
        private const val EXPORT = 42
        private const val EXPORT_LOG = 43
    }

    /** Relevé en cours : époques retenues (une par horodatage du récepteur). */
    private class SurveyRun(val secs: Int, val start: Long, val fixedOnly: Boolean, val name: String, val code: String) {
        val samples = ArrayList<Survey.Sample>()
        var lastTime = ""
    }

    private lateinit var prefs: Prefs
    private val ui = Handler(Looper.getMainLooper())
    private lateinit var pill: TextView
    private lateinit var pillSub: TextView
    private lateinit var badge: LinearLayout
    private lateinit var sky: SkyPlotView
    private lateinit var skyLegend: TextView
    private lateinit var details: TextView
    private lateinit var linkState: TextView
    private lateinit var kind: Spinner
    private lateinit var device: TextView
    private lateinit var baudRow: View
    private lateinit var baud: Spinner
    private lateinit var caster: Spinner
    private lateinit var mockSw: Switch
    private lateinit var nmeaSw: Switch
    private lateinit var nmeaPort: EditText
    private lateinit var lanSw: Switch
    private lateinit var sourceSw: Switch
    private lateinit var relaySw: Switch
    private lateinit var relayLanSw: Switch
    private lateinit var relayPort: EditText
    private lateinit var relayPassword: EditText
    private lateinit var clientSw: Switch
    private lateinit var clientAddr: EditText
    private lateinit var sourceLabel: TextView
    private lateinit var hi: EditText
    private lateinit var logView: TextView
    private lateinit var startBtn: Button
    private lateinit var stopBtn: Button
    private lateinit var reconnectBtn: Button
    private var casterList = listOf<Caster?>()
    private lateinit var ptName: EditText
    private lateinit var ptCode: EditText
    private lateinit var surveyDur: Spinner
    private lateinit var fixedOnly: CheckBox
    private lateinit var surveyBtn: Button
    private lateinit var surveyState: TextView
    private lateinit var pointsView: TextView
    private var survey: SurveyRun? = null
    private val points = ArrayList<Survey.Point>()
    private var pendingExport: String? = null
    private var pendingSession: java.io.File? = null
    private var clearArmed = 0L
    private var afterPermissions: (() -> Unit)? = null

    private val usbReceiver = object : BroadcastReceiver() {
        override fun onReceive(c: Context, i: Intent) {
            if (i.action != ACTION_USB_PERMISSION) return
            if (i.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)) {
                toast("récepteur USB autorisé")
                if (RoverService.snapshot.running) RoverService.send(this@MainActivity, RoverService.ACTION_RECONNECT)
            } else {
                toast("autorisation USB refusée")
            }
        }
    }

    private val tick = object : Runnable {
        override fun run() {
            render(RoverService.snapshot)
            ui.postDelayed(this, 1000)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        Crash.install(this)
        prefs = Prefs(this)
        setContentView(buildUi())
        loadPoints()
        Crash.take(this)?.let { showCrash(it) }
        val filter = IntentFilter(ACTION_USB_PERMISSION)
        if (Build.VERSION.SDK_INT >= 33) {
            registerReceiver(usbReceiver, filter, Context.RECEIVER_NOT_EXPORTED)
        } else {
            registerReceiver(usbReceiver, filter)
        }
        usbAttached(intent)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        usbAttached(intent)
    }

    override fun onResume() {
        super.onResume()
        refreshCasters()
        refreshDevice()
        refreshSource()
        ui.post(tick)
    }

    override fun onPause() {
        ui.removeCallbacks(tick)
        saveForm()
        super.onPause()
    }

    override fun onDestroy() {
        unregisterReceiver(usbReceiver)
        super.onDestroy()
    }

    // ------------------------------------------------------------------ construction de l'écran

    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()

    private fun button(label: String, onClick: () -> Unit) = Button(this).apply {
        text = label
        isAllCaps = false
        setOnClickListener { onClick() }
    }

    private fun row(vararg views: View) = LinearLayout(this).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        for (v in views) addView(v, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
    }

    /**
     * Section repliable : un titre qu'on touche pour ouvrir ou fermer son contenu. L'écran reste
     * court ; les réglages rares (sorties, journal) sont fermés au départ.
     */
    private fun fold(title: String, parent: LinearLayout, open: Boolean): LinearLayout {
        val body = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            visibility = if (open) View.VISIBLE else View.GONE
        }
        val head = TextView(this).apply {
            textSize = 17f
            setTypeface(typeface, Typeface.BOLD)
            setPadding(0, dp(18), 0, dp(6))
        }
        fun paint() {
            head.text = (if (body.visibility == View.VISIBLE) "▾  " else "▸  ") + title
        }
        paint()
        head.setOnClickListener {
            body.visibility = if (body.visibility == View.VISIBLE) View.GONE else View.VISIBLE
            paint()
        }
        parent.addView(head)
        parent.addView(body)
        return body
    }

    private fun note(text: String) = TextView(this).apply {
        this.text = text
        textSize = 13f
        setTextColor(Color.GRAY)
    }

    private fun buildUi(): View {
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(16), dp(12), dp(16), dp(32))
        }
        // État en tête, hors du défilement : fixe (vert), flottant (orange), autonome ou
        // différentiel (bleu), pas de position (rouge), arrêté (gris).
        pill = TextView(this).apply {
            textSize = 24f
            setTypeface(typeface, Typeface.BOLD)
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
        }
        pillSub = TextView(this).apply {
            textSize = 14f
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
        }
        badge = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(14), dp(8), dp(14), dp(8))
            addView(pill)
            addView(pillSub)
        }
        // Une action à la fois : « Démarrer » à l'arrêt ; « Reconnecter » et « Arrêter » en marche.
        startBtn = button("Démarrer") { start() }.apply { textSize = 18f }
        reconnectBtn = button("Reconnecter") { RoverService.send(this, RoverService.ACTION_RECONNECT) }
        stopBtn = button("Arrêter") { RoverService.send(this, RoverService.ACTION_STOP) }
        root.addView(row(startBtn, reconnectBtn, stopBtn))
        root.addView(note("Les réglages s'appliquent au prochain démarrage."))
        // Accès à la carte, aux couches et à l’implantation.
        root.addView(button("Relevé et carte") { startActivity(Intent(this, ReleveActivity::class.java)) }.apply { textSize = 17f })
        sky = SkyPlotView(this)
        root.addView(sky)
        skyLegend = note("").apply { gravity = Gravity.CENTER }
        root.addView(skyLegend)
        details = TextView(this).apply {
            textSize = 15f
            setPadding(0, dp(10), 0, dp(4))
            setTextIsSelectable(true)
        }
        root.addView(details)
        linkState = TextView(this).apply { textSize = 13f }
        root.addView(linkState)

        val rx = fold("1. Récepteur GNSS", root, true)
        kind = Spinner(this).apply {
            adapter = ArrayAdapter(context, android.R.layout.simple_spinner_dropdown_item, KINDS.map { it.second })
            setSelection(KINDS.indexOfFirst { it.first == prefs.linkKind }.coerceAtLeast(0))
            onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                override fun onItemSelected(p: AdapterView<*>?, v: View?, pos: Int, id: Long) {
                    prefs.linkKind = KINDS[pos].first
                    refreshDevice()
                }

                override fun onNothingSelected(p: AdapterView<*>?) {}
            }
        }
        rx.addView(kind)
        device = TextView(this).apply { textSize = 15f }
        rx.addView(row(device, button("Choisir l'appareil") { chooseDevice() }))
        baud = Spinner(this).apply {
            adapter = ArrayAdapter(context, android.R.layout.simple_spinner_dropdown_item, BAUDS.map { "$it bauds" })
            setSelection(BAUDS.indexOf(prefs.baud).let { if (it < 0) BAUDS.indexOf(115200) else it })
        }
        baudRow = row(TextView(this).apply { text = "Débit (USB série)" }, baud)
        rx.addView(baudRow)

        val corr = fold("2. Corrections (caster NTRIP)", root, true)
        caster = Spinner(this)
        corr.addView(caster)
        corr.addView(row(
            button("Ajouter") { editCaster(null) },
            button("Modifier") { selectedCaster()?.let { editCaster(it) } ?: toast("aucun caster") },
            button("Supprimer") { deleteCaster() },
        ))

        val pts = fold("Relevé de points et hauteur d'instrument", root, false)
        val outs = fold("Sorties vers les autres applications", root, false)
        mockSw = Switch(this).apply {
            text = "Position fictive pour les autres applications"
            isChecked = prefs.mock
        }
        outs.addView(mockSw)
        outs.addView(note("Dans les options pour les développeurs, choisissez Rover de RTK Community comme application de position fictive."))
        outs.addView(button("Ouvrir les options pour les développeurs") {
            try {
                startActivity(Intent(Settings.ACTION_APPLICATION_DEVELOPMENT_SETTINGS))
            } catch (e: Exception) {
                toast("options pour les développeurs à activer d'abord (À propos › Numéro de build, 7 appuis)")
            }
        })
        nmeaSw = Switch(this).apply {
            text = "Serveur NMEA"
            isChecked = prefs.nmeaTcp
        }
        outs.addView(nmeaSw)
        nmeaPort = EditText(this).apply {
            inputType = InputType.TYPE_CLASS_NUMBER
            setText(prefs.nmeaPort.toString())
        }
        outs.addView(row(TextView(this).apply { text = "Port TCP" }, nmeaPort))
        lanSw = Switch(this).apply {
            text = "Ouvert au réseau local (ordinateur voisin)"
            isChecked = prefs.nmeaLan
        }
        outs.addView(lanSw)
        outs.addView(note("Ajoutez un récepteur TCP à l’adresse 127.0.0.1 et au même port depuis l’application de cartographie."))
        clientSw = Switch(this).apply {
            text = "Client TCP (NMEA envoyé à un serveur)"
            isChecked = prefs.tcpClientOn
        }
        outs.addView(clientSw)
        clientAddr = EditText(this).apply {
            hint = "hôte:port"
            setText(prefs.tcpClientAddress)
            isSingleLine = true
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI
        }
        outs.addView(clientAddr)
        sourceSw = Switch(this).apply {
            text = "Serveur NTRIP (le récepteur sert de base)"
            isChecked = prefs.sourceOn
        }
        outs.addView(sourceSw)
        sourceLabel = note("")
        outs.addView(row(sourceLabel, button("Régler") { editSource() }))
        relaySw = Switch(this).apply {
            text = "Redistribuer les corrections reçues (réseau local, arrêté par défaut)"
            isChecked = prefs.ntripRelayOn
        }
        outs.addView(relaySw)
        relayPort = EditText(this).apply {
            inputType = InputType.TYPE_CLASS_NUMBER
            setText(prefs.ntripRelayPort.toString())
            hint = "2101"
        }
        outs.addView(row(TextView(this).apply { text = "Port du point ROVER" }, relayPort))
        relayLanSw = Switch(this).apply {
            text = "Ouvert au réseau local (sinon : ce téléphone seulement)"
            isChecked = prefs.ntripRelayLan
        }
        outs.addView(relayLanSw)
        relayPassword = EditText(this).apply {
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
            setText(prefs.relayPassword())
            hint = "mot de passe facultatif (utilisateur rover)"
            isSingleLine = true
        }
        outs.addView(row(TextView(this).apply { text = "Mot de passe du point" }, relayPassword))
        outs.addView(note("Décoché : 127.0.0.1, cet appareil seulement. Coché : le Wi-Fi. Quatre clients au plus. Un mot de passe rempli est exigé. Le lien vers le caster, lui, peut être chiffré (TLS) : ce n'est pas le même réglage."))

        hi = EditText(this).apply {
            inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
            setText(if (prefs.instrumentHeight == 0.0) "" else prefs.instrumentHeight.toString())
            hint = "0.000"
        }
        pts.addView(row(TextView(this).apply { text = "Hauteur d'instrument (m, du sol au centre de phase)" }, hi))
        ptName = EditText(this).apply {
            hint = "Nom (P1)"
            isSingleLine = true
        }
        ptCode = EditText(this).apply {
            hint = "Code"
            isSingleLine = true
        }
        pts.addView(row(ptName, ptCode))
        surveyDur = Spinner(this).apply {
            adapter = ArrayAdapter(context, android.R.layout.simple_spinner_dropdown_item, DURATIONS.map { it.second })
            setSelection(2)
        }
        fixedOnly = CheckBox(this).apply {
            text = "Fixe seulement"
            isChecked = true
        }
        pts.addView(row(surveyDur, fixedOnly))
        surveyBtn = button("Relever") { startSurvey() }
        pts.addView(surveyBtn)
        surveyState = note("")
        pts.addView(surveyState)
        pointsView = TextView(this).apply {
            textSize = 13f
            typeface = Typeface.MONOSPACE
        }
        pts.addView(pointsView)
        pts.addView(row(
            button("Exporter CSV") { export("csv") },
            button("Exporter GeoJSON") { export("geojson") },
            button("Tout effacer") { clearPoints() },
        ))

        val journal = fold("Journal", root, false)
        logView = TextView(this).apply {
            textSize = 12f
            typeface = Typeface.MONOSPACE
            setTextIsSelectable(true)
        }
        journal.addView(logView)
        journal.addView(button("Exporter le journal de la session (.zip)") { exportSession() })
        journal.addView(note("Octets du récepteur (GGA, GSV…), état seconde par seconde et événements de la dernière session, pour le diagnostic. Aucun mot de passe."))
        val scroll = ScrollView(this).apply {
            addView(root)
            clipToPadding = false
        }
        val top = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(16), dp(8), dp(16), dp(4))
            addView(badge)
        }
        val screen = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            addView(top)
            addView(scroll, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))
        }
        // Android 15 et suivants dessinent l'application sous la barre de navigation : le bas de
        // l'écran (journal, boutons) reste accessible au-dessus d'elle et du clavier.
        if (Build.VERSION.SDK_INT >= 35) {
            scroll.setOnApplyWindowInsetsListener { v, insets ->
                val b = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.ime()).bottom
                v.setPadding(v.paddingLeft, v.paddingTop, v.paddingRight, b)
                insets
            }
        }
        return screen
    }

    // ------------------------------------------------------------------ réglages

    private fun saveForm() {
        prefs.baud = BAUDS[baud.selectedItemPosition.coerceIn(0, BAUDS.size - 1)]
        prefs.mock = mockSw.isChecked
        prefs.nmeaTcp = nmeaSw.isChecked
        prefs.nmeaLan = lanSw.isChecked
        prefs.sourceOn = sourceSw.isChecked
        prefs.ntripRelayOn = relaySw.isChecked
        prefs.ntripRelayLan = relayLanSw.isChecked
        relayPort.text.toString().toIntOrNull()?.takeIf { it in 1024..65535 }?.let { prefs.ntripRelayPort = it }
        prefs.setRelayPassword(relayPassword.text.toString())
        prefs.tcpClientOn = clientSw.isChecked
        val ca = clientAddr.text.toString().trim()
        if (ca.isEmpty() || runCatching { Links.hostPort(ca) }.isSuccess) {
            prefs.tcpClientAddress = ca
        } else {
            toast("client TCP : adresse attendue sous la forme hôte:port")
        }
        nmeaPort.text.toString().toIntOrNull()?.takeIf { it in 1024..65535 }?.let { prefs.nmeaPort = it }
        prefs.instrumentHeight = hi.text.toString().replace(',', '.').toDoubleOrNull() ?: 0.0
        prefs.selectedCaster = selectedCaster()?.id.orEmpty()
    }

    private fun refreshDevice() {
        device.text = when (prefs.linkKind) {
            "usb" -> {
                val d = UsbSerialLink.find(this, prefs.usbDevice)
                if (d != null) "${d.productName ?: "USB"} (${UsbSerialLink.driverFor(d)?.title})" else "aucun récepteur USB branché"
            }
            "bt" -> if (prefs.btAddress.isEmpty()) "aucun appareil choisi" else "${prefs.btName} (${prefs.btAddress})"
            "ble" -> if (prefs.bleAddress.isEmpty()) "aucun appareil choisi" else "${prefs.bleName} (${prefs.bleAddress})"
            else -> prefs.tcpAddress.ifEmpty { "adresse à donner" }
        }
        baudRow.visibility = if (prefs.linkKind == "usb") View.VISIBLE else View.GONE
    }

    private fun refreshCasters() {
        casterList = listOf<Caster?>(null) + prefs.casters().sortedBy { it.name }
        val labels = casterList.map(ClientNtrip::libelle)
        caster.adapter = ArrayAdapter(this, android.R.layout.simple_spinner_dropdown_item, labels)
        val i = casterList.indexOfFirst { it?.id.orEmpty() == prefs.selectedCaster }
        if (i >= 0) caster.setSelection(i)
    }

    private fun selectedCaster(): Caster? = casterList.getOrNull(caster.selectedItemPosition)

    private fun deleteCaster() {
        val c = selectedCaster() ?: return toast("aucun caster")
        AlertDialog.Builder(this)
            .setMessage("Supprimer « ${c.name} » et son mot de passe ?")
            .setPositiveButton("Supprimer") { _, _ ->
                prefs.removeCaster(c.id)
                refreshCasters()
            }
            .setNegativeButton("Annuler", null)
            .show()
    }

    private fun editCaster(existing: Caster?) {
        val form = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), 0)
        }
        fun field(hint: String, value: String, type: Int = InputType.TYPE_CLASS_TEXT) = EditText(this).apply {
            this.hint = hint
            setText(value)
            inputType = type
            isSingleLine = true
        }.also { form.addView(it) }
        val name = field("Nom (ex. RTK Community)", existing?.name ?: "")
        val host = field("Hôte (ex. caster.exemple.fr)", existing?.host ?: "", InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI)
        val port = field("Port", (existing?.port ?: 2101).toString(), InputType.TYPE_CLASS_NUMBER)
        val mount = field("Point de montage (NEAR, VBS, base)", existing?.mountpoint ?: "NEAR")
        val listeMontages = button("Liste des points de montage") {}
        form.addView(listeMontages)
        val user = field("Utilisateur", existing?.user ?: "")
        val keep = existing != null && prefs.hasPassword(existing.id)
        val pass = field(
            if (keep) "Mot de passe (inchangé si vide)" else "Mot de passe",
            "",
            InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD,
        )
        val v1 = CheckBox(this).apply {
            text = "NTRIP version 1 (anciens casters)"
            isChecked = existing?.version == 1
        }
        form.addView(v1)
        val gga = CheckBox(this).apply {
            text = "Envoyer la position du récepteur au caster (NMEA GGA)"
            isChecked = existing?.sendGga ?: true
        }
        form.addView(gga)
        var ggaAnnonce: String? = null
        fun actualiserGga() {
            val montage = mount.text.toString().trim()
            val exige = ClientNtrip.exigeGga(montage) || montage == ggaAnnonce
            if (exige) gga.isChecked = true
            gga.isEnabled = !exige
            gga.text = if (exige) "Position du récepteur transmise au caster (GGA requis)"
                else "Envoyer la position du récepteur au caster (NMEA GGA)"
        }
        mount.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) = Unit
            override fun afterTextChanged(s: Editable?) = actualiserGga()
        })
        listeMontages.setOnClickListener {
            pickMountpoint(host.text.toString().trim(), port.text.toString().toIntOrNull() ?: 2101) {
                ggaAnnonce = if (it.exigeGga) it.mountpoint else null
                mount.setText(it.mountpoint)
            }
        }
        actualiserGga()
        val tls = CheckBox(this).apply {
            text = "NTRIP chiffré (TLS, port 443 en général)"
            isChecked = existing?.tls ?: false
        }
        form.addView(tls)
        AlertDialog.Builder(this)
            .setTitle(if (existing == null) "Nouveau caster" else "Modifier le caster")
            .setView(ScrollView(this).apply { addView(form) })
            .setPositiveButton("Enregistrer") { _, _ ->
                val h = host.text.toString().trim()
                val m = mount.text.toString().trim()
                if (h.isEmpty() || m.isEmpty() || m.any { it == '/' || it == ' ' || it.code > 126 }) {
                    toast("hôte et point de montage (sans espace ni « / ») requis")
                    return@setPositiveButton
                }
                val c = Caster(
                    id = existing?.id ?: UUID.randomUUID().toString(),
                    name = name.text.toString().trim().ifEmpty { h },
                    host = h,
                    port = port.text.toString().toIntOrNull()?.takeIf { it in 1..65535 } ?: 2101,
                    mountpoint = m,
                    user = user.text.toString().trim(),
                    version = if (v1.isChecked) 1 else 2,
                    sendGga = gga.isChecked || ClientNtrip.exigeGga(m),
                    tls = tls.isChecked,
                )
                val pw = pass.text.toString()
                prefs.saveCaster(c, if (pw.isEmpty() && keep) null else pw)
                prefs.selectedCaster = c.id
                refreshCasters()
            }
            .setNegativeButton("Annuler", null)
            .show()
    }

    private fun refreshSource() {
        val s = prefs.source
        sourceLabel.text = if (s.host.isEmpty()) {
            "caster à régler"
        } else {
            "${s.host}:${s.port}/${s.mountpoint} (NTRIP ${s.version}${if (s.tls) ", TLS" else ""}${if (prefs.sourceRaw) ", flux brut" else ", RTCM 3"})"
        }
    }

    /** Caster qui recevra le flux du récepteur. */
    private fun editSource() {
        val s = prefs.source
        val form = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), 0)
        }
        fun field(hint: String, value: String, type: Int = InputType.TYPE_CLASS_TEXT) = EditText(this).apply {
            this.hint = hint
            setText(value)
            inputType = type
            isSingleLine = true
        }.also { form.addView(it) }
        val host = field("Hôte du caster", s.host, InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI)
        val port = field("Port", (if (s.port == 0) 2101 else s.port).toString(), InputType.TYPE_CLASS_NUMBER)
        val mount = field("Point de montage de la base", s.mountpoint)
        val v2 = CheckBox(this).apply {
            text = "NTRIP version 2 (utilisateur et mot de passe)"
            isChecked = s.version == 2
        }
        form.addView(v2)
        val user = field("Utilisateur (NTRIP 2)", s.user)
        val pass = field(
            if (prefs.hasPassword(Prefs.SOURCE_ID)) "Mot de passe de la source (inchangé si vide)" else "Mot de passe de la source",
            "",
            InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD,
        )
        val tls = CheckBox(this).apply {
            text = "TLS"
            isChecked = s.tls
        }
        form.addView(tls)
        val raw = CheckBox(this).apply {
            text = "Tout le flux du récepteur (sinon : ses trames RTCM 3 seulement)"
            isChecked = prefs.sourceRaw
        }
        form.addView(raw)
        form.addView(note("Le récepteur doit produire du RTCM 3 (profil de base) pour servir de base."))
        AlertDialog.Builder(this)
            .setTitle("Serveur NTRIP")
            .setView(ScrollView(this).apply { addView(form) })
            .setPositiveButton("Enregistrer") { _, _ ->
                val h = host.text.toString().trim()
                val m = mount.text.toString().trim()
                if (h.isEmpty() || m.isEmpty() || m.any { it == '/' || it == ' ' || it.code > 126 }) {
                    toast("hôte et point de montage (sans espace ni « / ») requis")
                    return@setPositiveButton
                }
                if (v2.isChecked && user.text.isBlank()) {
                    toast("utilisateur requis en NTRIP 2")
                    return@setPositiveButton
                }
                prefs.source = Caster(
                    id = Prefs.SOURCE_ID, name = "source", host = h,
                    port = port.text.toString().toIntOrNull()?.takeIf { it in 1..65535 } ?: 2101,
                    mountpoint = m, user = user.text.toString().trim(),
                    version = if (v2.isChecked) 2 else 1, sendGga = false, tls = tls.isChecked,
                )
                prefs.sourceRaw = raw.isChecked
                val pw = pass.text.toString()
                if (pw.isNotEmpty()) prefs.setSourcePassword(pw)
                if (!prefs.hasPassword(Prefs.SOURCE_ID)) toast("mot de passe de la source requis")
                refreshSource()
            }
            .setNegativeButton("Annuler", null)
            .show()
    }

    private fun pickMountpoint(host: String, port: Int, pick: (Sourcetable.Entry) -> Unit) {
        if (host.isEmpty()) return toast("indiquer l'hôte d'abord")
        toast("lecture de la table des sources…")
        val fix = RoverService.snapshot.position?.optJSONObject("fix")
        val lat = fix?.takeUnless { it.isNull("lat") }?.getDouble("lat")
        val lon = fix?.takeUnless { it.isNull("lon") }?.getDouble("lon")
        Thread {
            val res = runCatching { Sourcetable.fetch(host, port, lat, lon) }
            ui.post {
                res.onSuccess { list ->
                    if (list.isEmpty()) {
                        toast("table des sources vide")
                    } else {
                        AlertDialog.Builder(this)
                            .setTitle("Points de montage")
                            .setItems(list.map { it.label }.toTypedArray()) { _, i -> pick(list[i]) }
                            .show()
                    }
                }.onFailure { toast("table des sources : ${it.message}") }
            }
        }.start()
    }

    // ------------------------------------------------------------------ choix de l'appareil

    private fun chooseDevice() {
        when (prefs.linkKind) {
            "usb" -> chooseUsb()
            "bt" -> withPermissions(btConnect()) { chooseBluetooth() }
            "ble" -> withPermissions(bleScan()) { scanBle() }
            else -> askTcp()
        }
    }

    private fun usbPermissionIntent(): PendingIntent = PendingIntent.getBroadcast(
        this, 0, Intent(ACTION_USB_PERMISSION).setPackage(packageName),
        if (Build.VERSION.SDK_INT >= 31) PendingIntent.FLAG_MUTABLE else 0,
    )

    private fun chooseUsb() {
        val list = UsbSerialLink.candidates(this)
        if (list.isEmpty()) return toast("aucun récepteur USB branché (câble OTG)")
        val names = list.map { "${it.productName ?: "USB"} — ${UsbSerialLink.ident(it)} (${UsbSerialLink.driverFor(it)?.title})" }
        AlertDialog.Builder(this)
            .setTitle("Récepteur USB")
            .setItems(names.toTypedArray()) { _, i -> useUsb(list[i]) }
            .show()
    }

    private fun useUsb(d: UsbDevice) {
        prefs.linkKind = "usb"
        prefs.usbDevice = UsbSerialLink.ident(d)
        kind.setSelection(0)
        refreshDevice()
        val um = getSystemService(Context.USB_SERVICE) as UsbManager
        if (!um.hasPermission(d)) um.requestPermission(d, usbPermissionIntent())
    }

    /** Récepteur branché alors que l'application l'ouvre (filtre USB du manifeste) : déjà autorisé. */
    private fun usbAttached(i: Intent?) {
        if (i?.action != UsbManager.ACTION_USB_DEVICE_ATTACHED) return
        val d: UsbDevice? = if (Build.VERSION.SDK_INT >= 33) {
            i.getParcelableExtra(UsbManager.EXTRA_DEVICE, UsbDevice::class.java)
        } else {
            @Suppress("DEPRECATION") i.getParcelableExtra(UsbManager.EXTRA_DEVICE)
        }
        if (d == null || UsbSerialLink.driverFor(d) == null) return
        useUsb(d)
        toast("récepteur USB : ${d.productName ?: UsbSerialLink.ident(d)}")
        if (RoverService.snapshot.running) RoverService.send(this, RoverService.ACTION_RECONNECT)
    }

    @SuppressLint("MissingPermission")
    private fun chooseBluetooth() {
        val bm = getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
        val ad = bm.adapter ?: return toast("pas de Bluetooth sur ce téléphone")
        if (!ad.isEnabled) return toast("activer le Bluetooth")
        val devs = ad.bondedDevices.toList().sortedBy { it.name ?: it.address }
        if (devs.isEmpty()) return toast("aucun appareil appairé : appairer le récepteur dans les réglages Bluetooth")
        AlertDialog.Builder(this)
            .setTitle("Appareils appairés")
            .setItems(devs.map { "${it.name ?: "?"} (${it.address})" }.toTypedArray()) { _, i ->
                prefs.btAddress = devs[i].address
                prefs.btName = devs[i].name ?: ""
                refreshDevice()
            }
            .show()
    }

    @SuppressLint("MissingPermission")
    private fun scanBle() {
        val bm = getSystemService(Context.BLUETOOTH_SERVICE) as BluetoothManager
        val ad = bm.adapter ?: return toast("pas de Bluetooth sur ce téléphone")
        if (!ad.isEnabled) return toast("activer le Bluetooth")
        val scanner = ad.bluetoothLeScanner ?: return toast("Bluetooth LE indisponible")
        val found = LinkedHashMap<String, String>()
        val cb = object : ScanCallback() {
            override fun onScanResult(type: Int, r: ScanResult) {
                val name = r.device.name ?: r.scanRecord?.deviceName ?: ""
                if (name.isNotEmpty() || !found.containsKey(r.device.address)) found[r.device.address] = name
            }
        }
        val wait = AlertDialog.Builder(this).setMessage("Recherche des appareils Bluetooth LE…").setCancelable(false).show()
        scanner.startScan(cb)
        ui.postDelayed({
            try { scanner.stopScan(cb) } catch (_: Exception) { }
            wait.dismiss()
            val devs = found.entries.sortedWith(compareBy({ it.value.isEmpty() }, { it.value }))
            if (devs.isEmpty()) return@postDelayed toast("aucun appareil Bluetooth LE trouvé")
            AlertDialog.Builder(this)
                .setTitle("Appareils Bluetooth LE")
                .setItems(devs.map { "${it.value.ifEmpty { "sans nom" }} (${it.key})" }.toTypedArray()) { _, i ->
                    prefs.bleAddress = devs[i].key
                    prefs.bleName = devs[i].value
                    refreshDevice()
                }
                .show()
        }, 6000)
    }

    private fun askTcp() {
        val e = EditText(this).apply {
            hint = "192.168.4.1:8080"
            setText(prefs.tcpAddress)
            isSingleLine = true
        }
        AlertDialog.Builder(this)
            .setTitle("Récepteur en TCP (hôte:port)")
            .setView(e)
            .setPositiveButton("Enregistrer") { _, _ ->
                val s = e.text.toString().trim()
                try {
                    Links.hostPort(s)
                    prefs.tcpAddress = s
                    refreshDevice()
                } catch (x: Exception) {
                    toast(x.message ?: "adresse invalide")
                }
            }
            .setNegativeButton("Annuler", null)
            .show()
    }

    // ------------------------------------------------------------------ autorisations et démarrage

    private fun btConnect(): List<String> =
        if (Build.VERSION.SDK_INT >= 31) listOf(Manifest.permission.BLUETOOTH_CONNECT) else emptyList()

    private fun bleScan(): List<String> = if (Build.VERSION.SDK_INT >= 31) {
        listOf(Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT)
    } else {
        listOf(Manifest.permission.ACCESS_FINE_LOCATION)
    }

    /** Autorisations facultatives : leur refus n'empêche rien (notification de l'état). */
    private val optional = setOf("android.permission.POST_NOTIFICATIONS")

    private fun withPermissions(perms: List<String>, then: () -> Unit) {
        val missing = perms.filter { checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
        if (missing.isEmpty()) return then()
        afterPermissions = then
        requestPermissions(missing.toTypedArray(), 1)
    }

    override fun onRequestPermissionsResult(code: Int, perms: Array<out String>, results: IntArray) {
        super.onRequestPermissionsResult(code, perms, results)
        val then = afterPermissions
        afterPermissions = null
        val refused = perms.filterIndexed { i, p ->
            results.getOrElse(i) { PackageManager.PERMISSION_DENIED } != PackageManager.PERMISSION_GRANTED && p !in optional
        }
        if (refused.isEmpty()) then?.invoke() else toast("autorisation refusée : Bluetooth")
    }

    private fun start() {
        saveForm()
        val perms = ArrayList<String>()
        if (Build.VERSION.SDK_INT >= 33) perms += Manifest.permission.POST_NOTIFICATIONS
        if (prefs.linkKind == "bt" || prefs.linkKind == "ble") perms += btConnect()
        withPermissions(perms) {
            if (prefs.selectedCaster.isEmpty()) toast("sans caster : récepteur seul, sans corrections")
            confirmerGga(this, prefs) { RoverService.send(this, RoverService.ACTION_START) }
        }
    }

    // ------------------------------------------------------------------ affichage de l'état

    private fun color(q: String, ok: Boolean): Int = when {
        !ok -> Color.rgb(110, 116, 113)
        q == "fixed" -> Color.rgb(30, 122, 60)
        q == "float" -> Color.rgb(176, 112, 0)
        q == "dgnss" || q == "autonomous" -> Color.rgb(40, 94, 155)
        else -> Color.rgb(163, 39, 31)
    }

    private fun corrections(state: String): String = when (state) {
        "connected" -> "reçues"
        "connecting" -> "connexion"
        "waiting_position" -> "attente de la position"
        "retry" -> "reprise"
        "auth_refused" -> "identifiants refusés"
        "not_found" -> "point de montage inconnu"
        "conflict" -> "identifiants déjà utilisés ailleurs"
        "disabled" -> "aucun caster"
        else -> state
    }

    private fun render(s: RoverService.Snapshot) {
        val p = s.position
        val fix = p?.optJSONObject("fix")
        val stale = p?.optBoolean("stale", true) ?: true
        val q = fix?.optString("quality") ?: ""
        val ok = s.running && fix != null && !stale
        pill.text = when {
            !s.running -> "Arrêté"
            !ok -> "Pas de position"
            else -> Quality.label(q)
        }
        pillSub.text = when {
            !s.running -> "« Démarrer » pour relier le récepteur"
            ok && fix != null -> headline(fix, p)
            else -> s.link
        }
        badge.background = GradientDrawable().apply {
            cornerRadius = dp(18).toFloat()
            setColor(color(q, ok))
        }
        sky.visibility = if (s.running) View.VISIBLE else View.GONE
        sky.update(if (ok) fix else null)
        skyLegend.text = if (ok) SkyPlotView.legend(sky.satellites()) else ""
        details.text = if (fix == null) "" else describe(fix, p)
        val nmea = s.status?.optJSONArray("nmea_outputs")
        val outputs = (0 until (nmea?.length() ?: 0)).mapNotNull { i ->
            nmea?.optJSONObject(i)?.let { o ->
                val addr = if (o.isNull("address")) "" else " " + o.optString("address")
                "${o.optString("label")}$addr : ${o.optInt("clients")} client(s), ${o.optLong("sentences_sent")} phrases"
            }
        }
        val src = s.status?.optJSONObject("ntrip_server")
        linkState.text = buildString {
            append("Liaison : ").append(s.link)
            if (s.mock.isNotEmpty()) append("\nPosition fictive : ").append(s.mock)
            for (o in outputs) append('\n').append(o)
            if (src != null && src.optBoolean("enabled")) {
                val st = src.optString("state")
                append("\nServeur NTRIP : ").append(if (st == "connected") "envoi en cours" else corrections(st))
                append(" (").append(src.optLong("bytes_out")).append(" o envoyés)")
            }
        }
        logView.text = s.log.joinToString("\n")
        startBtn.visibility = if (s.running) View.GONE else View.VISIBLE
        reconnectBtn.visibility = if (s.running) View.VISIBLE else View.GONE
        stopBtn.visibility = if (s.running) View.VISIBLE else View.GONE
        survey?.let { surveyEpoch(it, if (stale) null else fix) }
    }

    // ------------------------------------------------------------------ relevé de points

    private fun pointsFile() = java.io.File(filesDir, "points.json")

    private fun loadPoints() {
        points.clear()
        try {
            val f = pointsFile()
            if (f.exists()) {
                val a = org.json.JSONArray(f.readText())
                for (i in 0 until a.length()) points += Survey.fromJson(a.getJSONObject(i))
            }
        } catch (_: Exception) { }
        renderPoints()
    }

    private fun savePoints() {
        val a = org.json.JSONArray()
        for (p in points) a.put(Survey.toJson(p))
        pointsFile().writeText(a.toString())
    }

    private fun renderPoints() {
        pointsView.text = if (points.isEmpty()) {
            "aucun point relevé"
        } else {
            points.takeLast(8).reversed().joinToString("\n") { p ->
                val disp = if (p.sdE != null && p.sdN != null) " ±%.3f".format(Math.hypot(p.sdE, p.sdN)) else ""
                "${p.name.padEnd(8)} ${p.quality}, ${p.n} ép.$disp" + if (p.code.isNotEmpty()) " (${p.code})" else ""
            } + "\n${points.size} point(s) dans l'application"
        }
    }

    private fun startSurvey() {
        if (survey != null) return
        val fix = RoverService.snapshot.position?.optJSONObject("fix")
        if (fix == null || RoverService.snapshot.position?.optBoolean("stale", true) != false) {
            surveyState.text = "relevé impossible : aucune position récente"
            return
        }
        survey = SurveyRun(
            DURATIONS[surveyDur.selectedItemPosition.coerceIn(0, DURATIONS.size - 1)].first,
            System.currentTimeMillis(), fixedOnly.isChecked,
            ptName.text.toString().trim(), ptCode.text.toString().trim(),
        )
        surveyBtn.isEnabled = false
        surveyState.text = "relevé en cours…"
    }

    private fun surveyEpoch(run: SurveyRun, fix: JSONObject?) {
        if (fix != null) {
            val t = fix.optString("utc_time")
            if (t != run.lastTime) {
                run.lastTime = t
                if (!run.fixedOnly || fix.optString("quality") == "fixed") Survey.sample(fix)?.let { run.samples += it }
            }
        }
        val elapsed = (System.currentTimeMillis() - run.start) / 1000
        val left = maxOf(0, run.secs - elapsed)
        surveyState.text = "relevé : ${run.samples.size} époque(s)" + (if (run.fixedOnly) " fixe(s)" else "") +
            (if (left > 0) ", encore $left s" else "")
        val done = if (run.secs == 0) run.samples.isNotEmpty() else elapsed >= run.secs
        // Sans époque utile 30 s après la durée prévue (pas de fixe), le relevé s'arrête.
        if (done || elapsed > run.secs + 30) finishSurvey(run)
    }

    private fun finishSurvey(run: SurveyRun) {
        survey = null
        surveyBtn.isEnabled = true
        val name = run.name.ifEmpty { "P${points.size + 1}" }
        val time = java.text.SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss'Z'", java.util.Locale.ROOT)
            .apply { timeZone = java.util.TimeZone.getTimeZone("UTC") }
            .format(java.util.Date())
        val base = RoverService.snapshot.position?.optJSONObject("corrections")?.let {
            if (it.isNull("mountpoint")) "" else it.optString("mountpoint")
        } ?: ""
        val p = Survey.average(run.samples, prefs.instrumentHeight, name, run.code, time, base)
        if (p == null) {
            surveyState.text = "relevé abandonné : aucune époque " + if (run.fixedOnly) "fixe" else "valable"
            return
        }
        points += p
        savePoints()
        renderPoints()
        surveyState.text = "point « ${p.name} » : ${p.n} époque(s), ${p.quality}"
        ptName.setText(Survey.nextName(p.name))
    }

    private fun export(kind: String) {
        if (points.isEmpty()) return toast("aucun point à exporter")
        val stamp = java.text.SimpleDateFormat("yyyyMMdd-HHmmss", java.util.Locale.ROOT).format(java.util.Date())
        val (mime, text) = if (kind == "csv") {
            "text/csv" to "\ufeff" + Survey.csv(points)
        } else {
            "application/geo+json" to Survey.geoJson(points)
        }
        pendingExport = text
        val i = Intent(Intent.ACTION_CREATE_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE)
            .setType(mime)
            .putExtra(Intent.EXTRA_TITLE, "points-$stamp.$kind")
        try {
            startActivityForResult(i, EXPORT)
        } catch (e: Exception) {
            pendingExport = null
            toast("aucune application pour enregistrer le fichier")
        }
    }

    /** Archive de la dernière session (récepteur, état, journal), enregistrée où l'on veut. */
    private fun exportSession() {
        val dir = SessionLog.latest(this) ?: return toast("aucune session enregistrée : « Démarrer » d'abord")
        pendingSession = dir
        val i = Intent(Intent.ACTION_CREATE_DOCUMENT)
            .addCategory(Intent.CATEGORY_OPENABLE)
            .setType("application/zip")
            .putExtra(Intent.EXTRA_TITLE, "rtkc-rover-${dir.name}.zip")
        try {
            startActivityForResult(i, EXPORT_LOG)
        } catch (e: Exception) {
            pendingSession = null
            toast("aucune application pour enregistrer le fichier")
        }
    }

    private fun writeSession(uri: android.net.Uri, dir: java.io.File) {
        toast("archive en cours…")
        Thread {
            val r = runCatching {
                contentResolver.openOutputStream(uri)?.use { SessionLog.zip(dir, it) }
                    ?: throw java.io.IOException("fichier inaccessible")
            }
            ui.post {
                r.onSuccess { toast("journal exporté : à envoyer pour analyse") }
                    .onFailure { toast("export du journal : ${it.message}") }
            }
        }.start()
    }

    @Deprecated("Activity du système (sans AndroidX)")
    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        @Suppress("DEPRECATION")
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode == EXPORT_LOG) {
            val dir = pendingSession
            pendingSession = null
            val uri = data?.data
            if (resultCode == RESULT_OK && uri != null && dir != null) writeSession(uri, dir)
            return
        }
        if (requestCode != EXPORT) return
        val text = pendingExport
        pendingExport = null
        val uri = data?.data
        if (resultCode != RESULT_OK || uri == null || text == null) return
        try {
            contentResolver.openOutputStream(uri)?.use { it.write(text.toByteArray(Charsets.UTF_8)) }
            toast("points exportés")
        } catch (e: Exception) {
            toast("export : ${e.message}")
        }
    }

    /** Effacement en deux temps : second appui dans les 5 s. */
    private fun clearPoints() {
        val now = System.currentTimeMillis()
        if (now - clearArmed > 5000) {
            clearArmed = now
            toast("appuyer encore pour effacer les ${points.size} point(s)")
            return
        }
        clearArmed = 0
        points.clear()
        savePoints()
        renderPoints()
    }

    /** Ligne courte sous l'état : précision, satellites, âge des corrections. */
    private fun headline(fix: JSONObject, p: JSONObject?): String {
        fun d(k: String): Double? = if (fix.isNull(k)) null else fix.optDouble(k)
        val parts = ArrayList<String>()
        val sLat = d("sigma_lat_m")
        val sLon = d("sigma_lon_m")
        if (sLat != null && sLon != null) {
            val h = Math.hypot(sLat, sLon)
            parts += if (h < 1.0) "± %.0f cm".format(h * 100) else "± %.1f m".format(h)
        }
        parts += "${fix.optInt("satellites_used")} sat"
        val age = d("correction_age_s")
        val c = p?.optJSONObject("corrections")
        when {
            age != null -> parts += "corrections %.0f s".format(age)
            c != null -> parts += "corrections : " + corrections(c.optString("state"))
        }
        return parts.joinToString("  ·  ")
    }

    private fun describe(fix: JSONObject, p: JSONObject): String = buildString {
        fun d(k: String): Double? = if (fix.isNull(k)) null else fix.optDouble(k)
        val hiV = prefs.instrumentHeight
        val lat = d("lat")
        val lon = d("lon")
        if (lat != null && lon != null) append("%.8f°  %.8f°\n".format(lat, lon))
        d("height_ellipsoidal_m")?.let { append("h ellipsoïdale (sol) %.3f m".format(it - hiV)) }
        d("height_msl_m")?.let { append("  ·  altitude %.3f m".format(it - hiV)) }
        append('\n')
        val sLat = d("sigma_lat_m")
        val sLon = d("sigma_lon_m")
        if (sLat != null && sLon != null) {
            append("Précision (1σ) : plan %.3f m".format(Math.hypot(sLat, sLon)))
            d("sigma_height_m")?.let { append(", haut %.3f m".format(it)) }
            append('\n')
        }
        append("Satellites : ${fix.optInt("satellites_used")}")
        d("hdop")?.let { append(" (HDOP %.1f)".format(it)) }
        d("correction_age_s")?.let { append("  ·  âge des corrections %.1f s".format(it)) }
        val c = p.optJSONObject("corrections")
        if (c != null) {
            append("\nCorrections : ").append(corrections(c.optString("state")))
            if (!c.isNull("mountpoint")) append(" (").append(c.optString("mountpoint")).append(')')
            if (!c.isNull("base_distance_km")) append(", base à %.1f km".format(c.optDouble("base_distance_km")))
        }
    }

    private fun toast(msg: String) = Toast.makeText(this, msg, Toast.LENGTH_LONG).show()

    /** Arrêt inattendu lors de la dernière utilisation : la trace, à envoyer pour correction. */
    private fun showCrash(trace: String) {
        val short = trace.lines().take(14).joinToString("\n")
        AlertDialog.Builder(this)
            .setTitle("L'application s'est arrêtée la dernière fois")
            .setMessage("Le détail ci-dessous permet de corriger le problème : « Partager » l'envoie (courriel, messagerie).\n\n$short")
            .setPositiveButton("Partager") { _, _ ->
                val send = Intent(Intent.ACTION_SEND)
                    .setType("text/plain")
                    .putExtra(Intent.EXTRA_SUBJECT, "Rover de RTK Community : arrêt inattendu")
                    .putExtra(Intent.EXTRA_TEXT, trace)
                try {
                    startActivity(Intent.createChooser(send, "Envoyer le détail"))
                } catch (_: Exception) {
                    toast("aucune application pour partager")
                }
            }
            .setNegativeButton("Fermer", null)
            .show()
    }
}
