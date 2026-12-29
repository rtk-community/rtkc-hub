# Levé absolu : sources communes au hub et à la Station

Le hub et la Station calculent la position d'une base avec **les mêmes fichiers**, copiés octet pour octet. Ils restent
au hub, dans `c/rtkc-hub/src/` ; une correction se fait ici, jamais dans la copie.

| Fichier | Rôle |
|---|---|
| `buf`, `text`, `json`, `chrono`, `compat.h`, `mh_common.h` | outils de texte, de JSON et de dates |
| `ppp_cli`, `ppp_post` | la commande `post` : un calcul PPP sur des fichiers |
| `leve_outils` | fonctions pures communes au levé et au PPP en direct |
| `leve_calcul` | jours, familles de produits, décompression, calculs d'un levé, résultat |

Elles ne demandent que le port du codec et du moteur (`c_port`), Jansson, zlib et la bibliothèque mathématique. Ni
PostgreSQL, ni libevent, ni OpenSSL, ni extension de la glibc (`-D_POSIX_C_SOURCE=200809L`).

`mh_survey_compute` reçoit **la fonction qui exécute `post`** : le hub lance un programme à part
(`mh_survey_post_programme`, `src/survey.c`), qui n'hérite de rien ; la Station peut appeler le calcul dans son propre
processus (`mh_survey_post_direct`). Restent propres au hub : téléchargement, dépôt manuel, recherche des produits.

`make check-leve-partage` (dans `make check`) compile et lie la liste seule, avec gcc et clang, puis vérifie sur des
mesures simulées que le levé est celui de `mh-ppp survey`, au bit près.
