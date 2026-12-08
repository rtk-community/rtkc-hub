# Maquettes des pages publiques (style Vigie)

Ligne C1 de la revue `docs/design/revue-details.md`, cochée par le propriétaire le 08/12/2026 : les pages
que tout le monde peut voir sans compte sont dessinées dans le même style que le back-office et la Station.

**Ce sont des dessins.** Les vraies pages publiques du hub ne sont pas modifiées par ce dossier. Toutes les
valeurs sont fictives (réseau « Réseau Bocage », stations inventées, positions arrondies).

Pour les voir : ouvrir `index.html` dans un navigateur.

| Page | Fichier (français / anglais) | Ce qu'elle montre |
|---|---|---|
| État | `etat.html` / `etat.en.html` | Une phrase qui dit si le réseau marche, l'état de chaque service, le nombre de stations en ligne |
| Couverture | `couverture.html` / `couverture.en.html` | Plan et liste des stations dont le propriétaire a donné son accord, positions arrondies |
| Récepteurs compatibles | `recepteurs.html` / `recepteurs.en.html` | Liste des récepteurs essayés et historique de la liste |
| Bilan | `bilan.html` / `bilan.en.html` | Chiffres de l'année, coûts, soutiens ; « non renseigné » quand personne n'a rien écrit |
| Application Rover | `rover.html` / `rover.en.html` | Page d'entrée de l'application pour le tracteur ou le mobile |
| Aide | `aide.html` / `aide.en.html` | Sommaire et un chapitre d'aide |
| Vie privée | `vie-privee.html` / `vie-privee.en.html` | Ce que le hub garde, combien de temps, et comment demander l'effacement |

## Règles suivies

- **Aucun script.** Les pages s'affichent même si le navigateur bloque JavaScript. Le thème (clair ou sombre)
  suit le réglage de l'appareil ; la langue se change par un lien.
- **Aucune donnée personnelle** : pas de nom de personne, pas d'adresse, pas de position exacte.
- Animations : les mêmes que la Station et le back-office (cartes qui arrivent en douceur, trait de chargement,
  chiffres qui s'éclairent), en CSS seulement ; elles s'arrêtent si l'appareil demande de réduire les animations.
- Chaque page a un gabarit « Quand il n'y a rien à montrer », pour que la page vide soit prévue.
- Mêmes couleurs, mêmes cartes et mêmes mots d'état que le back-office (`docs/maquettes/hub/`). Rien de
  nouveau dans le style.
- Téléphone : largeur de référence 360 px, 320 px au minimum. Un tableau plus large que l'écran défile de
  côté, est atteignable au clavier et porte un nom.
- Les liens « Mentions légales », « Espace des opérateurs », « Télécharger en GeoJSON » et les chapitres de
  l'aide ne mènent nulle part : ces pages-là ne sont pas dessinées.

## Refaire les pages

```
cd docs/maquettes/publiques/generateur
python3 pub.py ..
```

Le résultat est toujours le même, octet pour octet. Le générateur reprend les couleurs et les briques des
générateurs de la Station et du hub (`docs/maquettes/station-accueil/vigie/generateur/`,
`docs/maquettes/hub/generateur/`).

## Mesures

```
EXIGE=1 node scripts/mesure-maquettes.cjs docs/maquettes/publiques sortie.json \
  '[{"n":"clair","s":{}},{"n":"sombre","cs":"dark","s":{}}]' '{"tel":[360],"bur":[1440,1024,360,320]}'
```

Le 08/12/2026 : 112 mesures (14 pages, 4 largeurs, clair et sombre), 0 texte sous le contraste sur 5 504,
0 page qui dépasse de l'écran.

## Captures

`captures/` : `bureau-etat.png`, `bureau-couverture.png`, `bureau-bilan-en-sombre.png`,
`telephone-couverture.png`, `telephone-etat-sombre.png`, `telephone-recepteurs.png`.
