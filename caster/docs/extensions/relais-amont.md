# Extension : relais amont (un point de montage tiré d'un autre caster)

**Extension de ce caster.** État : étape 9 (`docs/conception.md` § 5), 04/12/2026, proposée au
propriétaire (noms de clés, valeurs par défaut et comportement à approuver). Code :
`src/amont/amont.c` (fonctions pures : identifiants, requête, GGA, attente, lecture de la
réponse), `src/ntrip/amont.c` (connexion sortante non bloquante, branchement au service) ;
essais : `tests/test_amont.c`, `tests/test_config.c` (essai `essai_relais`), `tests/amont.py`
(second caster et faux caster sur 127.0.0.1), fuzz `fuzz/fuzz_amont.c`.

Le caster, client NTRIP 1 ou 2 d'un autre caster, tire un point de montage et le sert sous un
nom local, comme une base qui se serait connectée chez lui. **Éteint par défaut** : sans clé
`relay`, rien ne change et aucune connexion sortante n'est ouverte.

**Compatibilité.** L'ancien caster a une clé `proxy` (import de toute la sourcetable d'un caster amont,
[`../contrats/caster-yaml.md`](../contrats/caster-yaml.md) § `proxy`) : elle reste lue sans effet
ici, et n'est pas touchée. `relay` est une clé nouvelle, que l'ancien caster ne connaît pas : il
**refuse de démarrer** avec elle (« Unexpected key »).

## 1. Clés de `caster.yaml`

`relay` : liste d'au plus 256 relais, chacun :

| Clé | Type | Défaut | Sens |
|---|---|---|---|
| `host` | nom ou adresse (lettres, chiffres, `.-_:`) | **obligatoire** | caster amont |
| `port` | 1 à 65 535 | 2101 | port de l'amont |
| `mountpoint` | nom de point de montage | **obligatoire** | point de montage chez l'amont |
| `local_mountpoint` | nom de point de montage | **obligatoire** | nom de la base servie ici ; unique entre relais, autre que les `vbs_mountpoint` |
| `credentials_file` | chemin (relatif au dossier de `caster.yaml`) | absent : requête sans `Authorization` | fichier des identifiants (§ 2) |
| `ntrip_version` | 1 ou 2 | 2 | NTRIP 2 : `HTTP/1.1`, `Ntrip-Version: Ntrip/2.0` (réponse chunked lue) ; NTRIP 1 : `HTTP/1.0` (réponse `ICY 200 OK`) |
| `gga_latitude`, `gga_longitude` | degrés, −90 à 90 et −180 à 180 | absentes : aucune GGA | position envoyée à l'amont qui en demande une (base virtuelle, NEAR) ; les deux ensemble ou aucune |
| `gga_altitude` | mètres, −99 999 à 99 999 | 0 | altitude de la GGA |
| `gga_period` | entier (s), 1 à 3 600 | 10 | une GGA à la connexion, puis une à chaque période |
| `retry_delay_min` | entier (s), 1 à 86 400 | 2 | attente avant un nouvel essai après le premier échec |
| `retry_delay_max` | entier (s), 1 à 86 400, ≥ `retry_delay_min` | 120 | plafond de l'attente, doublée à chaque échec de suite |
| `silence_timeout` | entier (s), 1 à 86 400 | 60 | amont qui n'envoie plus rien pendant ce temps : connexion coupée, nouvel essai |

Refusés au chargement (et au rechargement, la configuration précédente gardée) : clé manquante
ou hors bornes, latitude sans longitude, `retry_delay_min` plus grand que `retry_delay_max`,
deux relais sur le même `local_mountpoint`, un `local_mountpoint` égal à un `vbs_mountpoint`,
plus de 256 relais, **un relais vers une écoute de ce caster** (§ 4).

Les délais `ntripcli_default_read_timeout` et `ntripcli_default_write_timeout` bornent la
connexion et l'attente de la réponse ; `silence_timeout` remplace le délai de lecture une fois le
flux commencé.

Exemple :

```yaml
relay:
  - host: caster.exemple.org
    port: 2101
    mountpoint: BASE1
    local_mountpoint: AMONT1
    credentials_file: amont1.id
    gga_latitude: 48.85
    gga_longitude: 2.35
```

## 2. Identifiants (`credentials_file`)

Une seule ligne `utilisateur:mot de passe` (fin de ligne finale facultative ; le mot de passe
peut contenir `:`, pas l'utilisateur ; aucun caractère de contrôle). Le fichier doit être un
fichier ordinaire (lien symbolique refusé), au propriétaire du processus, en `0600` ou `0400`
(aucun droit du groupe ni des autres), de 1 024 octets au plus. Tout autre mode (`0700`, `0200`, bits spéciaux…) est refusé. Jamais
dans `caster.yaml`.

- **Démarrage** et `--check` : un fichier absent, illisible ou aux droits trop larges arrête le
  caster ; le message nomme le chemin, jamais le contenu.
- **Rechargement** : un relais dont le fichier est devenu illisible garde ses identifiants
  d'avant (WARNING `relay L: previous credentials kept`) ; des identifiants changés relancent
  le relais (ses rovers sont coupés, comme pour toute clé changée).
- Les identifiants ne sont **jamais** écrits dans un journal, un événement, les métriques ni le
  résumé (`--resume` donne le chemin du fichier seulement). La requête qui les porte est envoyée
  depuis un seul tampon, effacé à la fin de chaque essai ; le fichier lu est effacé de la mémoire.

## 3. Comportement

- **Essai** : résolution du nom par un fil à part (jamais dans la boucle), toutes les adresses
  essayées dans l'ordre, requête, GGA s'il y a lieu. Réponse `200` (ou `ICY 200 OK`) : la base
  `local_mountpoint` est créée, comme pour une source acceptée ; le flux (chunked décodé) est
  relayé aux rovers à l'octet. Après `ICY 200 OK`, une ligne n'est lue comme en-tête que si
  elle commence par un nom suivi de `:` (lettre, puis lettres, chiffres ou `-`, 64 au plus) ;
  sinon c'est déjà le flux (RTCM 3 commence par `0xD3`, RTCM 2 par `f` sans fin de ligne), et
  les octets lus pour le savoir sont relayés en tête.
- **Refus** : statut autre que 200 (401, 404…), sourcetable rendue (point de montage inconnu
  de l'amont), réponse illisible : WARNING au journal (`relay L: upstream refused /M, status
  401`), aucune base locale, nouvel essai plus tard.
- **Attente** : `retry_delay_min`, puis doublée à chaque échec de suite, au plus
  `retry_delay_max` ; remise au minimum dès que l'amont a envoyé des octets du flux.
- **Perte de l'amont** (fin lue, erreur, silence de `silence_timeout`) : comme la perte d'une
  source, la base locale disparaît et **ses rovers sont coupés** (fin `source_partie`) ; ils se
  reconnectent d'eux-mêmes quand le relais a repris.
- **Nom local pris** par une source de ce caster : pas de connexion à l'amont (WARNING `relay L:
  local mountpoint already in use, not connecting`), nouvel essai plus tard ; pris pendant
  l'essai (source arrivée entre-temps) : l'essai échoue à l'arrivée du flux ; une source qui veut le nom pendant que le relais le sert est refusée, comme pour
  toute base vivante.
- **Sourcetable** : la base relayée y figure si `sourcetable.dat` a sa ligne `STR`, comme une
  base locale. Les rovers sont contrôlés comme ailleurs (`rover_auth_file`, plafonds).
- **Plafond** : chaque relais tient une connexion, comptée dans `max_clients` ; au plafond,
  l'essai n'est pas fait (alerte `max_clients`) et attend le suivant.
- **Rechargement** (SIGHUP ou API) : un relais aux mêmes réglages et mêmes identifiants est
  gardé tel quel (connexion, rovers) ; un relais retiré ou changé est arrêté (fin `relais_retire`,
  rovers coupés) ; un relais nouveau est essayé aussitôt.

## 4. Boucles

- **À la configuration** : un relais dont l'hôte est une adresse d'écoute de ce caster (même
  port, même adresse, ou adresse de bouclage `127.0.0.0/8`, `::1`, `localhost` vers une écoute
  sur le bouclage ou sur toutes les adresses) est refusé (`relay : l'amont est une écoute de ce
  caster (boucle refusée)`).
- **À l'essai** : chaque caster tire au démarrage un jeton au hasard (32 chiffres hexadécimaux)
  qu'il envoie dans l'en-tête `X-Caster-Relais` de chaque requête de relais. Une requête reçue
  qui porte le jeton de ce caster vient de lui-même (nom qui revient à soi, NAT) : refusée par
  `404`, WARNING `relay loop: request from this caster refused`. Le jeton n'est pas écrit au
  journal, mais il est **envoyé à chaque amont**, qui le voit : il ne donne aucun droit, il sert
  seulement à reconnaître une requête de ce caster ; un amont qui le rejouerait vers ce caster
  verrait seulement ses requêtes refusées en 404.
- **Limite** : une boucle à plusieurs casters (A relaie B qui relaie A) n'est pas vue : chacun
  ne connaît que son jeton. Le flux ne tourne pas pour autant (il faut une source au bout), mais
  chaque caster garde une connexion ouverte. À éviter dans la configuration.

## 5. Journaux, événements, métriques

- Journal (INFO sauf mention) : `relay L: from H:P/M (NTRIP n)`, `relay L: connecting to …`,
  `connected to …`, `streaming from H:P/M (NTRIP 2, chunked)`, `upstream closed the
  connection`, `upstream silent for N s`, `next attempt in N s` ; WARNING pour les refus et la
  boucle. Jamais d'identifiants.
- Événements ([`../contrats/evenements.md`](../contrats/evenements.md)) : `source.up` avec
  `reason_code` `relais_connecte` (champ `compte` absent : le compte est celui de ce caster chez
  l'amont, pas une source) ; `source.down` avec les raisons des sources (`fin_lue`,
  `erreur_connexion`, `delai_lecture`, `chunked_illisible`, `memoire`, `arret`) et
  `relais_retire` (relais retiré ou changé au rechargement) ; `relais.refus` pour chaque essai
  refusé par l'amont (`statut_refuse` avec le statut : 401, 404, `3xx`… ; `montage_inconnu` :
  sourcetable rendue ; `reponse_illisible`), avec les échecs de suite.
- Métriques ([`../contrats/metrics.md`](../contrats/metrics.md)) : la connexion d'un relais est
  de type `other` jusqu'au flux, puis `source` ; ses octets et paquets comptent comme ceux d'une
  source ; `caster_disconnects_total{type="source",reason="relais_retire"}` ;
  `caster_relay_refusals_total{reason}` (raisons de `relais.refus`).
- Historique des connexions en CSV (`history_csv`,
  [`historique-gelf.md`](historique-gelf.md) § 1.3) : une ligne par flux relayé fini, rôle
  `relais` (pas `source`), écrite au départ de la base comme celle d'une source ; `base_servie` :
  le point de montage demandé à l'amont ; `adresse_ip` : celle de l'amont ; `utilisateur` vide.
  Un essai refusé par l'amont n'a pas de ligne (pas de base créée).

## 6. Limites

- Pas de TLS vers l'amont (HTTP en clair, comme la liaison VBS) : les identifiants passent en
  clair sur le réseau, en `Basic`. À n'utiliser que vers un amont de confiance ou par un tunnel.
- Pas de suivi de redirection (`3xx` est un refus).
- Pas d'import de sourcetable (clé `proxy` de l'ancien caster) : un relais par point de montage.
- **Boucle à plusieurs casters (A relaie B qui relaie A) non détectée** (§ 4) : chacun ne
  connaît que son propre jeton.
