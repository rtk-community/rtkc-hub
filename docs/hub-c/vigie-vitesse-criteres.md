# Vigie : vitesse du changement de page — protocole

Plainte de l'exploitant : le passage d'une page de Vigie à une autre est lent, surtout sur un
Raspberry Pi 4.

Ce document est **le protocole, écrit et commité seul avant la première mesure** (§ 4 ter
d'AGENTS.md, en version simple : on mesure la vitesse de l'interface, pas des données GNSS). Les
seuils ci-dessous sont gelés par ce commit. Les résultats viennent plus bas, dans des commits
suivants, sans toucher au protocole. Une page qui manque un seuil est dite telle quelle, avec la
raison ; un seuil ne change pas après coup.

## 1. Ce qu'on mesure

Hub C **optimisé** (`build/mh-backoffice`), seul (sans relève ni caster : les routes qui lisent le
caster répondent leur erreur habituelle), base PostgreSQL jetable (`tools/base_jetable.sh`, la
version la plus récente installée), **127.0.0.1 seulement**, mode démonstration éteint, compte
administrateur. Chromium headless (Playwright), 1440 × 900, langue française, **sans interception
des requêtes** (Playwright couperait le cache HTTP du navigateur) ; toute adresse autre que
127.0.0.1 est rendue introuvable par le navigateur lui-même.

**Processeur ralenti 4 ×** (émulation `Emulation.setCPUThrottlingRate` de Chromium, posée sur
l'onglet avant la première page et vérifiée à chaque page par une boucle de calibrage lancée après
la mesure) pour approcher un Raspberry Pi 4. Le serveur, lui, n'est pas ralenti (limite dite au § 5).

### 1.1 Pages

Les 21 pages des onglets de Vigie, visitées dans cet ordre, **chacune atteinte par un clic** sur son
lien dans l'en-tête de la page précédente (onglet ou sous-onglet ; un sous-onglet sans lien
cliquable est ouvert par `location.assign`, et c'est noté) :

| # | Page | Fichier | Atteinte depuis |
| ---: | --- | --- | --- |
| 1 | Accueil | `accueil.html` | Système › DNS dynamique (onglet « Accueil ») |
| 2 | Bases | `bases.html` | Accueil (onglet) |
| 3 | Rovers | `rovers.html` | Bases (onglet) |
| 4 | Alertes | `alertes.html` | Rovers (onglet) |
| 5 | Statistiques | `statistiques.html` | Alertes (onglet) |
| 6 | Réseau › Caster | `caster.html` | Statistiques (onglet « Réseau ») |
| 7 | Réseau › Flux de corrections | `flux.html` | sous-onglet |
| 8 | Réseau › Sessions | `sessions.html` | sous-onglet |
| 9 | Réseau › Transformations | `transformations.html` | sous-onglet |
| 10 | Réseau › VBS | `vbs.html` | sous-onglet |
| 11 | Réseau › Calculs GNSS | `ssr.html` | sous-onglet |
| 12 | Système › Serveur | `serveur.html` | Calculs GNSS (onglet « Système ») |
| 13 | Système › Secours | `secours.html` | sous-onglet |
| 14 | Système › Mises à jour | `mises-a-jour.html` | sous-onglet |
| 15 | Système › Casters publics | `casters-publics.html` | sous-onglet |
| 16 | Système › Ressources | `ressources.html` | sous-onglet |
| 17 | Système › Déplacement SSD | `disques.html` | sous-onglet |
| 18 | Système › Textes légaux | `textes-legaux.html` | sous-onglet |
| 19 | Système › Comptes et droits | `comptes.html` | sous-onglet |
| 20 | Système › Données | `systeme-donnees.html` | sous-onglet |
| 21 | Système › DNS dynamique | `dns-repartition.html` | sous-onglet |

Un **tour** = les 21 clics, dans cet ordre (le tour commence sur DNS dynamique, ouverte et complète).
D'abord **un tour de chauffe**, non compté (cache du navigateur rempli comme chez un exploitant qui
navigue déjà), puis **5 tours mesurés**, à la suite, dans le même onglet et la même session. Les
fichiers de Vigie gardent leur règle de cache réelle (revalidation au bout de 5 minutes) : les
revalidations qui tombent pendant les tours font partie de la mesure.

### 1.2 Grandeurs, pour chaque clic

1. **Temps jusqu'à la page complète** (grandeur principale) : du clic (heure de l'horloge murale
   juste avant le clic, dans la page de départ) jusqu'au dernier de ces instants : le dernier rendu
   de la coquille (`vigie:rendu`) et la fin de la dernière réponse HTTP, pris dans la fenêtre qui se
   ferme après **1 s de calme** (aucune requête en cours, aucun rendu ; WebSocket exclu), au plus
   30 s après le clic. La page doit alors avoir un contenu (`main` non vide).
2. **Premier rendu avec données** : du clic au premier `vigie:rendu` dont le `main` n'est pas vide
   (donné pour information, sans seuil).
3. **Requêtes au serveur** : nombre de requêtes HTTP parties vers le hub pendant la fenêtre (page,
   scripts, styles, polices, API, fichiers ; réponses 304 comprises ; fichiers pris dans le cache du
   navigateur sans requête non comptés, mais comptés à part).
4. **Octets transférés** : somme des octets reçus du réseau (en-têtes compris, après compression)
   pendant la fenêtre.
5. **Requêtes en série** : longueur de la plus longue chaîne de requêtes dont chacune part après la
   fin de la réponse de la précédente (la page HTML comprise). C'est une borne haute de la profondeur
   d'attente : deux requêtes indépendantes mais lancées l'une après l'autre comptent aussi.
6. **Temps serveur de chaque route** : pour chaque requête, attente entre l'envoi de la requête et
   le début des en-têtes de la réponse (minutage réseau de Chromium, sur 127.0.0.1 : c'est le temps
   du hub). Regroupé par route (chemin et paramètres), sur toutes les requêtes des 5 tours.

Pour chaque page : **médiane et pire cas** sur les 5 tours. Pour chaque route : médiane et pire cas
sur toutes ses requêtes.

## 2. Jeu de données

Base jetable migrée par le hub, puis remplie par un script SQL commité (`tools/base_vigie_vitesse.sql`,
lancé par `tools/banc_vigie_vitesse.py`) ; tout est fictif, graine fixe (même base à chaque fois),
adresses IP de documentation (198.51.100.0/24), rien de réel :

- **50 bases actives** (origine locale, en France, avec position, ligne de sourcetable, récepteur,
  santé, vues il y a moins d'une minute), dont 3 muettes selon la surveillance ;
- **1 500 bases archivées** (même forme, vues pour la dernière fois il y a 30 à 400 jours) ;
- **200 rovers connectés** (sessions ouvertes, 4 par base), avec leur résumé de session et une
  heure de positions GGA (une toutes les 10 s) ;
- **30 jours d'historique** : 30 000 sessions de rovers terminées (25 positions GGA chacune), trafic
  à la minute de chaque base active (30 jours, durée de conservation par défaut), disponibilité par
  quart d'heure, messages RTCM par heure et par type, identifiants de rovers par jour ;
- **500 alertes fermées** sur 30 jours et **8 alertes ouvertes**.

## 3. Avant, après

- **Avant** : `main` au commit de départ de la branche (`acef5ee`), construit et mesuré tel quel.
- **Après** : la branche avec les corrections, **une seule passe**, mêmes conditions (même machine,
  même script, même jeu de données, même nombre de tours).

Résultats bruts (JSON) commités dans `docs/hub-c/vigie-vitesse/` ; tableau avant/après par page
(médiane et pire cas) au § 6 de ce document, ajouté après la mesure.

## 4. Seuils, gelés avant la mesure

Pour chaque page (médianes et pires cas sur les 5 tours) :

| # | Critère | Seuil (après) |
| ---: | --- | --- |
| S1 | Page complète, médiane, pages dont la médiane avant dépasse 1 000 ms | ≤ 70 % de l'avant |
| S2 | Page complète, médiane, autres pages | ≤ avant × 1,10 + 50 ms (pas de recul) |
| S3 | Page complète, somme des médianes des 21 pages | ≤ 75 % de la somme avant |
| S4 | Page complète, médiane, chaque page | ≤ 2 000 ms |
| S5 | Page complète, pire cas, chaque page | ≤ pire cas avant × 1,10 + 50 ms |
| S6 | Requêtes au serveur, médiane | ≤ avant |
| S7 | Octets transférés, médiane | ≤ avant × 1,05 |
| S8 | Requêtes en série, médiane | ≤ avant, et ≤ 4 |

Pour chaque route appelée par ces pages :

| # | Critère | Seuil (après) |
| ---: | --- | --- |
| S9 | Route dont la médiane avant dépasse 100 ms | médiane ≤ 100 ms, ou ≤ la moitié de l'avant |
| S10 | Autres routes | médiane ≤ avant × 1,10 + 5 ms, ou ≤ 20 ms |

Et sans perte de fonction : ce qu'affichent les pages ne change pas ; les essais Vigie existants
(`make essai-vigie-ui`, essais de la coquille) restent verts sans être modifiés (ajouts seulement) ;
les réponses de l'API sans paramètre nouveau restent celles du hub Rust (parité).

## 5. Ce qui n'est pas mesuré

- un vrai Raspberry Pi 4 : le navigateur est ralenti 4 ×, pas le serveur, qui tourne sur la machine
  de mesure (plus rapide qu'un Pi) ; un temps serveur gagné ici l'est au moins autant sur un Pi,
  mais sa valeur n'est pas celle d'un Pi ;
- un vrai réseau (tout est sur 127.0.0.1, sans latence) : une requête en série de moins compte plus
  sur un vrai réseau que dans ces chiffres ;
- la première ouverture à froid (cache vide), la page de connexion, la fiche d'une base et les pages
  hors des onglets ;
- un navigateur autre que Chromium, un téléphone ;
- le ressenti à l'œil.

## 6. Résultats

(Ajoutés après la mesure, dans un autre commit.)
