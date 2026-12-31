# Clients NTRIP du marché

Le banc utilise un montage direct sur `127.0.0.1` et deux trames RTCM 3
synthétiques, une position 1005 et une observation GPS MSM7 (1077).
Le test hors ligne vérifie le type, la longueur et le CRC-24Q de chaque trame.

Lancement : à la main, ou le flux « clients NTRIP du marché » (chaque lundi,
ou à la demande). Pas à chaque poussée.

```text
python3 -I scripts/test_interop_clients.py
python3 -I scripts/interop-clients.py
```

Par défaut, le banc appelle `scripts/caster-c23.sh`. Pour réutiliser un binaire
local déjà construit, affecter son chemin à `E2E_CASTER`.
`INTEROP_GGA_60=1` ajoute la cadence d'une minute. `INTEROP_EXIGER_STR2STR=1`
fait échouer l'essai si le fichier de RTKLIB ne contient pas les deux trames
intactes à la suite. Le flux du lundi pose cette variable.

| Client | Ce qu'on regarde |
| --- | --- |
| prise directe | table des sources, flux, NTRIP 1 et 2 (`Ntrip-Version`), reprise après coupure, GGA à 1 s et 10 s, rover servi sans identifiant valable, source refusée |
| curl | statut « SOURCETABLE 200 OK » en NTRIP 1 et « HTTP/1.1 200 OK » en NTRIP 2, présence du montage TEST dans les deux tables |
| RTKLIB `str2str` | `-in ntrip://…` et une phrase GGA par seconde (`-n 1`) |
| BKG BNC | `--nw --key mountPoints` et `--key ntripVersion`, s'il est installé |

Pour chaque cadence GGA, le client envoie deux phrases, lit les données pendant
l’intervalle et attend de nouveau les deux trames après le second envoi. Ce
contrôle porte sur la continuité du flux direct. Il ne prouve pas que le caster
utilise la position pour choisir une base.

BNC n'est pas dans les paquets d'Ubuntu. S'il n'est pas là, l'essai le dit
et continue. On ne le télécharge pas tout seul.

## Comportement attendu

Le réseau Centipède n'exige aucun identifiant pour les rovers : c'est le
choix du propriétaire. Un client qui demande le flux, même avec un mauvais
mot de passe, le reçoit. Ce n'est pas un défaut.

L'inverse est contrôlé. Une source, c'est-à-dire une base qui publie,
avec un mauvais mot de passe est refusée. En NTRIP 1 le caster répond
`ERROR - Bad Password`. En NTRIP 2 il répond `401`. Les deux sont un refus.

## Sourcetables distantes lues par Hub

Lorsqu’un caster SSR répond en HTTP/1.1 avec une longueur de corps annoncée
par `Content-Length`, Hub attend ce nombre d’octets. Si la connexion se ferme
trop tôt, Hub signale une sourcetable tronquée et écarte les lignes reçues.
La présence de `ENDSOURCETABLE` dans ces octets ne suffit pas à valider le corps.
Ce contrôle suit la [RFC 9112, § 6.3, point 6](https://www.rfc-editor.org/rfc/rfc9112.html#name-message-body-length).

La lecture conserve la tolérance historique pour les réponses
`SOURCETABLE 200 OK` (NTRIP v1) et HTTP/1.0, ainsi que les règles propres
aux corps sans longueur annoncée et aux réponses par blocs.
Le banc du parseur se lance sans serveur ni réseau avec
`make -C c/rtkc-hub essai-sourcetable`.
