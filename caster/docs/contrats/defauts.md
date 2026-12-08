# Contrat : valeurs par défaut et obligations de `caster.yaml`, mesurées sur l'ancien caster

État : étape 2 (contrats), 27/11/2026. Ce document lève les « provisoire », « non fixé » et « ? »
de [`caster-yaml.md`](caster-yaml.md) par observation du caster de référence : lancement avec la
clé absente puis présente, mesures de délais au chronomètre, `ss` pour les tampons et files.
Méthode et notation des preuves (sonde pN) : voir `sourcetable.md` en tête. Les sondes sont dans
`banc/sondes/`.

## 1. Défauts mesurés

| Clé | Défaut de l'ancien caster | Comment | Ici |
|---|---|---|---|
| `listen.port` | **2101** | clé absente : écoute ouverte sur 127.0.0.1:2101 (p14, `ss -ltn`) ; `port: 0` donne aussi 2101 (p4) | 2101 ; `0` refusé (écart voulu : valeur sans sens) |
| `listen.queue_size` | **2000** | `ss -ltn` : `Send-Q 2000` sur l'écoute (p5) | 2000 (confirmé) |
| `backlog_socket` | **114 688** | `ss -tm` sur un client abonné : `tb229376` = 2 × 114 688 (le noyau double SO_SNDBUF) (p9) | 114 688 (confirmé) |
| `backlog_evbuffer` | **16 384** | client qui ne lit pas : « dropping due to backlog len 17102 (max 16384) » (p6a-p6e) | 16 384 (confirmé) |
| `hysteresis_m` | **entre 299 et 802 m**, compatible avec 500 | deux bases à 7,86 km ; le rover passe à 299 m d'avantage pour l'autre : pas de bascule ; à 802 m : bascule ; avec `hysteresis_m: 100`, bascule dès 299 m ; **`hysteresis_m: 0` se comporte comme la clé absente** (p13) | 500 (confirmé par encadrement) |
| `ntripsrv_default_read_timeout` | **60 s** | connexion muette, requête commencée sans fin : fermées à 60,1 s, « ntripsrv read timeout » (p5) ; avec 20 : 20,0 s (p6b) | 60 |
| `source_read_timeout` | **60 s** | source muette fermée à 60,0 s, y compris quand `ntripsrv_default_read_timeout` vaut 20 ou 1 000 (p5, p6b) ; avec 12 : 12,0 s (p6c) ; avec 1 000 : non coupée en 400 s (p6d) ; **`0` vaut 60** (p6e) | 60 |
| `idle_max_delay` | **60 s** | client sans données, source vivante mais muette : « last_send: 61 seconds ago, max 60, dropping » (p6d) ; avec 7 : 8,4 s (p6c) | 60 |
| `http_content_length_max` | **4 000 000** | journal « Content-Length 1000000000: exceeds max configured value 4000000 » ; 1 000 000 accepté (p9) | 4 000 000 |
| `http_header_max_size` | **8 192** | plus longue ligne d'en-tête acceptée : 8 192 octets (`X: ` + 8 189), 8 193 refusée (431) ; ligne de requête : même borne (400) (p9) | 8 192 |
| `admin_user` | **admin** | clé absente : le compte `admin` de source.auth ouvre l'API (p18) | `admin` |
| `vbs.port` | **2101** | clé absente : connexion VBS reçue sur 127.0.0.1:2101 (p14) | 2101 |

Règle constatée : **0 vaut « clé absente »** pour `source_read_timeout` et `hysteresis_m` (et
probablement pour les autres délais : non vérifié). Ce caster garde la valeur lue ; le service
(étape 3) applique la règle aux quatre délais (`ntripsrv_default_read_timeout`,
`ntripsrv_default_write_timeout`, `source_read_timeout`, `idle_max_delay`) : 0 vaut 60 s.
`ntripsrv_default_write_timeout` sert ici seulement au vidage d'une réponse avant fermeture
(non mesuré chez l'ancien caster). `hysteresis_m` : servi à l'étape 6 (0 ou absent : 500 m, `ntrip.md` § 2.3).

## 2. Obligations de l'ancien caster

Clé absente : l'ancien caster refuse de démarrer (« libcyaml: ERROR: Load: Missing required mapping
field: … », code 1, p3, p4, p14g).

| Clé | Actuel | Ici |
|---|---|---|
| `listen` (non vide), `listen.ip` | obligatoires | obligatoires |
| `sourcetable_file`, `source_auth_file`, `host_auth_file` | obligatoires ; fichier absent : arrêt (« Can't open … ») | facultatives (table vide) ; fichier nommé absent : erreur |
| `access_log`, `log`, `log_level` | obligatoires | facultatives |
| `blocklist_file`, `admin_user` | facultatives | facultatives |
| `proxy.host`, `proxy.port`, `proxy.table_refresh_delay` | obligatoires | **obligatoires** (facultatifs à l'étape 1, avec 2101 et 600 provisoires : alignés sur l'ancien caster) |
| `vbs.host`, `vbs.vbs_mountpoint` | obligatoires | obligatoires |
| `vbs.port`, `vbs_min_km`, `vbs_max_km` | facultatives (port 2101 ; sans fenêtre, le VBS est essayé à 26,7 km, p14) | port 2101 ; fenêtre **obligatoire ici** (défaut non établi) |
| `syslog.facility` | obligatoire | obligatoire |
| `graylog.port`, `graylog.uri`, `graylog.authorization` | obligatoires | `port` obligatoire, `uri` et `authorization` facultatives |
| `rtcm_filter.apply`, `rtcm_filter.pass` | obligatoires | `apply` obligatoire, `pass` facultative (vide) |
| `convert.types`, `convert.conversion` | obligatoires | obligatoires |
| `endpoint.port` | obligatoire (p4) | clé inconnue ici (avertissement) |

Une configuration acceptée par l'ancien caster l'est donc aussi ici (sauf les écarts du § 3) ; l'inverse
n'est pas vrai, et c'est voulu (une clé de fichier absente donne une table vide).

## 3. Écarts voulus sur la lecture de `caster.yaml`

| Point | Actuel (preuve) | Ici | Raison |
|---|---|---|---|
| clé inconnue | **refus**, code 1 (« Unexpected key », p4) | avertissement, ignorée | un fichier écrit pour une autre version ne doit pas empêcher le démarrage ; l'avertissement la rend visible (étape 1) |
| booléens | faux pour `false`, `no`, `NO`, `off`, `Off`, `0` ; vrai pour **toute** autre valeur, dont `n`, `nope`, `2`, `~`, `""` (p14, p14f) | `true/false`, `yes/no`, `on/off` (casse indifférente) ; tout autre texte refusé | `no_adm: n` qui ouvre l'administration est un piège |
| `log_level` | majuscules seules (`info` refusé, p4) | casse indifférente | sans risque |
| `listen.port: 0` | 2101 (p4) | refusé | valeur sans sens |
| `listen.ip` illisible | écoute **ignorée sans erreur** (p14g) | refus | une écoute oubliée en silence |
| deux écoutes identiques | message, la seconde ignorée, le caster continue (p4) | refus | idem |
| `tls: true` sans certificat ni clé | démarre (p14g) | refus | une écoute TLS sans certificat ne peut pas servir |
| deux `vbs` sur le même point de montage | accepté (p14g) | refus | ambigu |
| `vbs_min_km > vbs_max_km` | refus (p4) | refus | identique |
| `trusted_http_proxy` illisible | refus (p4) | refus | identique |
| `table_refresh_delay: 0` | accepté (p14g) | refusé (1 à 604 800) | une relecture continue de l'amont |

## 4. Toujours inconnu

- `ntripsrv_default_write_timeout` : non mesuré (un client qui ne lit pas est coupé avant par
  `backlog_evbuffer`).
- `idle_max_delay: 0`, `ntripsrv_default_read_timeout: 0` : non mesurés (probablement 60, règle
  du § 1).
- `vbs.hysteresis_m`, bornes par défaut de la fenêtre VBS, `syslog.log_level`,
  `graylog.log_level`, `retry_delay`, `queue_max_size` (et son unité), `bulk_max_size` : non
  mesurés (demandent un serveur syslog/GELF simulé ou un scénario VBS plus long). Ils restent
  « provisoire » ou « non fixé » dans `caster-yaml.md`.
- `node`, `endpoint`, `syncer_auth`, `webroots` : formes connues (fichiers d'essai amont,
  `caster-yaml.md`), défauts non mesurés. `ntripcli_default_read_timeout`,
  `ntripcli_default_write_timeout` : lus depuis l'étape 6 (VBS), défaut non mesuré, 60 s ici
  (0 vaut 60, comme les autres délais).
