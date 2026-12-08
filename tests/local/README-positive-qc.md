# Station → caster → contrôle qualité Hub (PC)

Ce banc utilise les binaires existants : simulateur `source`, Station, caster C,
Hub et service `gnss-qc`. PostgreSQL est temporaire. Toutes les connexions sont
sur `127.0.0.1` avec ports éphémères ; les seuls processus arrêtés sont ceux que
le banc a créés. Les paramètres réels des stations ne sont jamais lus.

Le simulateur fournit des trames structurées (mesures synthétiques, pas des
observations terrain). Station relaie SIMIN vers LOCALQC en NTRIP v2. Deux fenêtres
successives doivent avoir des époques, les messages 1005/1033, aucun CRC erroné et
un score d'au moins 90. Le résultat doit être visible dans l'API Hub, puis dans
une réponse HTTP 200 effectivement lue par le client Station authentifié. Le
journal d'échanges ne doit pas exposer son jeton temporaire.

Les délais du produit sont conservés. Maximum d'attente QC : 85 secondes ; lecture
Station : 185 secondes supplémentaires, pour couvrir le recul de 120 secondes demandé avant la première analyse du ciel. Une erreur échoue le banc et les enfants
sont récoltés. Les journaux d'échec ne contiennent que les identités synthétiques
du banc et ne font pas partie du rapport de livraison.

Variables requises : `LOCAL_BIN` (répertoire des quatre binaires Rust),
`LOCAL_PG_BIN`, `LOCAL_PG_LIB`, `LOCAL_QC_REPORT` (chemin du rapport JSON).
Lancer `python3 tests/local/probe-station-qc-0136.py` depuis la copie du projet.
Le caster est le caster C23 de la copie épinglée `caster/`, construit par `scripts/caster-c23.sh`
(ou celui que donne `LOCAL_CASTER`).

Cette preuve ne qualifie ni précision GNSS, ni matériel, ni réseau distant.
L'API Station-Hub utilise ici HTTP explicitement autorisé sur boucle locale ; les
preuves HTTPS/appairage/rotation sont distinctes (0112, 0131).

## English

This disposable loopback test uses actual Station, C caster, Hub, QC and PostgreSQL
processes with synthetic simulator frames. It requires two positive QC windows,
zero CRC errors, the corresponding Hub API result and an actual successful status
read by the authenticated Station client. No product timer is shortened. All
children are owned and reaped; production files, receivers and networks are unused.
The five environment variables above select local binaries and report output.
This is a data-flow/API integration proof, not GNSS accuracy or hardware validation.
TLS lifecycle evidence is covered separately; this fixture explicitly uses HTTP
on loopback only.
