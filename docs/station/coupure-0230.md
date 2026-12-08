# Coupure Station → hub vers 02:30 : enquête et correction (02/12/2026)

Protocole de mesure : `docs/exploitation/coupure-nuit-0230.md` (commité avant la première mesure).
Rien n'a été fait sur une machine réelle : tout ce qui suit est mesuré au banc local.

## Ce qui est établi (banc local, `c/rtkc-hub/tools/banc_nuit.py`)

Base de 7,5 Go (2,6 millions de fenêtres QC, 10 bases, 30 jours), vrai back-office Rust, trois
liaisons de Station simulées au rythme et aux délais du vrai client, `deploy/backup.sh` d'origine
lancé tel quel. PostgreSQL 16 (la panne a été vue sous PostgreSQL 17 ; le hub est en 19 depuis le 01/12).

| Condition | Passe | Phase | Requêtes | Médiane | Maximum | Coupures vues par les Stations |
| --- | --- | --- | --- | --- | --- | --- |
| A, disque rapide (essai du banc, données trop répétitives) | 1 | sauvegarde (130 s) | 69 | 0,02 s | 0,37 s | 0 |
| B, disque bridé (20 Mo/s écrits, 40 lus), base limitée à 2 processeurs et 1 Go | 1 | repos (120 s) | 56 | 0,02 s | 15 s | 1 |
| B | 1 | sauvegarde (369 s) | 90 | 9,9 s | délai dépassé | **47** |
| B | 2 | repos (120 s) | 59 | 0,02 s | 3,4 s | 0 |
| B | 2 | sauvegarde (377 s) | 79 | 10,0 s | délai dépassé | **44** |

La troisième passe « avant » a été interrompue et n'a pas été refaite (place manquante sur la
machine d'essai). À la lettre du protocole (« au moins une coupure pendant la sauvegarde, aucune au
repos, dans au moins 2 passes sur 3 »), seule la passe 2 remplit la règle : la passe 1 a aussi une
coupure au repos (une lecture des générations à 15 s, le défaut n° 1 ci-dessous, déjà lent au repos
sur disque lent). Le défaut est donc net (47 et 44 coupures pendant la sauvegarde contre 1 et 0 au
repos), mais la règle des 2 passes sur 3 n'est pas formellement remplie. Une coupure = une requête qui dépasse le délai de
la Station (15 s, 20 s ou 45 s) ou une réponse 5xx.

**Sur un disque lent, la sauvegarde coupe la liaison ; sur un disque rapide, non.** Pendant les
coupures, les connexions du hub attendent (relevé de `pg_stat_activity` chaque seconde) :
l'écriture du journal de PostgreSQL (`LWLock/WALWrite` ×1369 et ×1458, `IO/WALSync`), le verrou
d'une ligne tenue par une autre écriture du hub (`Lock/transactionid` ×1071 et ×737), et la
lecture du disque (`IO/DataFileRead`). Requêtes du hub de plus de 2 s, par ordre de fréquence :

1. `generations` : les octets d'une génération étaient recomptés à chaque lecture sur toutes ses
   fenêtres QC (260 000 lignes par base) : 5 à 15 s même au repos sur disque lent, 95 à 114 s
   pendant la sauvegarde ;
2. `counters()` : chaque lecture d'une Station (état, événements, générations) **réécrivait** une
   ligne de la base et attendait donc le disque et le verrou de cette ligne (35 s) ;
3. la dernière télémétrie par base (contexte du réseau) parcourait toute la table (30 s). Sous
   PostgreSQL 19 cette requête est déjà légère (11 blocs lus) : ce point ne vaut que jusqu'à la 17.

La copie elle-même écrit d'abord 4,9 Go non compressés, puis les relit pour `gzip -9`.

## Après correction : les coupures disparaissent (banc, condition B, 02/12/2026)

Même banc, même méthode, mêmes chiffres que la preuve « avant » : base de 7 546 Mo (2,59 millions de
fenêtres QC, 432 000 lignes de ciel et de télémétrie), PostgreSQL 16, disque bridé à 20 Mo/s en
écriture et 40 Mo/s en lecture, base limitée à 2 processeurs et 1 Go, trois Stations simulées. Hub
Rust corrigé (construit en mode optimisé), `deploy/backup.sh` de la branche (`pg_dump -Z 6`) lancé tel quel.

| Condition | Passe | Phase | Requêtes | Médiane | 99ᵉ centile | Maximum | Coupures vues par les Stations |
| --- | --- | --- | --- | --- | --- | --- | --- |
| B, avant | 1 | sauvegarde (369 s) | 90 | 9,9 s | — | délai dépassé | **47** |
| B, avant | 2 | sauvegarde (377 s) | 79 | 10,0 s | — | délai dépassé | **44** |
| B, après | 1 | repos (120 s) | 63 | 0,03 s | 0,06 s | 0,06 s | 0 |
| B, après | 1 | sauvegarde (169 s) | 93 | 0,03 s | 0,17 s | 0,25 s | **0** |
| B, après | 2 | repos (120 s) | 60 | 0,03 s | 0,03 s | 0,03 s | 0 |
| B, après | 2 | sauvegarde (168 s) | 90 | 0,03 s | 0,07 s | 0,07 s | **0** |
| B, après | 3 | repos (120 s) | 57 | 0,02 s | 0,04 s | 0,04 s | 0 |
| B, après | 3 | sauvegarde (169 s) | 90 | 0,03 s | 0,04 s | 0,17 s | **0** |

**Critère du protocole atteint** : 3 passes sur 3 sans aucune coupure, aucune requête de Station
au-dessus de 5 s pendant la sauvegarde (pire passe : 0,25 s). La copie est complète à chaque passe
(402 Mo au lieu de 4,9 Go non compressés puis `gzip -9`) et la sauvegarde dure 168 à 169 s au lieu
de 369 à 377 s. Aucune attente de verrou pendant les trois passes.

Passe à part, avec la purge horaire rejouée (H4) : 0 coupure ; purge rejouée en 3 s, requêtes des
Stations au plus 0,04 s pendant la purge. Pendant la sauvegarde de cette passe, le maximum monte à
4,1 s (une télémétrie qui attend le verrou de la ligne `station_state` tenu par une insertion QC,
elle-même en attente du disque) : sous les 5 s du critère, mais c'est la plus mauvaise valeur vue.
Pendant la remise en place d'un jour de lignes périmées (hors mesure, préparation de la purge), des
lectures d'état ont pris jusqu'à 4,5 s.

Restauration d'une copie faite par le nouveau `backup.sh` (`banc_nuit.py sauvegarde`) : base de
766 Mo (3 jours), copie de 40 Mo complète, restaurée dans une base vide : **91 tables, 345 723 lignes,
mêmes comptes table par table**. La copie de la grande base (402 Mo) n'a pas été restaurée : la
place manquait sur la machine d'essai pour une seconde base de 7,5 Go.

Ce que le banc ne dit pas : quelle part revient au hub corrigé et quelle part au nouveau
`backup.sh` (les deux ont été mesurés ensemble ; les passes croisées n'ont pas été faites, faute de
place pour la copie non compressée de l'ancien script).

## Ce qui est exclu, et comment

- **Un verrou pris par `pg_dump`** : exclu. Les attentes de verrou relevées (18 et 21 par passe)
  sont toutes des `ShareLock on transaction` entre écritures du hub ; aucune n'attend `pg_dump`, et
  le hub ne lance aucun ordre exclusif en service (recherche dans tout le code).
- **La sauvegarde seule, sans disque lent** : en condition A, aucune requête au-dessus de 0,4 s.
- **Le réseau de la Station** : non reproduit ici (tout est sur 127.0.0.1) ; le message
  « câble, box, Wi-Fi » est donné pour toute erreur de transport, quelle qu'en soit la cause.

## Ce qui n'est PAS établi

- Que ce mécanisme soit celui du hub du propriétaire : son disque n'est pas connu d'ici. La
  condition B est un cas défavorable plausible (carte SD), pas une copie de sa machine.
- Que la purge horaire (H4) gêne les Stations : rejouée seule au banc après correction, elle ne
  les gêne pas (au plus 0,04 s) ; elle n'a pas été mesurée avant correction.

## Corrections écrites sur cette branche (hub Rust et hub C)

- lectures des Stations sans écriture (`counters`), octets des générations tenus à jour par le
  déclencheur QC (migration 0069), télémétrie et date de dernier usage du jeton validées sans
  attendre le disque, télémétrie par base lue par l'index ;
- `deploy/backup.sh` : `pg_dump -Z 6` écrit la copie compressée d'un seul jet, en priorité basse.

Une différence voulue : les octets d'une génération de plus de 30 jours comptent désormais tout ce
qui a été reçu depuis son début ; avant, la somme ne voyait plus les fenêtres QC déjà purgées.
Exception, une fois : pour une génération déjà ouverte au moment de la migration `0069`, le cumul
part de la somme des fenêtres encore conservées ce jour-là (contrat de l'API, document 4).

Essai : `c/rtkc-hub/tools/verif_station_lectures.py` (« disque muet » reproduit par
`synchronous_standby_names`, verrous tenus), rejoué le 02/12 sur le dernier commit, PostgreSQL 16 :
**18 vérifications sur 18** sur le hub corrigé (Rust et C) ; sur `main` (hub Rust et hub C
d'origine) : **12 échecs sur 18**. Les deux vérifications de la requête de télémétrie par base
passent des deux côtés : elles comparent les deux requêtes SQL, pas les deux hubs.

Autres preuves rejouées sur le dernier commit : `cargo fmt --all --check`, `cargo clippy -p
rtkc-hub --all-targets -D warnings`, `cargo test -p rtkc-hub` (323 réussis, 0 échec),
`make check` et `make normes` du hub C, `make verif-integration` (33 essais, 491 contrôles par hub,
0 écart Rust / C), `deploy/test_backup_permissions.py`. Toutes ces preuves ont tourné sous
PostgreSQL 16 : le hub du propriétaire est en 19, non installé sur la machine d'essai.

Côté Station (branche `travail/station-coupure-courte`, PR #73, à part) : une coupure de moins de
2 minutes rétablie seule tient une ligne, sans alerte ; la cause dépend de ce que la Station sait de
son réseau (ses flux partent-ils toujours ?).

## Relevés à faire sur le hub en service (lecture seule) pour trancher

1. Sur la Station, Diagnostics › Journaux : le « message brut » de la coupure de 02:3x
   (`network : error sending request` = pas de réponse ; `503 unavailable` = base du hub lente).
2. `docker compose logs -t --since 02:25 --until 02:45 backup backoffice db` : heure de
   « sauvegarde OK », erreurs « API station », redémarrage ou arrêt d'un processus de la base.
3. `ls -l --time-style=full-iso backups/` et
   `docker compose exec db psql -U hub -d hub -c "SELECT pg_size_pretty(pg_database_size('hub'))"`.
4. `lsblk -o NAME,ROTA,TRAN,MODEL,SIZE,MOUNTPOINT` et `docker info | grep 'Root Dir'` : sur quel
   disque sont la base et `backups/`.
5. `SELECT at, cpu_pct, load_1, mem_used_pct FROM host_metrics WHERE at::time BETWEEN '01:25' AND '01:45' ORDER BY at DESC LIMIT 60`
   (heures UTC) : la charge de la machine à ce moment-là, déjà gardée par le hub.
6. `systemctl list-timers --all` et `journalctl -k --since 02:25 --until 02:45` : autre tâche à
   02:30, mémoire saturée, erreurs de disque.

**Décision attendue du propriétaire** : pour une preuve directe, déplacer une nuit la sauvegarde
(`BACKUP_AT=03:40` dans `.env`) et voir si la coupure suit l'heure. C'est une action sur le hub
réel : non faite.
