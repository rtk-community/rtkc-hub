// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

import org.json.JSONObject

/** Les coordonnées du projet sont ordonnées longitude, latitude. */
internal object GeometrieTerrain {
    fun projeter(lat: Double, lon: Double): PointPlan {
        require(lat in 41.0..51.6 && lon in -5.6..10.0) { "Hors de la zone de travail en Lambert-93." }
        val p = Releve.op("projeter", "lat" to lat, "lon" to lon, "projection" to "L93")
        return PointPlan(p.getDouble("e"), p.getDouble("n"))
    }

    fun inverse(point: PointPlan): Pair<Double, Double> {
        val p = Releve.op("inverse", "projection" to "L93", "e" to point.e, "n" to point.n)
        val lat = p.getDouble("lat")
        val lon = p.getDouble("lon")
        require(lat in 41.0..51.6 && lon in -5.6..10.0) { "Vérifiez les coordonnées en Lambert-93." }
        return lat to lon
    }

    fun points(objet: JSONObject): List<PointPlan> {
        val c = objet.getJSONArray("coordonnees")
        return List(c.length()) {
            val xy = c.getJSONArray(it)
            projeter(xy.getDouble(1), xy.getDouble(0))
        }
    }

    fun carte(points: List<PointPlan>) = points.map { point ->
        val (lat, lon) = inverse(point)
        doubleArrayOf(lat, lon)
    }
}
