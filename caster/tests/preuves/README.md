<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->
# Preuves en boîte noire

Sept points que le banc de comparaison ne couvrait pas : TLS, proxy amont, synchronisation,
GELF, conversion RTCM, quotas, IPv6. Chaque point a un essai qui ne connaît du caster que sa
ligne de commande, ses fichiers, le réseau (127.0.0.1 et `::1`) et ce qu'il écrit. Les données
sont fabriquées par l'essai. Python 3 et sa bibliothèque standard, `openssl` pour les
certificats d'essai (faits à la volée, jamais dans Git).

**Les critères et les seuils sont dans [`CRITERES.md`](CRITERES.md), gelés avant toute mesure**
(commits « gel : »). On ne les change pas pour passer au vert.

```sh
make preuves            # vert attendu : caster du dépôt (build/test/caster)
make preuves-asan       # de même sous ASan + UBSan
make preuves-valgrind   # de même sous valgrind (environ 10 min)
make preuves-rouge      # rouge attendu : un caster par défaut provoqué
make preuves-rouge DEFAUTS="R-QTA-1 R-TLS-2"     # quelques défauts seulement
python3 -I tests/preuves/quotas.py build/test/caster     # une seule preuve
```

| Fichier | Point | Critères |
|---|---|---|
| `tls.py` | TLS des écoutes | T1 à T13 |
| `proxy.py` | proxy amont (relais `relay`, ancienne clé `proxy`) | P1 à P11 |
| `synchro.py` | synchronisation de nœuds (**non écrite** : son absence est prouvée nette) | S1 à S6 |
| `gelf.py` | événements en GELF sur UDP | G1 à G10 |
| `rtcm.py` | conversion MSM7 vers MSM4 | C1 à C11 |
| `quotas.py` | quotas de la liste de blocage | Q1 à Q13 |
| `ipv6.py` | IPv6 par de vraies prises `::1` | I1 à I10 |
| `commun.py` | outils communs (lancement du caster, trames fabriquées, lecture du réseau) | |
| `rouge.py` | essais rouges : liste des défauts et de la ligne changée pour chacun | |

**Vert** : chaque preuve finit par `CRITERES_EN_ECHEC: aucun` et le code 0.

**Rouge** : `rouge.py` copie un fichier de `src/`, y change la ligne du défaut (le dépôt n'est
jamais modifié), construit un caster et joue la preuve du point. Elle doit échouer sur le
critère nommé (`ROUGE`). `NON VU` fait échouer la commande. `SANS EFFET` : défaut gardé dans la
liste alors qu'il ne change rien de visible, parce qu'un second verrou tient le critère
(`CRITERES.md` l'explique à chaque fois).

**IPv6** : sans IPv6 sur la machine, `ipv6.py` écrit « NON JOUÉ » et sort avec le code 77. C'est
admis en local seulement ; dans la CI (variable `CI`), c'est un échec.

Ports : `CASTER_PREUVES_PORT` (24500 par défaut) et les neuf suivants.
