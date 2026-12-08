# Caster NTRIP du projet RTK Community

Caster NTRIP écrit en C23, entièrement par le projet RTK Community, sous licence AGPL-3.0-or-later.

**Statut : c'est le caster livré**, celui qu'installe ce dépôt : le service `caster` du
`docker-compose.yml`, à la racine du dépôt, le construit depuis ce dossier. Toutes les étapes
de [`docs/conception.md`](docs/conception.md) § 5 ne sont pas finies : ce qui est fait et ce qui
ne l'est pas encore est dit ci-dessous.

- Conception, objectifs et preuves attendues : [`docs/conception.md`](docs/conception.md)
- Règles de travail : `AGENTS.md`
- Licence : [`LICENSE`](LICENSE) (GNU AGPL v3)

## Construire et vérifier

Sur Ubuntu 24.04 : `apt install gcc-14 clang-18 libclang-rt-18-dev libssl-dev libjansson-dev libevent-dev libcrypt-dev libprotobuf-c-dev valgrind make python3`.

À l'exécution, le caster est lié dynamiquement à `libprotobuf-c1` (1.4.1, API d'administration en
Protobuf, `docs/contrats/admin-protobuf.md`), en plus de `libssl3t64`, `libjansson4`,
`libevent-core-2.1-7t64` et `libcrypt1` : une machine qui ne fait que l'exécuter a besoin de
`apt install libprotobuf-c1`. Le générateur `protoc-c` (`protobuf-c-compiler`) ne sert qu'à
refaire `src/api/genere/` (`make protobuf`), versionné.

```sh
make            # binaire durci build/caster
make normes     # chaque .c compilé seul par gcc-14 et clang-18, 0 avertissement
make test       # essais unitaires, essais du binaire et du service (tests/service.py)
make asan       # mêmes essais sous ASan + UBSan (fuites comprises)
make valgrind   # mêmes essais sous valgrind
make test CASTER_ESSAI_PORT=24300   # autre base de ports (30 à partir d'elle), pour deux séries en même temps
make fuzz       # libFuzzer, FUZZ_SECONDS=60 par cible
build/caster -c caster.yaml           # servir (SIGHUP : recharger ; SIGTERM, SIGINT : arrêter)
build/caster -c caster.yaml --check   # vérifier une configuration et les fichiers qu'elle nomme
build/caster -c caster.yaml --resume  # résumé de la configuration, sans secret
build/caster-reprise ANCIEN NOUVEAU   # reprise du dossier d'une installation existante, avec rapport (docs/reprise.md)
python3 -I tests/charge.py build/caster   # charge : 1 000 rovers, 10 sources (hors CI)
python3 -I tests/boucle.py build/caster   # coût d'une boucle de reconnexion folle (hors CI)
make banc ECARTS=1   # banc boîte noire contre la référence enregistrée (banc/README.md) ; banc-reference et banc-attendus (transcriptions figées de ce caster, banc/gel/) en CI
make analyse   # analyse statique, comparée aux relevés connus (CI avec SEMGREP=0, docs/analyse-statique.md)
make afl       # AFL++ sur trois lecteurs, AFL_SECONDES=1500 par cible (hors CI)
make image     # image Docker (Debian 13, WAMR et nats.c téléchargés et vérifiés) puis son essai (docs/image.md)
```

Fait et prouvé au banc (étapes 1 à 4 de [`docs/conception.md`](docs/conception.md) § 5) : NTRIP 1
et 2 (sources, rovers, sourcetable, chunked), avec les écarts voulus de
[`docs/contrats/ntrip.md`](docs/contrats/ntrip.md) § 8. Fait aussi, éteint par défaut : le relais
amont et TLS des écoutes (étape 9, pas encore finie). Pas encore finis (étapes 5 à 8, 10 et 11) : événements et NATS, base la
plus proche (`NEAR`) et VBS, API d'administration et journaux, WebAssembly, banc de charge,
secours automatique entre deux machines.
Accès : `source.auth`, `host.auth` et les quotas de la `blocklist`, plus trois extensions décrites
dans [`docs/extensions/acces.md`](docs/extensions/acces.md) : contrôle de chaque rover par compte
(droits par point de montage ou groupe, plafond de sessions, mots de passe en empreinte
seulement) avec la clé `rover_auth_file`, désactivé par défaut ; bannissement progressif d'une
adresse après 5 mots de passe faux en une minute, actif par défaut ; plafond global de
connexions. Une boucle de reconnexion folle coûte 0,05 % d'un cœur (95 % sans bannissement).
Contrats des formats et de l'API : [`docs/contrats/`](docs/contrats/).
