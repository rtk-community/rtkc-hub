package fr.rtkc.rover

import android.content.Context
import android.location.Criteria
import android.location.Location
import android.location.LocationManager
import android.location.provider.ProviderProperties
import android.os.Build
import android.os.SystemClock
import org.json.JSONObject
import kotlin.math.hypot

/**
 * Position fictive d'Android : toutes les applications (SW Maps, QField, cartes…) reçoivent la
 * position corrigée, ramenée au sol par la hauteur d'instrument. Il faut avoir choisi RTK Community
 * Rover comme « application de position fictive » dans les options pour les développeurs.
 */
class MockLocation(ctx: Context) {
    private val lm = ctx.getSystemService(Context.LOCATION_SERVICE) as LocationManager
    private val providers = ArrayList<String>()

    /** Rend null si la position fictive est en place, sinon la raison. */
    @Suppress("DEPRECATION")
    fun start(): String? {
        val wanted = ArrayList<String>()
        wanted += LocationManager.GPS_PROVIDER
        if (Build.VERSION.SDK_INT >= 31) wanted += LocationManager.FUSED_PROVIDER
        for (p in wanted) {
            try {
                try { lm.removeTestProvider(p) } catch (_: Exception) { }
                if (Build.VERSION.SDK_INT >= 31) {
                    lm.addTestProvider(
                        p,
                        ProviderProperties.Builder()
                            .setHasAltitudeSupport(true)
                            .setHasSpeedSupport(true)
                            .setHasBearingSupport(true)
                            .setAccuracy(ProviderProperties.ACCURACY_FINE)
                            .setPowerUsage(ProviderProperties.POWER_USAGE_LOW)
                            .build(),
                    )
                } else {
                    lm.addTestProvider(p, false, true, false, false, true, true, true, Criteria.POWER_LOW, Criteria.ACCURACY_FINE)
                }
                lm.setTestProviderEnabled(p, true)
                providers += p
            } catch (e: SecurityException) {
                stop()
                return "choisir Rover de RTK Community comme application de position fictive (options pour les développeurs)"
            } catch (e: IllegalArgumentException) {
                // Fournisseur inconnu de cet appareil : on continue avec les autres.
            }
        }
        return if (providers.isEmpty()) "aucun fournisseur de position disponible" else null
    }

    /**
     * Publie la position de `/api/v1/position` (JSON du cœur) ; rend false s'il n'y a pas de
     * position valide et récente.
     */
    fun publish(position: JSONObject, instrumentHeight: Double): Boolean {
        if (providers.isEmpty() || position.optBoolean("stale", true)) return false
        val fix = position.optJSONObject("fix") ?: return false
        if (!fix.optBoolean("valid") || fix.isNull("lat") || fix.isNull("lon")) return false
        val lat = fix.getDouble("lat")
        val lon = fix.getDouble("lon")
        val hEll = when {
            !fix.isNull("height_ellipsoidal_m") -> fix.getDouble("height_ellipsoidal_m")
            !fix.isNull("height_msl_m") -> fix.getDouble("height_msl_m") + fix.optDouble("geoid_separation_m", 0.0)
            else -> Double.NaN
        }
        val sh = if (!fix.isNull("sigma_lat_m") && !fix.isNull("sigma_lon_m")) {
            hypot(fix.getDouble("sigma_lat_m"), fix.getDouble("sigma_lon_m"))
        } else {
            when (fix.optString("quality")) {
                "fixed" -> 0.02
                "float" -> 0.3
                else -> 3.0 * fix.optDouble("hdop", 1.5)
            }
        }
        val sv = if (!fix.isNull("sigma_height_m")) fix.getDouble("sigma_height_m") else 2.0 * sh
        for (p in providers) {
            val loc = Location(p)
            loc.latitude = lat
            loc.longitude = lon
            if (!hEll.isNaN()) loc.altitude = hEll - instrumentHeight
            loc.accuracy = sh.toFloat().coerceAtLeast(0.001f)
            if (Build.VERSION.SDK_INT >= 26) loc.verticalAccuracyMeters = sv.toFloat().coerceAtLeast(0.001f)
            if (!fix.isNull("speed_mps")) loc.speed = fix.getDouble("speed_mps").toFloat()
            if (!fix.isNull("course_deg")) loc.bearing = fix.getDouble("course_deg").toFloat()
            if (Build.VERSION.SDK_INT >= 34 && !fix.isNull("height_msl_m")) {
                loc.mslAltitudeMeters = fix.getDouble("height_msl_m") - instrumentHeight
            }
            loc.time = System.currentTimeMillis()
            loc.elapsedRealtimeNanos = SystemClock.elapsedRealtimeNanos()
            try {
                lm.setTestProviderLocation(p, loc)
            } catch (_: Exception) {
                return false
            }
        }
        return true
    }

    fun stop() {
        for (p in providers) {
            try {
                lm.setTestProviderEnabled(p, false)
                lm.removeTestProvider(p)
            } catch (_: Exception) { }
        }
        providers.clear()
    }
}
