<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# Captures d'écran : emplacements à remplir

Les captures de travail du dépôt de développement ne sont pas publiées. Ce dossier attend des
**captures neuves**, faites pour la publication.

Règles pour chaque capture :

- hub et Station lancés sur `127.0.0.1` avec des **données simulées** (`gnss-sim`) : bases
  « ESSAI01 »…, rovers et comptes fictifs ;
- aucune adresse réelle, aucun nom de personne, aucune position réelle, aucun jeton visible ;
- même nom de fichier que l'emplacement ci-dessous, au format PNG ;
- relue par le propriétaire avant d'être ajoutée.

## Images du README : `hub-*.png`

Écrans réels du hub en mode démonstration. Elles se refont toutes d'une commande, depuis
`c/rtkc-hub` (Node avec Playwright, Pillow et PostgreSQL installés) :

    make captures-readme

La liste des pages et leur cadrage sont dans `scripts/captures-readme.cjs`. Regarder chaque image
avant de l'ajouter.

## Points virtuels du caster (NEAR) : `near/`

| Emplacement | Ce qu'il montre |
|---|---|
| `near/1-near-clair.png` | onglet « Points virtuels (NEAR) », thème clair |
| `near/2-near-clair-page.png` | la page entière, thème clair |
| `near/3-near-sombre.png` | thème sombre |
| `near/4-near-telephone-clair.png` | téléphone, thème clair |
| `near/4-near-telephone-sombre.png` | téléphone, thème sombre |
| `near/5-near-anglais.png` | interface en anglais |
| `near/6-caster-sans-fonction.png` | caster sans la fonction |
| `near/7-hub-rust.png` | message du hub Rust (fonction réservée au hub C) |
| `near/8-releve-en-erreur.png` | relevé en erreur |
| `near/9-hub-c-bout-en-bout.png` | hub C, de bout en bout |

## Carte de couverture du VBS : `vbs-carte/`

| Emplacement | Ce qu'il montre |
|---|---|
| `vbs-carte/1-france-clair.png` | France, thème clair |
| `vbs-carte/2-bretagne-clair.png` | une région |
| `vbs-carte/3-infobulle-tuile.png` | infobulle d'une tuile |
| `vbs-carte/4-departement-clair.png` | un département |
| `vbs-carte/5-monde-clair.png` | le monde |
| `vbs-carte/6-france-sombre.png` | France, thème sombre |
| `vbs-carte/7-precision-sombre.png` | couleurs « précision attendue », thème sombre |
| `vbs-carte/8-telephone.png` | téléphone |
| `vbs-carte/9-anglais.png` | interface en anglais |
| `vbs-carte/10-sans-echarts.png` | page sans la bibliothèque de cartes |
