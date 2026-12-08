# Conception du caster d'origine

État : brouillon de départ (27/11/2026). Ce document fixe **ce que le caster doit faire et
prouver**, pas encore comment chaque partie est écrite.

## 1. Pourquoi ce caster, et la barre à franchir

Le caster en service, l'ancien caster (BSD-3), est déjà l'un des meilleurs
casters libres : NTRIP 1 et 2, TLS, IPv6, base la plus proche, 10 000 rovers mesurés sans erreur
sur un tiers de cœur (audit du 27/11, « Audit caster d'origine concurrence »).

Ce caster-ci n'a de sens que s'il est **nettement meilleur**, au point que les mainteneurs et les
utilisateurs de l'ancien aient de vraies raisons de changer pour lui. Il doit donc :

1. **remplacer sans effort** : mêmes fichiers de configuration, même API d'administration, mêmes
   réponses aux bases et aux rovers que l'ancien caster (§ 3) ; on remplace le binaire, rien
   d'autre ;
2. **gagner nettement sur ce qui compte** (§ 2), chiffres publiés et rejouables ;
3. **ne rien perdre** : toute fonction de l'ancien caster est reprise ou son absence est écrite.

Tant que ces trois points ne sont pas prouvés, il reste une piste.

## 2. Objectifs mesurés

Chaque objectif a un essai qui dit « atteint » ou « pas atteint ». Les valeurs suivies de \* sont
des cibles proposées, à confirmer par une première mesure.

### P1 — confiance (condition pour envisager un remplacement)

| # | Objectif | Preuve |
|---|---|---|
| 1 | **Contrôle de chaque rover dans le caster**, avant le premier octet : comptes, droits par point de montage ou groupe, plafond de sessions par compte (en option, pour garder le comportement ouvert de l'ancien caster quand on le veut). | Essai : 0 octet envoyé à un client refusé ; la session de trop est refusée sur le champ. |
| 2 | **Aucun défaut connu**, binaire durci. | `normes`, ASan/UBSan, valgrind propres ; fuzzing ≥ 24 h\* par entrée réseau ou fichier ; essais dédiés « GGA géante », « en-têtes répétés », « amplification de sourcetable ». |
| 3 | **Résistance aux abus** : bannissement progressif après échecs, plafond global de clients, plafonds par préfixe IP (comme l'ancien caster), pas de relais ouvert. | 5\* échecs en 1 min → blocage croissant ; une boucle de reconnexion folle coûte ≤ 1 %\* de processeur ; plafonds respectés. |
| 4 | **Administration sûre** : identifiants jamais dans une URL ni un journal, mots de passe uniquement hachés, port d'administration séparé par défaut, secrets effacés de la mémoire. | Essais sur chaque route et chaque niveau de journal. |

### P2 — avantage net

| # | Objectif | Preuve |
|---|---|---|
| 5 | **Secours automatique** entre deux machines. | Arrêt du nœud principal → rovers de nouveau servis en < 10 s\* ; essai rejoué à chaque version. |
| 6 | **Performance prouvée dans les conditions réelles.** | Banc publié : ≥ 10 000 rovers **sur Raspberry Pi 4/5, avec TLS**, 0 erreur ; connexion < 100 ms pour 99 % ; délai ajouté < 10 ms\* ; ≤ 10 Ko\* de mémoire par rover ; au moins aussi bon que l'ancien caster sur la même machine. |
| 7 | **Base la plus proche sans mauvaise surprise** (même hystérésis par défaut que l'ancien caster, bases nommées toujours listées, exclusions SSR / sans observation / `no-near`). | Banc de comparaison + essais de bascule. |
| 8 | **Historique de connexions exportable** (CSV : utilisateur, début, fin, point de montage, volume, base servie). | Écart 0 avec les journaux. |

### P3 — finition

| # | Objectif | Preuve |
|---|---|---|
| 9 | Tout est testé : TLS, IPv6, relais amont, synchronisation, rechargement. | Banc automatique. |
| 10 | Confort : filtrage de sourcetable, plusieurs filtres et conversions RTCM, carte des rovers (via le hub). | Essais. |
| 11 | Ouvert et mesurable : API documentée, métriques Prometheus, Linux et conteneur. | Documentation + essais. |

## 3. Contrats de compatibilité (à extraire et figer en premier)

Le remplacement « sans effort » repose sur ces contrats. Chacun est d'abord **décrit dans
`docs/contrats/`** à partir des formats et du comportement observé (jamais du code du caster
actuel), puis vérifié par le banc.

- **Configuration** : `caster.yaml` (sous-ensemble YAML réellement utilisé : écoute, fichiers,
  journaux, niveau de journal, hystérésis, files d'attente, proxys amont, nœuds, VBS,
  administration…), `sourcetable.dat`, `source.auth`, `host.auth`, `blocklist`,
  `sourcetable-filter.json`. Rechargement par SIGHUP et par l'API.
- **API d'administration** (utilisée par le hub, `crates/hub/src/mapi.rs`) : `GET /adm/api/v1/net`,
  `/rtcm`, `/sourcetables` ; `POST /adm/api/v1/reload`, `/drop` ; plus les métriques Prometheus.
  Format JSON identique ; seule l'authentification change (en-tête au lieu de l'URL, objectif 4),
  avec l'ancienne forme acceptée en option le temps de la transition.
- **Protocole** : NTRIP 1 et 2 (client et source), chunked, `Ntrip-GGA`, sourcetable, codes et
  textes de réponse, choix NEAR et passage au service VBS (contrat `GET /<lat>/<lon>/<alt>`).
- **Banc de référence** : les 11 scénarios de `c_port/caster/banc/` du dépôt principal, rejoués
  contre l'ancien caster ; 0 écart sauf améliorations nommées.

## 4. Architecture visée

Un exécutable principal (plus `caster-nats`, livré avec lui : note des modules § 2), une boucle
libevent par fil, fils de travail en option ; modules séparés et
testables seuls :

- `net/` écoute TCP/TLS, IPv4/IPv6, PROXY v1 et X-Forwarded-For pour les mandataires de confiance ;
- `http/` lecture HTTP/1.x bornée (taille et nombre d'en-têtes, délais) ;
- `ntrip/` sessions source et rover, chunked, GGA ;
- `acces/` comptes, groupes, droits, plafonds, bannissement, liste de blocage ;
- `table/` sourcetable locale et amont, filtres ;
- `near/` choix de base (géométrie, hystérésis, exclusions) et passage au VBS ;
- `rtcm/` découpage, CRC, positions 1005/1006, filtres et conversions MSM ;
- `admin/` API JSON, métriques, historique CSV ;
- `config/` lecteur YAML (sous-ensemble) et fichiers associés ;
- `journal/` journaux, GELF ;
- `evt/` événements du cœur : un seul format pour tout ce qui se passe (connexion, refus,
  coupure, réglage changé), publiés vers NATS ;
- `stats/` écriture des événements dans ClickHouse (historique, RGPD) ;
- `api/` API d'administration en Protobuf (révision de configuration, quarantaine, arrêt
  d'urgence), à côté de l'API JSON de l'ancien caster ;
- `wasm/` règles et filtres en WebAssembly, dans un bac à sable.

NATS, ClickHouse, l'API Protobuf et WebAssembly font partie du cœur (décision du propriétaire
du 30/11/2026) : construits et essayés avec lui, pas en option ni à la fin. Détail :
[`extensions/modules-externes.md`](extensions/modules-externes.md).

**Place dans RTK Community** (même décision) : le caster est une pièce du hub, le serveur RTK Community,
à côté du back-office, du contrôle qualité, de la liaison des Stations et des calculs GNSS. Un
seul produit : un seul dépôt à terme (le caster entre dans `rtk-community/rtkc-hub` quand il
remplace l'ancien caster), une seule installation, un seul back-office qui le pilote. Il reste un
**programme à part** dans ce produit, pour une seule raison : les rovers ne perdent jamais leurs
corrections quand le back-office redémarre, se met à jour ou tombe. Pour la même raison, le
caster ne dépend d'aucune base de données : le hub garde comptes et réglages dans PostgreSQL et
les lui envoie (fichiers ou API Protobuf). Une panne de NATS, de ClickHouse ou d'un module
WebAssembly n'arrête jamais le service des bases et des rovers (note des modules, § 1).

## 5. Étapes

Chaque étape est une PR prouvée (`AGENTS.md` § 3). Les étapes 1 à 4 sont faites. NATS,
ClickHouse, l'API Protobuf et WebAssembly entrent dans le cœur dès l'étape 5 (décision du
propriétaire du 30/11/2026 : plus d'étape à part à la fin).

1. **Socle** : arborescence, `Makefile` (normes, test, asan, valgrind, fuzz), harnais d'essais,
   lecteur YAML du sous-ensemble + chargement de `caster.yaml`, CI légère. *Fait.*
2. **Contrats** : description écrite des formats et de l'API (§ 3), avec leurs jeux d'essai. *Fait.*
3. **Cœur NTRIP** : sources, rovers, sourcetable, NTRIP 1/2, chunked ; banc scénarios 01, 02, 07, 08. *Fait.*
4. **Accès** : fichiers `*.auth`, `blocklist`, plafonds IP, puis contrôle des rovers (objectif 1)
   et bannissement (objectif 3) ; banc scénario 04. *Fait.*
5. **Événements et NATS** : un format d'événement unique dans le cœur (connexion, refus,
   coupure, réglage changé ; `reason_code`, `source_module`, empreinte de preuve), émis par NTRIP
   et l'accès, publiés vers NATS (note des modules, § 2) ; contrat écrit du format.
6. **NEAR et VBS** : scénarios 03, 10, 11, avec leurs événements. NEAR4 (base la plus proche en
   MSM4 : `rtcm_filter`, conversion MSM7 vers MSM4), prévu pour l'étape 10, avancé ici parce que
   le caster en service le fait (demande du propriétaire du 02/12/2026) : scénario 12,
   [`contrats/rtcm-filtre.md`](contrats/rtcm-filtre.md).
7. **Administration, journaux et ClickHouse** : API JSON de l'ancien caster, API Protobuf (révision
   de configuration, quarantaine, arrêt d'urgence ; note § 3), métriques, rechargement, GELF,
   historique CSV, écriture des événements dans ClickHouse (note § 5) ; 05, 06.
   Les fichiers de journaux écrits par le caster sont effacés après 6 mois, ou plus tôt s'ils
   dépassent un plafond de taille (décision du propriétaire du 04/12/2026, qui remplace les 3 mois
   du 29/11/2026 ; RGPD : note § 7.1) ; des clés de `caster.yaml`, à régler depuis le back-office,
   permettent à l'exploitant de changer durée et plafond (0 : le caster n'efface rien) ; écart
   voulu, à écrire dans `banc/ecarts-voulus.txt` s'il se voit au banc.
   Même décision (« tout doit être paramétrable dans le back-office ») : le caster publie le
   schéma de ses réglages (`caster --schema`, copie `contrats/caster-yaml.schema.json`), produit
   depuis ses tables de lecture ; le back-office du hub s'en sert pour afficher et contrôler
   toutes les clés de `caster.yaml` (type, défaut, bornes, unité, secret, rechargement ou
   redémarrage, aide, groupe), et `make test` échoue dès qu'une clé n'y est pas décrite
   ([`contrats/caster-yaml.md`](contrats/caster-yaml.md) § Schéma des réglages).
8. **WebAssembly** : règles d'accès et filtres de flux dans un bac à sable (note § 4), après le
   choix du moteur au banc.
9. **TLS, relais amont, synchronisation de nœuds.** Relais amont fait (04/12/2026, éteint par
   défaut, clé `relay`) : un point de montage d'un autre caster, client NTRIP 1 ou 2, servi sous
   un nom local ; identifiants dans un fichier à part ; boucle vers soi refusée ; essais contre
   un second caster et un faux caster sur 127.0.0.1 :
   [`extensions/relais-amont.md`](extensions/relais-amont.md). TLS des écoutes (NTRIP 1 et 2,
   administration) : OpenSSL 3 par les bufferevents OpenSSL de libevent, éteint par défaut
   (`tls: true` par écoute), TLS 1.2 au moins (suites TLS 1.2 ECDHE + AEAD seulement,
   renégociation refusée), délai total de la requête aussi pendant la poignée de main, certificat
   relu au rechargement sans couper les connexions ouvertes, poignées de main ratées au journal,
   en alerte et dans les métriques : [`contrats/caster-yaml.md`](contrats/caster-yaml.md) § TLS
   des écoutes. Pas encore : ligne PROXY devant TLS, kTLS (question notée pour l'étape 10),
   synchronisation de nœuds (note de conception, à trancher :
   [`conception-secours.md`](conception-secours.md) § 3).
10. **Charge** : banc chiffré x86 puis Raspberry Pi, avec et sans TLS, avec NATS, ClickHouse et
    WebAssembly allumés, contre l'ancien caster ; 09.
11. **Secours automatique** (objectif 5), puis entrée du caster dans `rtk-community/rtkc-hub`.
    Note de conception (à trancher) : [`conception-secours.md`](conception-secours.md) § 4 à 8.

Les outils retenus pour la charge et les fonctions en plus (décision du propriétaire du
01/12/2026), et l'étape où chacun entre : [`outils-retenus.md`](outils-retenus.md).

Le dossier de comparaison publié (§ 1) n'est rédigé qu'à la fin, avec les mesures réelles.
