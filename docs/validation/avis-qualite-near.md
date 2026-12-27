# Expliquer la stabilité d’une base sans changer le choix NEAR

Le prototype lit des fenêtres JSON locales. Il n’ouvre ni base de données ni connexion NTRIP. Sa suggestion est destinée à la relecture. Elle ne modifie pas les droits, la sélection, la configuration ou le statut public.

## Données

Préparer un objet contenant `actuelle` (nom de la base utilisée), `admissibles` (noms par ordre de préférence géographique) et `minutes` (douze éléments ordonnés). Chaque minute contient `debut_s`, seconde Unix multiple de 60, et `qc`, liste des fenêtres de 60 secondes du Hub C. Les champs utilisés correspondent à la sérialisation de `c/rtkc-hub/src/qc.c`.

| Champ | Interprétation |
|---|---|
| `mountpoint` | Nom local ou pseudonyme cohérent sur les douze fenêtres |
| `epochs`, `crc_errors` | Nombre d’époques et d’erreurs CRC |
| `bands` | Bandes par constellation, par exemple `{"G":["L1","L2"],"E":["E1"]}` |
| `latency_ms_avg` | Âge moyen connu, en millisecondes |
| `pos_dev_m` | Distance entre la position annoncée et la référence, en mètres |

Ne comparer que des bases proches, **déjà admissibles** pour le même profil, le même rayon et le même repère. La liste est un prérequis, jamais une décision d’autorisation de cet outil. Exclure les fenêtres à cheval sur un changement de référence ou de configuration. L’exemple synthétique reproductible est dans `test_avis_near.py`.

```sh
python3 -B scripts/qualite/test_avis_near.py
python3 -I -B scripts/qualite/avis_near.py < fenetres.json
```

## Règles à évaluer

Les neuf premières minutes donnent la référence de cadence de chaque base. Sur chacune des trois dernières minutes, relever un écart de position annoncé supérieur à 5 cm, une cadence inférieure à la moitié de sa médiane ou un retard supérieur de plus de 2 s à la médiane d’au moins deux voisines. Relever aussi une bande toujours présente sur la référence puis absente des trois dernières fenêtres. Les compteurs de présence par bande indiquent leur dénominateur.

Ces valeurs sont des hypothèses de revue. Un écart de position annoncé appelle un contrôle indépendant des solutions calculées dans `rapport_qualite.c`. Il ne prouve aucun mouvement physique. Les bandes rapportées ne permettent pas de déduire une perte de verrouillage individuelle ni une solution RTK fixe.

Une alternative doit être documentée, stable, sans CRC erroné sur la période récente et fournir les bandes récentes ou durablement perdues. La première candidate compatible dans l’ordre fourni est indiquée. En l’absence de preuve suffisante, conserver le choix courant et exposer les motifs, y compris si toutes les bases sont affectées.

Avant toute utilisation automatique, comparer les suggestions et les choix effectifs sur un corpus anonymisé. Mesurer les fausses alertes, les changements supplémentaires et les interruptions évitées, séparément par cadence. Aucun seuil de production ne découle des essais synthétiques.


## Signal dans Vigie

La fiche de la base sélectionnée lit les douze fenêtres brutes les plus récentes de cette base avec `GET /api/v1/bases/{mp}/qc?signal=true`. La requête reprend les contrôles de visibilité de la série QC. La fiche signale les bandes présentes pendant neuf minutes puis absentes pendant trois, une cadence passée sous la moitié de la médiane, un écart de référence supérieur à 5 cm ou des erreurs CRC répétées sur trois fenêtres. Une série trouée, trop ancienne ou insuffisante ne prouve aucune continuité.

Les comparaisons entre voisines restent réservées à l’outil hors ligne, où l’opérateur fournit le groupe admissible. La page ne déduit pas le profil ni les droits d’un rover depuis la liste des bases. Aucune de ces indications ne modifie NEAR.
