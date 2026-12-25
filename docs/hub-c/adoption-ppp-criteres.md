# Adoption PPP d'une position de base : critères de réussite (gelés)

Ce fichier est commité **seul, avant tout correctif** (« gel : »). Les seuils ci-dessous ne
changent plus ; le correctif est jugé sur eux, en une seule passe des scénarios.

## Objet

`POST /api/v1/ppp/bases/{mp}/adopt` du hub C (`c/rtkc-hub`) : la moyenne des solutions PPP fixées
d'une base devient sa position de référence (celle que le relais diffuse en message 1005 et que
les Stations reçoivent).

Comportement d'avant le correctif, prouvé par essai sur 127.0.0.1 (base PostgreSQL jetable, faux
caster) : la route répond `{"adopted":true}` même quand l'historique n'a pas été écrit (S1), quand
la mise à jour de la sourcetable a échoué ou que le caster est arrêté (S2, S3, rien au journal) ;
deux adoptions simultanées passent toutes les deux (S4) ; un arrêt brutal laisse le client sans
réponse et rien n'est repris (S5) ; trois envois identiques donnent trois lignes d'historique (S6) ;
50 s après l'adoption, le relais diffuse encore l'ancienne position, la nouvelle ne part qu'à la
reconnexion de la source (S7) ; le client peut abaisser le critère à une seule solution (S0b).
Le hub Rust de référence fait la même chose : le correctif est un **écart voulu** avec lui.

## Valeurs des scénarios

R0 = (4627851,0000 ; 119640,0000 ; 4372993,0000) m ECEF, référence déclarée de la base `BASE1` ;
R1 = R0 + (0,10 ; −0,05 ; 0,08) m, moyenne PPP proposée (120 solutions) ; R2 = R0 + (0,20 ; −0,10 ;
0,16) m. Un relais `position_from_reference` réécrit la 1005 de `BASE1` (R0, une par seconde) et
publie `BASE1_T` sur un faux caster NTRIP local.

## Critères

| # | Scénario | Critère chiffré |
|---|---|---|
| C1 | S1 : écriture de l'historique refusée (`REVOKE INSERT ON base_positions`) ; S1b : écriture de la référence refusée (`REVOKE UPDATE ON bases`) | réponse d'erreur (statut ≥ 500) ; après : référence = R0 et `ref_source` inchangé, 0 ligne d'historique PPP, 0 adoption enregistrée, génération de référence inchangée |
| C2 | S0, S2 (dossier du caster remplacé par un fichier), S3 (API d'administration du caster arrêtée) | la réponse d'une adoption acceptée ne dit jamais « diffusée » : son état est « enregistrée, diffusion en attente » ou « aucun relais à vérifier » ; l'état « diffusée et vérifiée » n'est posé qu'après lecture du flux de **chaque** relais de la base par un client NTRIP, avec une 1005/1006 à 1 mm au plus de la référence adoptée sur chaque axe ; chaque contrôle est daté et un contrôle en échec donne sa cause ; un échec de la mise à jour de la sourcetable est dit dans la réponse (avec son message) et écrit au journal du hub (au moins une ligne) |
| C3 | reprise : S3 (relais arrêté pendant l'adoption puis relancé) ; S5a (hub et tâches de fond tués par SIGKILL pendant la transaction) ; S5b (tués après la validation, avant la réponse) | S3 : « diffusée et vérifiée » en 120 s au plus après la relance, sans action ; S5a : rien d'écrit (référence R0, 0 ligne), la même demande rejouée avec sa clé après redémarrage donne 200 et 1 ligne ; S5b : la demande rejouée avec sa clé donne 200 et la **même** adoption (même numéro), 1 ligne ; dans les deux cas « diffusée et vérifiée » en 120 s au plus après le redémarrage, sans action |
| C4 | S4 : deux adoptions simultanées sur la même base, chacune avec la génération de référence lue avant (`expected_generation`) | exactement un 200 et un 409 ; 1 ligne d'historique PPP ; référence finale = celle de la réponse 200 |
| C5 | S6 : même demande envoyée trois fois | avec la même clé `Idempotency-Key` : [200, 200, 200], même numéro d'adoption, 1 ligne d'historique, génération de référence augmentée de 1 exactement ; sans clé, valeur déjà en vigueur : 200 « déjà en vigueur », 0 ligne de plus, génération inchangée |
| C6 | S7 : relais `position_from_reference` en marche | la 1005 publiée par le relais vaut R1 (1 mm au plus par axe) moins de 30 s après la réponse de l'adoption, sans nouvelle connexion de publication du relais ni nouvelle connexion à la source |
| C7 | journal de chaque adoption | auteur (numéro du compte), ancienne valeur (x, y, z, source), nouvelle valeur (x, y, z), repère et point d'antenne de la base (vides seulement si la base n'en a pas, et alors dits vides), époque de la dernière solution PPP, nombre de solutions moyennées, minimum appliqué, génération de référence ; tous relus en base après S0 |
| C8 | S0b : critère d'adoption | minimum du serveur : 60 solutions par défaut, réglé par l'administrateur seulement ; le `min_n` du client ne peut que le relever : `min_n=1` et `min_n=0` avec 1 solution → 400, rien changé ; `min_n=200` avec 120 solutions → 400 |
| C9 | erreurs | chaque échec des scénarios S1, S2, S3 laisse au moins une ligne au journal du hub ou des tâches de fond |
| C10 | passe | scénarios S0 à S7 dans `c/rtkc-hub/tools/`, lancés par `make check` du hub C ; une seule passe sur le correctif, résultats bruts commités avec le script ; aucun seuil de ce fichier changé après ce commit |

Le banc de comparaison avec le hub Rust reste vert : les différences voulues sont déclarées là où le
dépôt liste ses écarts voulus, sans retirer aucune comparaison.

25 décembre 2026 · La valeur initiale passe à 720 solutions. Le critère C8 ci-dessus conserve le seuil historique du banc.
