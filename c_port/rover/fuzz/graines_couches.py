#!/usr/bin/env python3
"""Graines de la cible libFuzzer rl_couches (une requête JSON par ligne, sur un projet neuf),
écrites dans le dossier donné (build-fuzz/…, hors de Git).

    graines_couches.py DOSSIER
"""

import json
import os
import sys

EP = [{"lat": 48.8358 + k * 1e-7, "lon": 2.3364, "h": 300.0, "qualite": "fixed", "sigma_lat": 0.01,
       "sigma_lon": 0.01, "sigma_h": 0.02, "age": 1.0, "satellites": 20} for k in range(3)]
CHAMPS = [
    {"nom": "numero", "type": "texte", "obligatoire": True, "titre": "Numéro"},
    {"nom": "etat", "type": "liste", "valeurs": ["bon", "abîmé"]},
    {"nom": "profondeur", "type": "nombre"},
    {"nom": "nb", "type": "entier"},
    {"nom": "trouvee", "type": "case"},
    {"nom": "visite", "type": "date"},
    {"nom": "photo", "type": "photo"},
]
ATTRS = {"numero": "B12", "etat": "bon", "profondeur": "0,35", "nb": "7", "trouvee": "oui",
         "visite": "2026-11-05", "photo": {"nom": "IMG 1.jpg", "contenu_base64": "AQIDBA=="}}
CSV = "Nom;E;N;Z\r\nP1;652000,5;6862000,25;35,2\r\nP2;653000;6863000;36\r\n"


def req(**k):
    return json.dumps(k, ensure_ascii=False)


GRAINES = {
    "points": [
        req(op="couche_creer", couche={"nom": "bornes", "titre": "Bornes", "geometrie": "point", "champs": CHAMPS}),
        req(op="objet_ajouter", couche="bornes", sommets=[EP], attributs=ATTRS,
            base={"point_de_montage": "STN", "id": 42}),
        req(op="objets", couche="bornes"),
        req(op="exporter", couche="bornes", format="geojson"),
        req(op="exporter", couche="bornes", format="csv"),
        req(op="importer", couche="bornes", texte=CSV, colonne_e="E", colonne_n="N", colonne_alt="Z",
            colonne_nom="Nom", champ_nom="numero"),
        req(op="objet_supprimer", couche="bornes", fid=1),
        req(op="couches"),
    ],
    "lignes": [
        req(op="couche_creer", couche={"nom": "reseau", "geometrie": "ligne", "champs": CHAMPS[:2]}),
        req(op="objet_ajouter", couche="reseau", sommets=[EP, EP[1:]], attributs={"numero": "L1"},
            accepter_refus=True),
        req(op="exporter", couche="reseau", format="kml"),
        req(op="exporter", couche="reseau", format="dxf"),
    ],
    "surfaces": [
        req(op="couche_creer", couche={"nom": "parcelles", "geometrie": "surface"}),
        req(op="objet_ajouter", couche="parcelles", sommets=[EP, EP[:1], EP[1:]], hauteur_instrument=1.8),
        req(op="objets", couche="parcelles"),
    ],
    "erreurs": [
        req(op="couche_creer", couche={"nom": "Bornes", "geometrie": "cercle", "champs": [{"type": "x"}]}),
        req(op="couche_creer", couche=["b", None, {"point": None}]),
        req(op="objet_ajouter", couche="x", sommets=[]),
        req(op="importer", couche="x", texte=""),
    ],
}

d = sys.argv[1]
os.makedirs(d, exist_ok=True)
for nom, lignes in GRAINES.items():
    with open(os.path.join(d, nom), "w", encoding="utf-8") as f:
        f.write("\n".join(lignes))
