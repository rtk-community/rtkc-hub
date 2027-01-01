// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

/** Parcelle en Lambert-93. Le contour normalisé contient chaque sommet une seule fois. */
data class ParcelleTerrain(
    val id: String,
    val nom: String,
    val nature: String,
    val points: List<PointPlan>,
    val origine: String = "",
    val ilot: String = "",
    val culture: String = "",
) {
    val aireM2: Double get() = DecoupeParcelle.aire(points)
    val aireHa: Double get() = aireM2 / 10_000.0
    val perimetreM: Double get() = DecoupeParcelle.perimetre(points)

    fun normalisee(): ParcelleTerrain {
        require(id.isNotBlank()) { "Identifiant de parcelle manquant." }
        return copy(points = DecoupeParcelle.normaliser(points))
    }
}
