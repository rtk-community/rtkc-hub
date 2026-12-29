# VBS+ dans Vigie (à l’étude, non disponible)

VBS+ est éteint et ne peut pas être allumé : aucun programme n’est livré, et aucun essai n’a montré de gain face à NEAR ou à un VRS. Vigie ne le montre plus ; l’adresse `vbs-plus.html` le dit à tous les comptes et mène au VBS ceux qui y ont droit. Ce document décrit le tableau de bord gardé en réserve pour plus tard. Une seule ligne le remet : `VBS_PLUS` dans `c/rtkc-hub/vigie/menus-ajoutes.js`. Le Hub continue de refuser l’activation tant que `state.json` n’est pas publié et frais.

Le tableau de bord distingue ce que le Hub observe de ce qu’un exploitant demande. La page affiche les observations disponibles dans des fichiers locaux. Les réglages sont des demandes enregistrées et journalisées par le Hub. Ce module ne fournit aucun lanceur de VBS+, aucun producteur de télémétrie et aucune modification de Compose. Le raccordement au service et les droits des volumes relèvent d’une intégration distincte.

## Lire la page

- **État.** La date indique quand l’observation a été produite. Le Hub signale la reprise, l’arrêt, l’absence ou la péremption selon les publications reçues. Une simple demande d’activation ne suffit pas à afficher « En service ». Une demande d’arrêt n’efface pas la dernière observation.
- **Carte.** Le fond de Vigie montre les cellules, leur classe et les bases attestées par les publications disponibles. Les cercles indiquent le rayon des tuiles. Sans triangle, le relais physique s’arrête à 28 km de la **base**, marge comprise. Un cercle de 28 km centré sur une tuile donnerait une couverture erronée. La base configurée la plus proche peut différer de l’ancre effectivement utilisée.
- **Journal.** Filtrer par tuile ou par période UTC. Saisir les dates sous la forme `JJ/MM/AAAA HH:MM:SS` en français ou `YYYY-MM-DD HH:MM:SS` en anglais. Les deux bornes sont incluses. Une transition ancienne peut rester pertinente même si les compteurs récents manquent.
- **Témoins.** Le tableau peut préciser la distance aux tuiles et le veto attribué à chaque témoin. Un verdict collectif ne permet pas de désigner individuellement le témoin responsable.
- **Réglages.** Seuls les comptes `operator` et `admin` peuvent lire et modifier la demande. VBS+ est éteint par défaut et non validé. Une activation exige une confirmation explicite. Le budget affiché est une estimation des ressources visibles depuis le conteneur du Hub. Vérifier séparément la capacité de la machine exécutant VBS+ si elle est différente.

## Séparation des droits

- Si un service publie des observations, réserver à ce service l’écriture du répertoire. Le monter en lecture seule pour le Hub avec le groupe de lecture correspondant. Pointer `MH_VBS_PLUS_STATE` vers le fichier principal, par défaut `VBS_PLUS_DIRECT_STATE`, puis `/var/lib/vbs-direct/state.json`. Le Hub n’a pas besoin d’accéder aux identifiants de connexion du service, à la configuration privée de la région ni aux flux bruts.
- Le Hub écrit ses demandes dans un **autre répertoire**, privé, réservé en écriture au processus du Hub. `MH_VBS_PLUS_CONFIG` désigne un fichier absolu, par exemple `/var/lib/hub/moteurs/desired.json`. Une intégration chargée d’appliquer les demandes doit le monter en lecture seule. Assurer l’héritage du groupe dans les deux répertoires, sans donner de droit aux autres utilisateurs. En l’absence du paramètre, la lecture montre les valeurs initiales et la sauvegarde renvoie 503.
- Utiliser le mode 0640 pour les publications et les demandes partagées, le mode 0600 pour les archives d’audit. Seuls les anciens formats de l’état direct et du verdict témoin tolèrent aussi le mode 0644 en entrée. Prévoir un masque 0027 côté publication.
- Le Hub conserve seulement les identifiants configurés nécessaires au réglage, les compteurs agrégés, les centres fixes des tuiles et les distances des témoins à ces tuiles. L’interface n’expose aucune trajectoire, trame GGA, adresse de client ou position mesurée de témoin. Les comptes d’exploitation sont référencés dans le journal par leur identifiant interne.

Le lecteur ouvre les observations sans suivre de lien, refuse les fichiers spéciaux et les liens physiques multiples, exige les clés des schémas reconnus et borne les tailles. Toute anomalie visible produit « non disponible » sur la source concernée. L’absence est distincte d’un service arrêté et d’une publication périmée. Une ancienne observation garde sa date. Le Hub ne réutilise pas ses compteurs comme s’ils étaient actuels.

## Formats de lecture

Pour un état principal `state.json`, le lecteur recherche les fichiers suivants dans le même répertoire. Chaque information manquante reste indisponible. Les dates sont exprimées en secondes UTC. Une publication postérieure à la lecture est écartée. La date de modification d’un fichier n’est pas une preuve d’émission.

| Fichier | Format | Limite | Interprétation |
|---|---|---|---|
| `state.json` | `rtkc.vbsplus.direct/1` ou `/2` | 4 Kio | Compteurs régionaux, observations utilisables, clients connectés, calculateurs en v2. Fraîcheur de 3 s |
| `state.json.workers.json` | `rtkc.vbsplus.workers/1` | 4 Kio | Retards cumulés, arrêts de calculateurs, délais, relances et recalages, 3 s |
| `state.json.cells.geojson` | Collection GeoJSON historique à structure contrôlée | 1 Mio | Centres de tuiles, dernière classe, mode et raison, échantillons, distances et base géométriquement la plus proche, 15 s |
| `state.json.events.jsonl` | Journal historique des transitions | 512 Kio en fin de fichier | 2 048 lignes examinées au plus, 128 Kio par ligne, 256 transitions renvoyées. `truncated` signale la limite de lecture. Un événement ancien peut être valide |
| `witness.json` | `rtkc.witness/1` | 128 Kio | Tuiles autorisées et en quarantaine, 3 s |
| `state.json.vigie.json` | `rtkc.vbsplus.vigie/1` | 1 Mio | Publication supplémentaire optionnelle, 3 s |

### Format complémentaire facultatif

Exemple fictif d’une publication qu’une intégration séparée peut fournir au lecteur. Les champs non publiés sont omis. Les deux seules clés obligatoires sont `schema` et `epoch`.

```json
{
  "schema": "rtkc.vbsplus.vigie/1",
  "epoch": 1800000000,
  "revision": "3",
  "service": "serving",
  "cluster": true,
  "reserve": "mirror",
  "hybrid": false,
  "served_rovers": 4,
  "correction_age_s": 1.8,
  "radius_m": 300,
  "margin_m": 300,
  "late_workers": 0,
  "anchors": [{"tile":0,"base":"BASE1","bases":["BASE1"]}],
  "witnesses": [{"id":"T1","status":"ok","tiles":[{"tile":0,"distance_m":105}]}],
  "incidents": [{"epoch":1799999992,"kind":"anchor","tile":0,"base":"BASE1","reason":null}]
}
```

- `service` vaut `serving`, `recovering` ou `stopped`. Une passerelle sans tuile servie et sans incident observable peut ne pas renseigner ce champ. `revision` doit reprendre sous forme de chaîne la révision effectivement appliquée au démarrage.
- `served_rovers` compte les abonnements auxquels la passerelle a écrit pendant l’époque observée. La réception au rover et le FIX ne sont pas observés. L’âge est mesuré lors de la publication, sans ajout de délai Internet. Le nombre de connexions et le nombre de flux servis sont deux notions distinctes.
- `anchors` doit identifier l’ancre et les contributeurs seulement quand la publication peut les attester. En cas d’ambiguïté, omettre l’information. Ne pas déduire la liste des contributeurs de la seule proximité géométrique.
- Un témoin est `ok` si toutes ses tuiles ont reçu une autorisation, `veto` si le veto est attribuable, sinon `unknown`. Un verdict commun à plusieurs témoins ne permet pas de désigner arbitrairement un responsable.
- `incidents` peut contenir jusqu’à 256 transitions de type `clock`, `restart`, `anchor` ou `quarantine`. Les transitions de service par tuile viennent aussi du journal JSONL. Les filtres de période et de tuile sont appliqués par le Hub. Un incident global ne s’attribue pas à une tuile particulière.

## Demandes locales et audit

L’API est présentée dans [le contrat des moteurs](moteurs.md). La mention « au prochain démarrage » indique quand un service raccordé doit appliquer la demande. En l’absence de ce raccordement, enregistrer ou relire une révision ne provoque aucun changement sur VBS+. Le Hub n’ouvre aucune connexion au moteur et ne modifie aucun routage.

La sauvegarde regroupe la demande et sa trace dans `rtkc.vbsplus.desired/1` avec les champs `actor_id`, `epoch`, `before`, `after`, `confirmed`, `budget_override` et `control`. Seule la révision d’activation porte la décision de dérogation. Le serveur lit l’état précédent sous verrou exclusif non bloquant, vérifie le numéro de révision et les consentements, archive l’ancien état sous `.audit.NUMERO`, synchronise le nouveau fichier et le remplace par renommage. Une écriture identique conserve la révision.

La recommandation est séparée dans `desired.json.recommendations`, schéma `rtkc.engines.recommendations/1`, avec sa propre révision et le même mécanisme d’archivage. Modifier le conseil ne demande aucun redémarrage. L’exploitant définit la conservation et la sauvegarde des archives d’audit privées.

Le volume des demandes doit permettre le verrouillage de répertoire, les liens physiques, le renommage atomique et la synchronisation du répertoire. L’archive est synchronisée sous un nom privé puis publiée par lien sans remplacement. Après interruption, une archive identique autorise la reprise. Un contenu différent bloque le changement afin de préserver la preuve. Les temporaires résiduels ne sont jamais réutilisés. En présence de nombreux résidus, vérifier le stockage et nettoyer ces seuls fichiers hors activité, après sauvegarde. Une erreur de synchronisation peut arriver après publication. Relire la révision avant de renouveler la demande.

## Vérifications locales

Dans `c/rtkc-hub`, exécuter `make essai-vbs-plus` pour la vérification de bout en bout avec le Hub instrumenté. La cible est également appelée par `make check`. Le scénario emploie la boucle locale, des publications fictives et une base PostgreSQL jetable préparée par `tools/base_jetable.sh`. Il vérifie notamment les états observés, le changement de demande, sa relecture et les refus d’accès. Les captures 2× sont conservées dans un nouveau dossier temporaire sous le répertoire de construction `$(B)` à chaque passage.

Prévoir au moins 1 300 Mio disponibles et deux cœurs, les dépendances de construction du Hub, PostgreSQL, Python 3.11 ou plus récent et Node.js 20 ou plus récent. Installer au préalable le module JavaScript Playwright et son navigateur Chromium. Si nécessaire, indiquer le chemin des modules JavaScript dans `NODE_PATH` et celui de l’exécutable du navigateur dans `CHROMIUM`.

Les essais Node vérifient les deux langues. Les cibles `make moteurs-check`, `make moteurs-valgrind` et `make moteurs-fuzz FUZZ_SECONDS=45` couvrent le contrat, les réglages, les conflits et les lecteurs de fichiers. Ces essais utilisent des entrées synthétiques et ne nécessitent aucun service VBS+ externe.
