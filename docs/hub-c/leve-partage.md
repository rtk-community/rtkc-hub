# Levé absolu : sources communes au hub et à la Station

Le hub et la Station calculent la position d'une base avec **les mêmes fichiers**, copiés octet pour octet. Ils restent
au hub, dans `c/rtkc-hub/src/` ; une correction se fait ici, jamais dans la copie.

| Fichier | Rôle |
|---|---|
| `buf`, `text`, `json`, `chrono`, `compat.h`, `mh_common.h` | outils de texte, de JSON et de dates |
| `ppp_cli`, `ppp_post` | la commande `post` : un calcul PPP sur des fichiers |
| `leve_outils` | fonctions pures communes au levé et au PPP en direct |
| `leve_calcul` | jours, familles de produits, décompression, calculs d'un levé, résultat ; lecture des fichiers pour la règle N |
| `leve_controle` | règle N : mesures, écarts, décision ; ni fichier, ni réseau, ni horloge |
| `leve_controle_raisons.def` | liste fermée des raisons, lue par le C et par Python |
| `leve_adoption`, `leve_adoption_texte` | codes, valeurs en JSON et en « clé=valeur », textes en français et en anglais |

Elles ne demandent que le port du codec et du moteur (`c_port`), Jansson, zlib et la bibliothèque mathématique. Ni
PostgreSQL, ni libevent, ni OpenSSL, ni extension de la glibc (`-D_POSIX_C_SOURCE=200809L`).

La règle est décrite dans [`adoption-leve.md`](adoption-leve.md). Celui qui appelle dit dans `mh_survey_input` ce que lui
seul sait : antenne en place, base voisine (N12), position autonome (N13). `MH_LEVE_SANS_OBJET` : la question ne se
pose pas. Une réponse oubliée vaut « inconnu », donc un refus.

`mh_survey_compute` reçoit **la fonction qui exécute `post` et `mesures`** : le hub lance un programme à part
(`mh_survey_post_programme`, `src/survey.c`), qui n'hérite de rien ; la Station peut appeler le calcul dans son propre
processus (`mh_survey_post_direct`). Restent propres au hub : téléchargement, dépôt manuel, recherche des produits.

`make check-leve-partage` (dans `make check`) compile et lie la liste seule, avec gcc et clang, puis vérifie sur des
mesures simulées que le levé est celui de `mh-ppp survey`, au bit près.

`build/mh-leve-regles` répond à la même règle en ligne de commande, pour les scripts de l'épreuve : `N`, `MESURES`,
`ECARTS`. Pour `N`, une mesure non donnée est inconnue, donc refusée si la règle en a besoin. La première règle d'adoption (commit b565f496) est gardée dans `tools/regle-h/`, pour la comparaison seulement.

**Satellites sans antenne** : `post --sat-antennas`, l'option du levé, écarte du calcul ceux qui ont orbite et horloge mais
pas d'antenne dans la table, et rend leurs noms (`satellites_without_antenna`) et le nombre des autres
(`satellites_with_antenna`). Au-delà de deux, la table est sans doute trop vieille. Si aucun satellite employé n'y est,
rien n'est écarté : la règle N refuse le levé, et la commande `mh-ppp survey` s'arrête avec une erreur. Les avertissements
du levé nomment une fois chaque satellite écarté par l'un de ses calculs (retenu, contrôle, moitiés), et chaque satellite
dont une bande n'a pas de variation dans la table (`satellites_without_variation`).
