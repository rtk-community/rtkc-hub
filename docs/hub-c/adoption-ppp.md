# Adoption PPP d'une position de base (hub C)

La moyenne des solutions PPP fixées d'une base peut devenir sa **position de référence** : celle
que le relais du hub diffuse en message 1005 et qui sert au contrôle. Critères de réussite, gelés
avant le correctif : [`adoption-ppp-criteres.md`](adoption-ppp-criteres.md). Résultats bruts de
l'essai : [`adoption-ppp-resultats.json`](adoption-ppp-resultats.json).

## En bref

- L'adoption est **enregistrée d'un seul coup** : nouvelle référence, ligne d'historique et fiche
  d'adoption sont écrites dans une seule transaction. Si l'une échoue, rien n'est changé, l'erreur
  est rendue (500) et écrite au journal du hub.
- La réponse ne dit **jamais** « diffusée » : une adoption acceptée est « enregistrée, diffusion en
  attente » (ou « aucun relais à vérifier »). Les tâches de fond du hub (`mh-poller`) relisent
  ensuite le flux de chaque relais de la base comme un client NTRIP ; quand la 1005 lue est la
  nouvelle position, ramenée à l'antenne si la référence est au repère au sol (1 mm au plus par axe), la fiche passe à « diffusée et vérifiée ». Tant que ce
  n'est pas le cas, chaque contrôle est daté avec sa cause, et une alerte `adoption:<base>` est levée
  après 5 minutes.
- Le relais (`mh-transform`, règle `position_from_reference`) relit la référence toutes les 5 s et
  diffuse la nouvelle position **sans couper** sa publication ni sa connexion à la source.
- Une même demande envoyée plusieurs fois avec le même en-tête `Idempotency-Key` donne la même
  adoption, une seule fois ; sans clé, une moyenne déjà en vigueur ne change rien.
- `expected_generation` (génération de référence lue avant) protège contre deux adoptions
  simultanées : la seconde reçoit 409. Une autre écriture de la référence en cours depuis plus de
  2 s donne aussi 409.
- Une moyenne calculée avec **d'autres réglages** que ceux de la base (repère, point, hauteur, antenne) est
  refusée (409), que le service PPP tourne ou non ; de même si rien ne dit avec quels réglages elle a été
  calculée. Détail : [`point-reference.md`](point-reference.md).
- Le **minimum de solutions moyennées** est tenu par le serveur : 720 par défaut, réglé par
  l'administrateur seulement. Le `min_n` du client ne peut que le relever.
- La **dernière solution** doit être fixe, en marche et avoir moins de 10 minutes ; sinon 409. Une moyenne
  gardée d'un calcul arrêté n'est donc plus adoptable, même longue.
- `expected_x`, `expected_y`, `expected_z` (ensemble, sinon 400) donnent la moyenne que l'opérateur a vue :
  si celle du serveur s'en écarte de plus de **5 mm**, 409, à relire. Une moyenne bouge un peu à chaque
  solution, la demander identique la ferait refuser presque toujours. C'est la moyenne du serveur qui est
  enregistrée, jamais celle du client.
- Si la mise à jour de la sourcetable échoue, l'adoption reste enregistrée ; l'échec est rendu dans
  la réponse (`sourcetable.ok = false`, avec son message), noté dans la fiche et au journal.
- Vigie (fiche de la base, onglet « Accès et droits », Autres données) montre la dernière adoption
  avec son état honnête et, pour un opérateur, un bouton « Adopter la moyenne PPP » qui envoie une
  clé d'idempotence, la génération attendue et la moyenne montrée. **Réseau › SSR et PPP › Position des
  bases** propose la même adoption ; les deux relisent la mesure juste avant d'envoyer, et redemandent
  l'accord si elle a changé.

## Routes

| Route | Rôle | Effet |
|---|---|---|
| `POST /api/v1/ppp/bases/{mp}/adopt?min_n=&expected_generation=&expected_x=&expected_y=&expected_z=` | opérateur | adopte la moyenne PPP ; en-tête facultatif `Idempotency-Key` (1 à 128 caractères ASCII visibles) |
| `GET /api/v1/ppp/bases/{mp}/adoption` | personnel | 20 dernières adoptions de la base, minimum du serveur, génération en vigueur |
| `GET /api/v1/ppp/adoption/settings` | personnel | minimum de solutions du serveur |
| `PUT /api/v1/ppp/adoption/settings {"min_n"}` | administrateur | règle ce minimum (1 à 100 000) |

Réponse d'une adoption acceptée (200) : `adopted`, `ecef`, `n` comme le hub Rust, plus `adoption`
(la fiche), `etat_texte`, `rejeu` (même clé déjà vue), `deja_en_vigueur`, `sourcetable`. Les
erreurs gardent les statuts et les messages du Rust (400 « pas assez de solutions fixées moyennées
(minimum N) pour MP », 403, 500), plus 409 (conflit, autre point, autres réglages,
solution non fixe, arrêtée ou trop vieille, moyenne changée depuis l'affichage) et 400 pour une clé mal
formée ou une moyenne attendue incomplète.

États d'une fiche : `diffusion_en_attente`, `diffusee_verifiee`, `aucun_relais`, `remplacee` (la
référence a changé depuis par une autre voie : saisie, autre adoption).

## Écart voulu avec le hub Rust

Le hub Rust de référence (`api/engine.rs`, `ppp.rs`, `gnss_transform.rs`) répond « adopted » même
quand l'historique n'est pas écrit, ignore l'échec du caster sans rien journaliser, laisse passer
deux adoptions simultanées et les envois répétés, laisse le client abaisser le minimum à une
solution, et son relais ne diffuse la nouvelle position qu'à la reconnexion de la source. Le hub C
corrige tout cela : c'est un écart voulu, déclaré

- dans `c/rtkc-hub/banc/ecarts_c.json` : table `base_reference_adoptions` et clé de réglage
  `ppp:adoption_min_n` (rubrique `tables`), réponses 200 des deux adoptions du scénario `moteur_ppp`
  (rubrique `requetes` : le Rust est vérifié sur `"adopted":true`, le C sur sa fiche), minimum du
  serveur ramené à 1 dans la base du C du banc (rubrique `sql_avant_c`) pour comparer ce que les
  deux hubs ont en commun, réglages notés avec chaque moyenne posée par un scénario (même rubrique),
  solution rendue fixe et récente le temps de ces deux requêtes, dans la base du C seulement (`sql_avant`
  et `sql_apres` de `requetes`) ;
  aucune comparaison n'est retirée ;
- en tête de `src/routes_adoption.c` et de `src/transform_main.c`.

Les essais propres au hub C : `make essai-adoption-ppp` (de bout en bout, branché sur `make check`)
et `make adoption-unitaire` (lecture de la 1005 dans un flux, tolérance).

## Migration et retour arrière

Migration `crates/hub/migrations/0182_adoptions_reference.sql` : table `base_reference_adoptions`
(lue et écrite par le hub C seulement). Aucune donnée existante n'est modifiée. Le réglage du
minimum est une ligne de `settings`, absente tant que l'administrateur ne l'a pas changé.

Retour arrière (hub arrêté) :

```sql
DROP TABLE base_reference_adoptions;
DELETE FROM settings WHERE key = 'ppp:adoption_min_n';
DELETE FROM _sqlx_migrations WHERE version = 182;
```

La référence des bases et leur historique (`bases`, `base_positions`) restent tels quels.

## Limites connues

- `POST /api/v1/network/adopt` (alignement sur le réseau) et l'adoption d'un levé absolu
  (`/api/v1/surveys/{id}/adopt`, gardée selon la qualité du levé : [`adoption-leve.md`](adoption-leve.md))
  n'ont pas toutes ces garanties : ni fiche, ni clé d'idempotence. Pour une
  seule base, l'alignement accepte l'écart montré (`expected_de`, `expected_dn`, `expected_du`) et répond
  409, sans rien écrire, s'il a changé de plus de 5 mm.
- Le critère d'adoption ne regarde que le nombre de solutions moyennées, pas leur dispersion ni la
  durée couverte.
- L'adoption ne change pas le repère ni le point d'antenne de la base : elle les note tels qu'ils
  sont. Une moyenne qui n'est pas au même point que la référence (repère au sol d'un côté, antenne de
  l'autre) est refusée (409) : [`point-reference.md`](point-reference.md). Entre ARP et centre de phase,
  elle reste admise : l'écart va de quelques centimètres à plus de 10 cm selon l'antenne.
- La vérification lit le flux des relais du hub ; ce que reçoivent les Stations n'est pas vérifié.
