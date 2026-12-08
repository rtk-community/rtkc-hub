# Banc de comparaison boîte noire

Ce banc compare **deux casters quelconques** : il ne connaît d'eux que leur ligne de commande,
leurs fichiers de configuration, le réseau (127.0.0.1 seulement) et les journaux qu'ils écrivent.
Il vient du dépôt principal (`c_port/caster/banc/`, code du projet, AGPL) ; il a été copié ici
tel quel, avec deux ajouts : `--commande-a` et `--commande-b`, pour deux casters qui ne se
lancent pas de la même façon ; la commande `msm` (messages MSM réalistes, banc 12). Python 3 et sa bibliothèque standard seulement.

Il sert d'**oracle** à ce caster (AGENTS.md § 3) : le caster de référence (l'ancien caster,
version amont et correctifs du projet) joue les mêmes scénarios que le nôtre, et les deux transcriptions
normalisées doivent être identiques, ou l'écart doit être voulu, nommé et justifié.

## Construire la référence

Le binaire de référence n'est pas dans ce dépôt. Cette recette est pour un agent seulement : les
autres agents ne construisent jamais la référence, ils reçoivent son chemin
(`note de travail interne` § 2). Depuis le dépôt principal, sans ouvrir ses sources (règle de salle
blanche, AGENTS.md § 1) :

```sh
# ANCIEN : dossier de l'ancien caster dans le dépôt principal (AGENTS.md § 1 le nomme)
cp -r ANCIEN /tmp/ref && make -C /tmp/ref/caster caster
# dépendances : libevent, libcyaml, json-c, libcrypt, OpenSSL (paquets -dev)
```

## Utilisation

```sh
# Calibrage : la référence contre elle-même. 0 écart attendu (sinon une règle de
# normalisation.txt manque, ou un scénario dépend de l'instant).
make banc REF=/tmp/ref/caster/caster

# Comparaison (à partir de l'étape 3, quand ce caster servira) : référence contre ce caster.
make banc REF=/tmp/ref/caster/caster B_BANC=build/caster

# Un seul scénario ou un groupe
make banc REF=/tmp/ref/caster/caster SCENARIOS='01-*'

# Directement, avec toutes les options
python3 -I banc/banc.py --a REF --b NOUVEAU --sortie build/banc \
        [--config-b DOSSIER] [--commande-b '{bin} -c {config}'] [--scenarios '03-*']
```

Sortie dans `build/banc/` : une ligne par scénario (`IDENTIQUE` ou `ÉCART`), `NOM.diff` (diff
unifié des transcriptions normalisées, `-` côté A, `+` côté B) pour chaque écart, et pour chaque
côté `a/NOM/` et `b/NOM/` : configuration, `transcription.txt` (normalisée, comparée),
`transcription-brute.txt`, journaux et sortie du caster. Code de sortie 1 s'il y a un écart.
Le banc refuse de démarrer si un port du banc (24100-24104) est occupé. Durée : environ 3 min
par caster.

## Sans le binaire de référence : les transcriptions enregistrées

La CI et les sessions de développement n'ont pas le binaire de référence (il dépend de
bibliothèques que ce dépôt n'admet pas, libcyaml et json-c). Ses transcriptions sont donc
enregistrées dans `banc/oracle/` (voir son `LISEZMOI.md`) :

```sh
make banc                       # ce caster (build/caster) contre banc/oracle/brut
make banc ECARTS=1              # contre banc/oracle/ecarts : écarts voulus remplacés
make banc ECARTS=1 SCENARIOS='03-*'
make banc-reference             # joué en CI : les scénarios de BANC_ATTENDUS (Makefile) doivent
                                # être identiques ; chaque étape y ajoute les siens
make banc-attendus              # joué en CI : les mêmes, contre les transcriptions figées de ce
                                # caster (banc/gel/, voir son LISEZMOI.md)
make banc-gel                   # refaire banc/gel/ après un changement voulu, dans la même PR
make banc-oracle REF=…          # refaire l'enregistrement (un agent seulement)
```

Le résultat est le même qu'avec le binaire (vérifié le 02/12/2026 avec `ECARTS=1` : mêmes cinq
écarts, 03, 05, 06, 10 et 11, mêmes fichiers `.diff` ; sans `ECARTS`, les onze scénarios
diffèrent par l'en-tête `Server:`, écart voulu). `make banc`, `make banc-reference`,
`make banc-attendus` et `make banc-gel` emploient les mêmes ports : un seul à la fois. un agent rejoue quand même le banc contre le binaire avant chaque fusion.

## Utilisation à partir de l'étape 3

1. Construire la référence et ce caster (`make`).
2. Recalibrer (`make banc REF=…`) sur la machine utilisée : 11 scénarios `IDENTIQUE`.
3. `make banc REF=… B_BANC=build/caster` : chaque `ÉCART` se lit dans `build/banc/NOM.diff`.
4. Les scénarios visés par chaque étape (`docs/conception.md` § 5) doivent être `IDENTIQUE` :
   01, 02, 07, 08 à l'étape 3 ; 04 à l'étape 4 ; 03, 10, 11 à l'étape 6 ; 05, 06 à l'étape 7 ;
   09 à l'étape 10 (numéros de `docs/conception.md` § 5).
5. Un écart voulu (amélioration décidée : contrôle des rovers, en-tête `Server:`, refus d'une
   valeur ambiguë…) ne se masque jamais dans `normalisation.txt` : on enregistre un nouvel oracle
   (`--enregistrer DOSSIER` côté A, `--oracle DOSSIER` côté B) après décision, et l'écart est
   écrit dans `docs/contrats/`.

### Résultat de l'étape 3 (27/11/2026)

`make banc REF=… B_BANC=build/caster` : **01, 02, 07, 08 identiques** (cible de l'étape), ainsi
que **04** et **09**. Écarts attendus, fonctions des étapes suivantes : 03 et 11 (choix de la
base la plus proche, étape 5), 10 (VBS, étape 5), 06 (API d'administration, étape 6), 05 (sa
requête `POST /adm/api/v1/reload` : étape 6 ; le rechargement par SIGHUP lui-même donne les
mêmes lignes de journal). Aucune règle de `normalisation.txt` n'a été ajoutée.

### Résultat de l'étape 4 (28/11/2026)

`make banc REF=… B_BANC=build/caster` : **01, 02, 04, 07, 08, 09 identiques** (04 : cible de
l'étape). Les extensions d'accès (`docs/extensions/acces.md`) ne changent rien au banc : sans
`rover_auth_file` les rovers sont servis comme par l'ancien caster, et le banc 04 ne compte que 4 mots
de passe faux d'une même adresse (le bannissement commence au 5ᵉ). Écarts attendus inchangés :
03, 05, 06, 10, 11. Aucune règle de `normalisation.txt` ajoutée.

### Résultat de l'étape 6, NEAR (02/12/2026)

`make banc ECARTS=1` (contre `banc/oracle/ecarts`) : **01, 02, 03, 04, 07, 08, 09, 11
identiques** (03 et 11 : cible de la PR NEAR, ajoutés à `BANC_ATTENDUS`). Écarts restants : 05
et 06 (API d'administration, étape 7), 10 (VBS, PR suivante de l'étape 6). Pour 03, ce caster
écrit de nouveau `400 Bad Request` dans le flux d'un rover dont la ligne montante dépasse 512
octets, comme la référence (écart de l'étape 3 retiré faute de décision du propriétaire :
`docs/contrats/ntrip.md` § 2.3). Aucune règle de `normalisation.txt` ni de
`ecarts-voulus.txt` ajoutée.

### Résultat de l'étape 6, VBS (02/12/2026)

`make banc ECARTS=1` : **01, 02, 03, 04, 07, 08, 09, 10, 11 identiques** (10 : cible de la PR
VBS, ajouté à `BANC_ATTENDUS`). Écarts restants : 05 et 06 (API d'administration, étape 7). La
requête au caster VBS porte encore `User-Agent: NTRIP RTK Community Client 0.8.1`, comme la
référence (question au propriétaire : `docs/contrats/ntrip.md` § 6.1). Aucune règle de
`normalisation.txt` ni de `ecarts-voulus.txt` ajoutée.

### Résultat de NEAR4, `rtcm_filter` (02/12/2026)

Nouveau scénario 12 (configuration `caster-near4.yaml`, sourcetable `sourcetable-near4.dat`),
enregistré dans `banc/oracle/` et ajouté à `BANC_ATTENDUS` : **identique** à la référence (binaire,
avec `ECARTS=1` ; et sans `ECARTS` à l'en-tête `Server:` près). Pour l'être, ce caster nomme
désormais les fichiers comme `caster.yaml` dans les lignes `Reloading …` (la référence écrit
`Reloading sourcetable-near4.dat`). Le scénario évite deux comportements de la référence décrits
dans `docs/contrats/rtcm-filtre.md` § 5 (conversion d'un filtre reçue par un autre après
rechargement : écart voulu ; rien pour un rover virtuel avant la première 1005 de sa base).
Aucune règle de `normalisation.txt` ni de `ecarts-voulus.txt` ajoutée.

### Résultat de l'étape 7, API JSON (04/12/2026)

`make banc ECARTS=1` : **les 12 scénarios identiques** (05 et 06 : cible du lot `api-json`,
ajoutés à `BANC_ATTENDUS`). Deux règles ajoutées à `ecarts-voulus.txt` : `sent_bytes` d'un client
dans `/net` (l'en-tête `Server:` de ce caster a 4 octets de plus) et la réponse à
`GET /adm/api/v1/metrics` (éteint par défaut, `docs/contrats/metrics.md` § 1). `banc.py --oracle`
applique désormais les règles d'écarts voulus à l'enregistrement aussi (elles doivent donc être
idempotentes) : une règle ajoutée après l'enregistrement vaut des deux côtés sans le refaire.
Aucune règle de `normalisation.txt` ajoutée.

### Écarts voulus et nommés (depuis le 28/11/2026)

Une amélioration décidée ne se cache pas dans `normalisation.txt`. Elle s'écrit dans
`banc/ecarts-voulus.txt`, avec la décision qui la justifie, et ne s'applique que sur demande :

```sh
make banc REF=… B_BANC=build/caster            # brut : les écarts voulus apparaissent
make banc REF=… B_BANC=build/caster ECARTS=1   # écarts voulus remplacés des deux côtés
```

Les deux résultats se lisent ensemble : le brut dit où sont les écarts, le second que rien
d'autre ne diffère. Seul écart voulu à ce jour : l'en-tête `Server:` (nom propre du caster,
`NTRIP rtk-community-caster/<version>` au lieu de `NTRIP RTK Community Server 0.8.1`).

## Scénarios

Un fichier `scenarios/NN-nom.scn` par scénario ; en-tête facultatif `# titre:`, `# config:`,
`# args:`, `# journaux:` (`:trie` = lignes triées). Commandes : `connect NOM [port=main|adm|proxy|aux1]
[from=127.0.0.X]`, `send`/`sendhex`/`sendb64`, `rtcm NOM TYPE LONGUEUR [count= interval= seed=]`,
`rtcm1005 NOM LAT LON`, `msm NOM TYPE [seed= nsat= sigs=2,16 cells=moitie short=N badcrc=1]` (MSM 1 à 7
aux valeurs plausibles fixées par la graine ; `short` : message raccourci de N octets, CRC juste ;
`badcrc` : CRC faux), `gga NOM LAT LON [alt= quality=]`, `recv NOM until=…|bytes=N|eof|http|idle=S
[timeout=S] [digest]`, `close`/`shutdown`/`reset`, `install SOURCE DEST`, `signal HUP|TERM|INT`,
`wait_exit`, `listen NOM aux1`, `accept NOM CNX`, `sleep`, `mark`, `repeat N commande`.

| Scénario | Ce qu'il compare |
|---|---|
| 01 | sourcetable NTRIP 1, NTRIP 2, HTTP simple, mountpoint inconnu, `Connection` |
| 02 | sources `SOURCE` (v1), `POST` brut et `chunked` (v2), clients v1 et v2, relais RTCM |
| 03 | GGA et base la plus proche, SSR et `no-near` écartés, recalcul, GGA invalides |
| 04 | authentification des sources (clair, `$6$`), refus, 409, blocklist |
| 05 | rechargement (SIGHUP, API), configuration invalide gardée |
| 06 | API d'administration (`net`, `rtcm`, `metrics`, `livesources`, `sourcetables`, `drop`…) |
| 07 | requêtes invalides, en-têtes trop longs, `Content-Length`, ligne PROXY, `X-Forwarded-For` |
| 08 | coupures (RST), source muette, reconnexion, trame coupée, octets hors trame |
| 09 | 150 clients, 100 sourcetables |
| 10 | aiguillage VBS (caster VBS simulé), repli sur 404 |
| 11 | base mise de côté (`no-near` au rechargement) |
| 12 | NEAR4 : `rtcm_filter`, MSM7 GPS, GLONASS, Galileo, BeiDou, SBAS, QZSS convertis en MSM4, types gardés et jetés, trames fautives, GGA en en-tête et dans le flux ; rechargement : filtre `msm7_3` sur un point de montage nommé |

Les transcriptions de la référence lues pour écrire les contrats sont citées dans
`docs/contrats/*.md`. Ce que le banc ne couvre pas (TLS, proxy amont, synchronisation,
GELF, filtres RTCM, IPv6, quotas au-delà de 0 et -1) est listé dans le README d'origine du dépôt
principal ; les sondes de l'étape 2 (`docs/contrats/`) en ont observé une partie à la main.
Depuis le 08/12/2026, ces sept points ont chacun une preuve en boîte noire à part, sans caster de
référence, aux critères gelés avant mesure, avec essai rouge (défaut provoqué) puis vert :
[`tests/preuves/`](../tests/preuves/README.md) (`make preuves`, `make preuves-rouge`).

## Normalisation

`normalisation.txt` retire, des deux côtés, ce qui change d'un passage à l'autre **du même
binaire** : heures, ports éphémères, mesures `tcp_info`, durées, adresses mémoire, longueurs des
corps JSON et Prometheus qui en contiennent, dossier de travail. Rien d'autre : chaque règle vient
d'un écart vu au calibrage A contre A.
