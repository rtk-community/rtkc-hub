package fr.rtkc.rover

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.UUID

/** Caster enregistré dans la liste des corrections. Le mot de passe est rangé à part. */
data class Caster(
    val id: String,
    val name: String,
    val host: String,
    val port: Int,
    val mountpoint: String,
    val user: String,
    val version: Int,
    val sendGga: Boolean,
    val tls: Boolean = false,
) {
    val label: String get() = "$name : $mountpoint ($host:$port)"

    fun toJson(): JSONObject = JSONObject()
        .put("id", id).put("name", name).put("host", host).put("port", port)
        .put("mountpoint", mountpoint).put("user", user).put("version", version)
        .put("send_gga", sendGga).put("tls", tls)

    companion object {
        fun fromJson(o: JSONObject) = Caster(
            id = o.optString("id", UUID.randomUUID().toString()),
            name = o.optString("name"),
            host = o.optString("host"),
            port = o.optInt("port", 2101),
            mountpoint = o.optString("mountpoint"),
            user = o.optString("user"),
            version = o.optInt("version", 2),
            sendGga = o.optBoolean("send_gga", true),
            tls = o.optBoolean("tls", false),
        )
    }
}

/** Réglages de l'application (stockage privé). */
class Prefs(ctx: Context) {
    private val p = ctx.getSharedPreferences("rover", Context.MODE_PRIVATE)
    private val secrets = ctx.getSharedPreferences("rover_secrets", Context.MODE_PRIVATE)

    private fun str(k: String, def: String) = p.getString(k, def) ?: def
    private fun put(k: String, v: String) = p.edit().putString(k, v).apply()

    init {
        synchronized(p) {
            ClientNtrip.profilInitial(p.all.isEmpty(), secrets.all.isEmpty())?.let {
                p.edit().putString("casters", JSONArray().put(it.toJson()).toString())
                    .putString("caster", it.id).apply()
            }
        }
    }

    /** "usb", "bt", "ble" ou "tcp". */
    var linkKind: String
        get() = str("link_kind", "usb")
        set(v) = put("link_kind", v)

    /** Récepteur USB choisi : "vvvv:pppp" (fabricant et produit, en hexadécimal). */
    var usbDevice: String
        get() = str("usb_device", "")
        set(v) = put("usb_device", v)

    var btAddress: String
        get() = str("bt_address", "")
        set(v) = put("bt_address", v)

    var btName: String
        get() = str("bt_name", "")
        set(v) = put("bt_name", v)

    var bleAddress: String
        get() = str("ble_address", "")
        set(v) = put("ble_address", v)

    var bleName: String
        get() = str("ble_name", "")
        set(v) = put("ble_name", v)

    /** "hôte:port" d'un récepteur ou d'une passerelle en TCP (ESP32 en Wi-Fi, ser2net…). */
    var tcpAddress: String
        get() = str("tcp_address", "")
        set(v) = put("tcp_address", v)

    var baud: Int
        get() = p.getInt("baud", 115200)
        set(v) = p.edit().putInt("baud", v).apply()

    /** Arrêtée par défaut : elle demande un réglage dans les options pour les développeurs. */
    var mock: Boolean
        get() = p.getBoolean("mock", false)
        set(v) = p.edit().putBoolean("mock", v).apply()

    var nmeaTcp: Boolean
        get() = p.getBoolean("nmea_tcp", true)
        set(v) = p.edit().putBoolean("nmea_tcp", v).apply()

    var nmeaPort: Int
        get() = p.getInt("nmea_port", 10110)
        set(v) = p.edit().putInt("nmea_port", v).apply()

    /** Serveur NMEA accessible sur le réseau local. */
    var nmeaLan: Boolean
        get() = p.getBoolean("nmea_lan", false)
        set(v) = p.edit().putBoolean("nmea_lan", v).apply()

    /** Sortie « client TCP » : le NMEA envoyé à un serveur distant (hôte:port). */
    var tcpClientOn: Boolean
        get() = p.getBoolean("tcp_client_on", false)
        set(v) = p.edit().putBoolean("tcp_client_on", v).apply()

    var tcpClientAddress: String
        get() = str("tcp_client_address", "")
        set(v) = put("tcp_client_address", v)

    /** Hauteur d'instrument (m) : du point au sol au centre de phase de l'antenne. */
    var instrumentHeight: Double
        get() = str("instrument_height", "0").toDoubleOrNull() ?: 0.0
        set(v) = put("instrument_height", v.toString())

    // Relevé (écran « Relevé et carte ») : règles d'acceptation d'un point, fond de carte.
    var releveFixe: Boolean
        get() = p.getBoolean("releve_fixe", true)
        set(v) = p.edit().putBoolean("releve_fixe", v).apply()

    var releveEpoques: Int
        get() = p.getInt("releve_epoques", 5)
        set(v) = p.edit().putInt("releve_epoques", v).apply()

    /** Dispersion horizontale maximale (cm) ; 0 : pas de limite. */
    var releveDispersionCm: Float
        get() = p.getFloat("releve_dispersion_cm", 3f)
        set(v) = p.edit().putFloat("releve_dispersion_cm", v).apply()

    /** Âge maximal des corrections (s) ; 0 : pas de limite. */
    var releveAgeMax: Float
        get() = p.getFloat("releve_age_max", 10f)
        set(v) = p.edit().putFloat("releve_age_max", v).apply()

    var releveFond: String
        get() = str("releve_fond", "plan")
        set(v) = put("releve_fond", v)

    var releveCadastre: Boolean
        get() = p.getBoolean("releve_cadastre", false)
        set(v) = p.edit().putBoolean("releve_cadastre", v).apply()

    var projetActif: String
        get() = str("projet_actif", Projets.INITIAL)
        set(v) = put("projet_actif", v)

    private val cleCouche: String
        get() = if (projetActif == Projets.INITIAL) "releve_couche" else "releve_couche_$projetActif"

    var releveCouche: String
        get() = str(cleCouche, "")
        set(v) = put(cleCouche, v)

    var selectedCaster: String
        get() = str("caster", "")
        set(v) = put("caster", v)

    fun casters(): List<Caster> {
        val a = JSONArray(str("casters", "[]"))
        return (0 until a.length()).map { Caster.fromJson(a.getJSONObject(it)) }
    }

    fun casterSelectionne(): Caster? = casters().firstOrNull { it.id == selectedCaster }

    fun choisirCentipede() {
        val list = casters()
        val profil = list.firstOrNull(ClientNtrip::estProfilStandard) ?: ClientNtrip.centipede.let {
            if (list.any { c -> c.id == it.id }) it.copy(id = UUID.randomUUID().toString()) else it
        }.also { saveCaster(it, null) }
        selectedCaster = profil.id
    }

    fun saveCaster(c: Caster, password: String?) {
        val list = casters().filter { it.id != c.id } + c
        put("casters", JSONArray(list.map { it.toJson() }).toString())
        if (password != null) secrets.edit().putString(c.id, password).apply()
    }

    fun removeCaster(id: String) {
        put("casters", JSONArray(casters().filter { it.id != id }.map { it.toJson() }).toString())
        secrets.edit().remove(id).apply()
        if (selectedCaster == id) selectedCaster = ""
    }

    fun hasPassword(id: String) = !secrets.getString(id, "").isNullOrEmpty()

    /** Sortie « serveur NTRIP » : le récepteur sert de base. */
    var sourceOn: Boolean
        get() = p.getBoolean("source_on", false)
        set(v) = p.edit().putBoolean("source_on", v).apply()

    var source: Caster
        get() = Caster.fromJson(JSONObject(str("source", "{}"))).copy(id = SOURCE_ID)
        set(v) = put("source", v.copy(id = SOURCE_ID).toJson().toString())

    /** Redistribue les corrections reçues à un autre appareil du réseau. Arrêté par défaut. */
    var ntripRelayOn: Boolean
        get() = p.getBoolean("ntrip_relay", false)
        set(v) = p.edit().putBoolean("ntrip_relay", v).apply()

    /** Port d'écoute de cette redistribution (2101, port NTRIP habituel). */
    var ntripRelayPort: Int
        get() = p.getInt("ntrip_relay_port", 2101)
        set(v) = p.edit().putInt("ntrip_relay_port", v).apply()

    /**
     * Faux : le point n'écoute que sur cet appareil (`127.0.0.1`). Vrai : le réseau local
     * (`0.0.0.0`), comme le serveur NMEA.
     */
    var ntripRelayLan: Boolean
        get() = p.getBoolean("ntrip_relay_lan", false)
        set(v) = p.edit().putBoolean("ntrip_relay_lan", v).apply()

    /** Mot de passe facultatif du point local. Vide : aucune authentification. Jamais journalisé. */
    fun relayPassword(): String = secrets.getString("ntrip_relay", "") ?: ""

    fun setRelayPassword(v: String) {
        secrets.edit().putString("ntrip_relay", v).apply()
    }

    /** Flux brut du récepteur plutôt que ses seules trames RTCM 3. */
    var sourceRaw: Boolean
        get() = p.getBoolean("source_raw", false)
        set(v) = p.edit().putBoolean("source_raw", v).apply()

    fun setSourcePassword(pw: String) = secrets.edit().putString(SOURCE_ID, pw).apply()

    companion object {
        const val SOURCE_ID = "source"
    }

    private fun secretFile(dir: File, name: String, id: String, written: MutableList<File>): String {
        val f = File(dir, name)
        f.writeText((secrets.getString(id, "") ?: "") + "\n")
        f.setReadable(false, false)
        f.setReadable(true, true)
        written += f
        return f.name
    }

    /**
     * Configuration du cœur (`rover.toml` en JSON) et fichiers de mot de passe écrits dans [dir]
     * (stockage privé), que le service efface dès que le cœur les a lus.
     */
    fun coreConfig(dir: File, caster: Caster?): Pair<String, List<File>> {
        val o = JSONObject()
        val written = ArrayList<File>()
        caster?.let { c ->
            val n = ClientNtrip.configuration(c)
            if (c.user.isNotEmpty()) {
                n.put("user", c.user).put("password_file", secretFile(dir, "ntrip.secret", c.id, written))
            }
            o.put("ntrip", n)
        }
        val s = source
        if (sourceOn && s.host.isNotEmpty() && s.mountpoint.isNotEmpty()) {
            val n = JSONObject()
                .put("host", s.host).put("port", s.port).put("mountpoint", s.mountpoint)
                .put("version", s.version).put("tls", s.tls).put("raw", sourceRaw)
                .put("password_file", secretFile(dir, "source.secret", SOURCE_ID, written))
            if (s.version == 2) n.put("user", s.user)
            o.put("ntrip_server", n)
        }
        if (ntripRelayOn) {
            val host = if (ntripRelayLan) "0.0.0.0" else "127.0.0.1"
            val n = JSONObject()
                .put("listen", "$host:$ntripRelayPort")
                .put("mountpoint", "ROVER")
                .put("max_clients", 4)
            if (relayPassword().isNotEmpty()) {
                n.put("password_file", secretFile(dir, "relay.secret", "ntrip_relay", written))
            }
            o.put("ntrip_local", n)
        }
        val nmea = JSONArray()
        if (nmeaTcp) {
            val host = if (nmeaLan) "0.0.0.0" else "127.0.0.1"
            nmea.put(JSONObject().put("kind", "tcp_server").put("listen", "$host:$nmeaPort"))
        }
        if (tcpClientOn && tcpClientAddress.isNotEmpty()) {
            nmea.put(JSONObject().put("kind", "tcp_client").put("address", tcpClientAddress))
        }
        o.put("nmea", nmea)
        o.put("api", JSONObject().put("enabled", false))
        return o.toString() to written
    }
}
