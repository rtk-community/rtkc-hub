// SPDX-License-Identifier: AGPL-3.0-or-later
package fr.rtkc.rover

internal enum class ModeleCouche(val titre: String, val geometrie: String) {
    HAIE("Haie", "ligne"),
    RU("Ru", "ligne"),
    RUISSEAU("Ruisseau", "ligne"),
    FOSSE("Fossé", "ligne"),
    LIMITE_CADASTRALE("Limite cadastrale indicative", "ligne"),
    POINT_EAU("Point d’eau", "point"),
    BORNE("Borne", "point"),
    PARCELLE("Parcelle", "surface"),
    SURFACE_CADASTRALE("Surface cadastrale indicative", "surface"),
    MARE("Mare", "surface"),
    BASSIN("Bassin", "surface");

    val champs get() = listOf("Nom", "Note")
}
