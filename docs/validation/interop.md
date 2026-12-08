# Clients NTRIP du marché

Essai local, contre le caster du dépôt. Rien ne sort du PC. Le montage NEAR
et le VBS restent dans `scripts/e2e.sh`, parce qu'ils passent par le hub.

Lancement : à la main, ou le flux « clients NTRIP du marché » (chaque lundi,
ou à la demande). Pas à chaque poussée.

```text
python3 scripts/interop-clients.py
```

`INTEROP_GGA_60=1` ajoute la cadence d'une minute. `INTEROP_EXIGER_STR2STR=1`
fait échouer l'essai si RTKLIB n'a rien reçu. Le flux du lundi pose cette
variable.

| Client | Ce qu'on regarde |
| --- | --- |
| prise directe | table des sources, flux, NTRIP 1 et 2 (`Ntrip-Version`), reprise après coupure, GGA à 1 s et 10 s, rover servi sans identifiant valable, source refusée |
| curl | même table, en NTRIP 1 (`--http1.0`) et en NTRIP 2 |
| RTKLIB `str2str` | `-in ntrip://…` et une phrase GGA par seconde (`-n 1`) |
| BKG BNC | `--nw --key mountPoints` et `--key ntripVersion`, s'il est installé |

BNC n'est pas dans les paquets d'Ubuntu. S'il n'est pas là, l'essai le dit
et continue. On ne le télécharge pas tout seul.

## Comportement attendu

Le réseau Centipède n'exige aucun identifiant pour les rovers : c'est le
choix du propriétaire. Un client qui demande le flux, même avec un mauvais
mot de passe, le reçoit. Ce n'est pas un défaut.

L'inverse est contrôlé. Une source, c'est-à-dire une base qui publie,
avec un mauvais mot de passe est refusée. En NTRIP 1 le caster répond
`ERROR - Bad Password`. En NTRIP 2 il répond `401`. Les deux sont un refus.
